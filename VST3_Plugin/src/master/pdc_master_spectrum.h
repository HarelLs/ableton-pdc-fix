#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <memory>
#include <mutex>

namespace PdcFixer {

// Lock-free single-producer / GUI-consumer mono ring buffer for the Master Spectrum Diff Analyzer.
// The audio thread pushes two mono streams with zero allocations:
//   mix  = the live Master mix (FIXED: every track aligned, unreported latency compensated)
//   null = the live NULL residual FIXED - BYPASS from the PdcHub timeline (what the NULL button plays)
// The GUI reads FIXED = mix and ORIG = mix - null (the same mix as Live's own PDC alone would play it), so the
// DIFF trace is, bin for bin, the spectrum of the NULL monitor you hear.
class MasterSpectrumRing {
public:
    static constexpr size_t kRingSize = 262144; // 2^18 (> 5s @ 48kHz)
    static constexpr size_t kRingMask = kRingSize - 1;

    enum class MeterTarget : int {
        Fixed = 0,
        Orig = 1,
        Diff = 2
    };

    MasterSpectrumRing() {
        mixL_.fill(0.0f);
        mixR_.fill(0.0f);
        nullL_.fill(0.0f);
        nullR_.fill(0.0f);
    }

    // Host thread, audio stopped. The GUI may be copying a window right now: epoch_ is odd while the buffers are being
    // cleared and different afterwards, so that copy is thrown away instead of showing half old, half new audio.
    void reset() {
        epoch_.fetch_add(1, std::memory_order_acq_rel);
        std::atomic_thread_fence(std::memory_order_release);
        mixL_.fill(0.0f);
        mixR_.fill(0.0f);
        nullL_.fill(0.0f);
        nullR_.fill(0.0f);
        writePos_.store(0, std::memory_order_release);
        bufferSize_.store(0, std::memory_order_relaxed);
        epoch_.fetch_add(1, std::memory_order_release);
    }

    // Block API (audio thread): beginBlock() -> writeFrame(wp + i, ...) for each frame -> endBlock(wp + n, sr).
    uint64_t beginBlock() const { return writePos_.load(std::memory_order_relaxed); }

    void writeFrame(uint64_t wp, float mixL, float mixR, float nullL, float nullR) {
        const size_t idx = static_cast<size_t>(wp & kRingMask);
        mixL_[idx] = mixL;
        mixR_[idx] = mixR;
        nullL_[idx] = nullL;
        nullR_[idx] = nullR;
    }

    void endBlock(uint64_t wp, double sr) {
        if (sr > 8000.0) {
            sampleRate_.store(sr, std::memory_order_relaxed);
            rateKnown_.store(true, std::memory_order_relaxed);
        }
        writePos_.store(wp, std::memory_order_release);
    }

    // Convenience for a block without a NULL residual (ORIG == FIXED).
    void pushStereoBlock(const float* inL, const float* inR, int numSamples, double sr) {
        if (!inL || numSamples <= 0) return;
        const float* rPtr = inR ? inR : inL;
        const uint64_t wp = beginBlock();
        for (int i = 0; i < numSamples; ++i) {
            writeFrame(wp + static_cast<uint64_t>(i), inL[i], rPtr[i], 0.0f, 0.0f);
        }
        endBlock(wp + static_cast<uint64_t>(numSamples), sr);
    }

    // Copies the latest `count` chronological samples: fixedOut = mix, origOut = mix - null.
    // Returns true if writePos has advanced since inOutLastWp (or inOutLastWp == kForceRefresh).
    bool copyWindow(float* fixedOut, float* origOut, int count, double& outSampleRate, uint64_t& inOutLastWp) const {
        if (!fixedOut || !origOut || count <= 0 || static_cast<size_t>(count) >= kRingSize) {
            return false;
        }
        const uint32_t epoch = epoch_.load(std::memory_order_acquire);
        if (epoch & 1u) return false;
        const uint64_t wp = writePos_.load(std::memory_order_acquire);
        outSampleRate = sampleRate_.load(std::memory_order_relaxed);
        if (wp == 0 || wp == inOutLastWp) {
            return false; // no audio yet, or nothing new (callers force a refresh with kForceRefresh)
        }

        const uint64_t start = wp - static_cast<uint64_t>(count);
        for (int i = 0; i < count; ++i) {
            const size_t idx = static_cast<size_t>((start + static_cast<uint64_t>(i)) & kRingMask);
            const float m = 0.5f * (mixL_[idx] + mixR_[idx]);
            const float n = 0.5f * (nullL_[idx] + nullR_[idx]);
            fixedOut[i] = m;
            origOut[i] = m - n;
        }
        if (!sameEpoch(epoch) || overtaken(start)) return false;
        inOutLastWp = wp;
        return true;
    }

