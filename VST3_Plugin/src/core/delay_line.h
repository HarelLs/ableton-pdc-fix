#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>

namespace PdcFixer {

// Real-time-safe integer-sample stereo delay line.
//
// The 2 x 1 MB buffer is NEVER allocated on the audio thread:
//  - allocate() may be called from non-RT host callbacks (setupProcessing / setActive), or
//  - the audio thread calls requestAllocation() (a single relaxed atomic store) and the
//    DelayBufferService background thread (pdc_hub.cpp) allocates it within ~20 ms.
// Until isReady() is true, callers must treat the delay as 0 (pass-through) and report 0 latency
// so Ableton's PDC always matches what the plug-in actually does.
class StereoDelayLine {
public:
    static constexpr size_t kCapacity = 262144; // 2^18 (~5.46 s @ 48 kHz) — power of 2 for bitmask wrap
    static constexpr size_t kMask = kCapacity - 1;

    StereoDelayLine();
    explicit StereoDelayLine(int /*maxSamples*/) : StereoDelayLine() {}
    ~StereoDelayLine();

    StereoDelayLine(const StereoDelayLine&) = delete;
    StereoDelayLine& operator=(const StereoDelayLine&) = delete;

    // O(1) audio-thread-safe reset (no memory writes over the buffer).
    void reset() {
        writeIdx_ = 0;
        validSamples_ = 0;
    }

    // The interleaved buffer (kCapacity frames), for users that keep their own place in it; nullptr until it is ready.
    float* data() const { return buf_.load(std::memory_order_acquire); }

    bool isReady() const { return buf_.load(std::memory_order_acquire) != nullptr; }

    // RT-safe: asks the background service to allocate the buffer.
    void requestAllocation() {
        if (!isReady()) wantAlloc_.store(true, std::memory_order_relaxed);
    }
    bool allocationRequested() const { return wantAlloc_.load(std::memory_order_relaxed); }

    // NOT real-time safe (allocates). Idempotent.
    void allocate() {
        // The background service and a host callback can both get here; the audio thread never does.
        std::lock_guard<std::mutex> lock(allocMu_);
        if (isReady()) return;
        storage_.reset(new float[kCapacity * 2]());
        buf_.store(storage_.get(), std::memory_order_release);
        wantAlloc_.store(false, std::memory_order_relaxed);
    }

    // Writes one stereo frame and reads the frame `delaySamples` earlier.
    // Returns true when the output is real delayed audio, false during warm-up (output = 0)
    // or when the buffer is not allocated yet.
    inline bool processSample(float inL, float inR, int delaySamples, float& outL, float& outR) {
        if (delaySamples <= 0) {
            outL = inL;
            outR = inR;
            return true;
        }
        float* b = buf_.load(std::memory_order_acquire);
        if (b == nullptr) {
            outL = 0.0f;
            outR = 0.0f;
            return false;
        }
        const size_t d = std::min(static_cast<size_t>(delaySamples), kMask);
        b[2 * writeIdx_] = inL;
        b[2 * writeIdx_ + 1] = inR;

        bool valid = true;
        if (validSamples_ < d) {
            outL = 0.0f;
            outR = 0.0f;
            ++validSamples_;
            valid = false;
        } else {
            const size_t readIdx = (writeIdx_ - d) & kMask;
            outL = b[2 * readIdx];
            outR = b[2 * readIdx + 1];
        }
        writeIdx_ = (writeIdx_ + 1) & kMask;
        return valid;
    }

private:
    std::mutex allocMu_;
    std::unique_ptr<float[]> storage_;
    std::atomic<float*> buf_{nullptr};
    std::atomic<bool> wantAlloc_{false};
    size_t writeIdx_ = 0;
    size_t validSamples_ = 0;
};

// Background allocator for StereoDelayLine buffers (keeps allocation off the audio thread while
// only spending memory on listeners that actually delay audio). The worker thread runs only while
// at least one delay line exists and is joined from non-RT code when the last one is destroyed.
class DelayBufferService {
public:
    static DelayBufferService& instance();

    void registerLine(StereoDelayLine* line);
    void unregisterLine(StereoDelayLine* line);

    // Allocates every pending request synchronously (used by the worker thread and by tests).
    void serviceNow();

private:
    DelayBufferService() = default;
    struct Impl;
    Impl& impl();
};

} // namespace PdcFixer
