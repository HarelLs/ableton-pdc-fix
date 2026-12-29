#pragma once

#include <algorithm>
#include <array>
#include <atomic>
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

    MasterSpectrumRing() {
        mix_.fill(0.0f);
        null_.fill(0.0f);
    }

    void reset() {
        mix_.fill(0.0f);
        null_.fill(0.0f);
        writePos_.store(0, std::memory_order_release);
    }

    // Block API (audio thread): beginBlock() -> writeFrame(wp + i, ...) for each frame -> endBlock(wp + n, sr).
    uint64_t beginBlock() const { return writePos_.load(std::memory_order_relaxed); }

    void writeFrame(uint64_t wp, float mixL, float mixR, float nullL, float nullR) {
        const size_t idx = static_cast<size_t>(wp & kRingMask);
        mix_[idx] = 0.5f * (mixL + mixR);
        null_[idx] = 0.5f * (nullL + nullR);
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
        const uint64_t wp = writePos_.load(std::memory_order_acquire);
        outSampleRate = sampleRate_.load(std::memory_order_relaxed);
        if (wp == 0 || wp == inOutLastWp) {
            return false; // no audio yet, or nothing new (callers force a refresh with kForceRefresh)
        }
        inOutLastWp = wp;

        const uint64_t start = wp - static_cast<uint64_t>(count);
        for (int i = 0; i < count; ++i) {
            const size_t idx = static_cast<size_t>((start + static_cast<uint64_t>(i)) & kRingMask);
            fixedOut[i] = mix_[idx];
            origOut[i] = mix_[idx] - null_[idx];
        }
        return true;
    }

    static constexpr uint64_t kForceRefresh = ~static_cast<uint64_t>(0);

    // Host sample rate seen by the audio thread, or 0 until audio has been processed.
    double sampleRate() const {
        return rateKnown_.load(std::memory_order_relaxed) ? sampleRate_.load(std::memory_order_relaxed) : 0.0;
    }

private:
    std::array<float, kRingSize> mix_{};
    std::array<float, kRingSize> null_{};
    std::atomic<uint64_t> writePos_{0};
    std::atomic<double> sampleRate_{48000.0};
    std::atomic<bool> rateKnown_{false};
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