    // Copies up to `count` latest stereo frames of FIXED, ORIG (mix - null), or DIFF (null), and
    // reports whether FIXED == ORIG across the window (`outFixedEqualsOrig`).
    bool copyMeterWindow(MeterTarget target, float* outL, float* outR, int count,
                         double& outSampleRate, uint64_t& inOutLastWp, bool& outFixedEqualsOrig) const {
        if (!outL || !outR || count <= 0 || static_cast<size_t>(count) >= kRingSize) {
            return false;
        }
        const uint32_t epoch = epoch_.load(std::memory_order_acquire);
        if (epoch & 1u) return false;
        const uint64_t wp = writePos_.load(std::memory_order_acquire);
        outSampleRate = sampleRate_.load(std::memory_order_relaxed);
        if (wp == 0 || wp == inOutLastWp) {
            return false;
        }
        const uint64_t start = wp - static_cast<uint64_t>(count);
        bool eq = true;
        for (int i = 0; i < count; ++i) {
            const size_t idx = static_cast<size_t>((start + static_cast<uint64_t>(i)) & kRingMask);
            const float nL = nullL_[idx];
            const float nR = nullR_[idx];
            if (eq && (std::fabs(nL) >= 1e-6f || std::fabs(nR) >= 1e-6f)) eq = false;
            if (target == MeterTarget::Diff) {
                outL[i] = nL;
                outR[i] = nR;
            } else if (target == MeterTarget::Orig) {
                outL[i] = mixL_[idx] - nL;
                outR[i] = mixR_[idx] - nR;
            } else {
                outL[i] = mixL_[idx];
                outR[i] = mixR_[idx];
            }
        }
        if (!sameEpoch(epoch) || overtaken(start)) return false;
        inOutLastWp = wp;
        outFixedEqualsOrig = eq;
        return true;
    }

    // Legacy helper kept for compatibility
    bool copyDiffStereo(float* diffLOut, float* diffROut, int count, double& outSampleRate, uint64_t& inOutLastWp) const {
        bool eq = false;
        return copyMeterWindow(MeterTarget::Diff, diffLOut, diffROut, count, outSampleRate, inOutLastWp, eq);
    }

    static constexpr uint64_t kForceRefresh = ~static_cast<uint64_t>(0);

    // Host sample rate seen by the audio thread, or 0 until audio has been processed.
    double sampleRate() const {
        return rateKnown_.load(std::memory_order_relaxed) ? sampleRate_.load(std::memory_order_relaxed) : 0.0;
    }

    void setBufferSize(int blockSize) { bufferSize_.store(blockSize, std::memory_order_relaxed); }
    int bufferSize() const { return bufferSize_.load(std::memory_order_relaxed); }

private:
    // True when the audio thread came round the ring to `start` while it was being copied (the margin is the
    // block it may be writing right now).
    bool overtaken(uint64_t start) const {
        return writePos_.load(std::memory_order_acquire) - start > kRingSize - 8192;
    }

    bool sameEpoch(uint32_t epoch) const {
        std::atomic_thread_fence(std::memory_order_acquire);
        return epoch_.load(std::memory_order_relaxed) == epoch;
    }

    std::atomic<uint32_t> epoch_{0};
    std::array<float, kRingSize> mixL_{};
    std::array<float, kRingSize> mixR_{};
    std::array<float, kRingSize> nullL_{};
    std::array<float, kRingSize> nullR_{};
    std::atomic<uint64_t> writePos_{0};
    std::atomic<double> sampleRate_{48000.0};
    std::atomic<bool> rateKnown_{false};
    std::atomic<int> bufferSize_{0};
};

// In-process registry mapping integer slot IDs to preallocated MasterSpectrumRing instances.
class MasterSpectrumRegistry {
public:
    static MasterSpectrumRegistry& instance() {
        static MasterSpectrumRegistry reg;
        return reg;
    }

    std::shared_ptr<MasterSpectrumRing> getOrCreate(int slotId = 0) {
        std::lock_guard<std::mutex> lock(mu_);
        if (slotId <= 0) {
            if (!defaultRing_) defaultRing_ = std::make_shared<MasterSpectrumRing>();
            return defaultRing_;
        }
        return defaultRing_ ? defaultRing_ : (defaultRing_ = std::make_shared<MasterSpectrumRing>());
    }

private:
    MasterSpectrumRegistry() = default;
    std::mutex mu_;
    std::shared_ptr<MasterSpectrumRing> defaultRing_;
};

} // namespace PdcFixer
