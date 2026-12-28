#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>

namespace PdcFixer {

// Lock-free single-producer / GUI-consumer mono ring buffer for the Master Spectrum Diff Analyzer.
// Audio thread pushes mono mix with zero allocations; GUI thread reads FIXED (latest) and ORIG (delayed).
class MasterSpectrumRing {
public:
    static constexpr size_t kRingSize = 262144; // 2^18 (> 5s @ 48kHz)
    static constexpr size_t kRingMask = kRingSize - 1;

    MasterSpectrumRing() {
        samples_.fill(0.0f);
    }

    void reset() {
        samples_.fill(0.0f);
        writePos_.store(0, std::memory_order_release);
    }

    void pushStereoBlock(const float* inL, const float* inR, int numSamples, double sr) {
        if (!inL || numSamples <= 0) return;
        const float* rPtr = inR ? inR : inL;
        uint64_t wp = writePos_.load(std::memory_order_relaxed);
        for (int i = 0; i < numSamples; ++i) {
            samples_[static_cast<size_t>(wp & kRingMask)] = 0.5f * (inL[i] + rPtr[i]);
            ++wp;
        }
        if (sr > 8000.0) {
            sampleRate_.store(sr, std::memory_order_relaxed);
            rateKnown_.store(true, std::memory_order_relaxed);
        }
        writePos_.store(wp, std::memory_order_release);
    }

    // Copies `count` chronological samples into fixedOut and delayed samples into origOut.
    // Returns true if writePos has advanced since lastCallPos (or forceFirst).
    bool copyWindow(float* fixedOut, float* origOut, int count, int visualDelaySamples,
                    double& outSampleRate, uint64_t& inOutLastWp) const {
        if (!fixedOut || !origOut || count <= 0 || static_cast<size_t>(count) >= kRingSize) {
            return false;
        }
        const uint64_t wp = writePos_.load(std::memory_order_acquire);
        outSampleRate = sampleRate_.load(std::memory_order_relaxed);
        if (wp == 0 || wp == inOutLastWp) {
            return false; // no audio yet, or nothing new (callers force a refresh with kForceRefresh)
        }
        inOutLastWp = wp;

        // Keep the oldest sample we read well clear of the slot the audio thread writes next,
        // so a copy that overlaps a few audio blocks never reads half-overwritten data.
        constexpr int kWriteHeadroom = 32768;
        const int maxDelay = std::max(0, static_cast<int>(kRingSize) - count - 1 - kWriteHeadroom);
        const int clampedDelay = std::clamp(visualDelaySamples, 0, maxDelay);
        const uint64_t fixedStart = wp - static_cast<uint64_t>(count);
        const uint64_t origStart = wp - static_cast<uint64_t>(count + clampedDelay);

        for (int i = 0; i < count; ++i) {
            fixedOut[i] = samples_[static_cast<size_t>((fixedStart + static_cast<uint64_t>(i)) & kRingMask)];
            origOut[i] = samples_[static_cast<size_t>((origStart + static_cast<uint64_t>(i)) & kRingMask)];
        }
        return true;
    }

    static constexpr uint64_t kForceRefresh = ~static_cast<uint64_t>(0);

    // Host sample rate seen by the audio thread, or 0 until audio has been processed.
    double sampleRate() const {
        return rateKnown_.load(std::memory_order_relaxed) ? sampleRate_.load(std::memory_order_relaxed) : 0.0;
    }

    void setVisualDelaySamples(int delaySamples) {
        visualDelaySamples_.store(std::max(0, delaySamples), std::memory_order_relaxed);
    }

    int visualDelaySamples() const {
        return visualDelaySamples_.load(std::memory_order_relaxed);
    }

private:
    std::array<float, kRingSize> samples_{};
    std::atomic<uint64_t> writePos_{0};
    std::atomic<double> sampleRate_{48000.0};
    std::atomic<bool> rateKnown_{false};
    std::atomic<int> visualDelaySamples_{0};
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
