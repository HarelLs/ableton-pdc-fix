#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace PdcFixer {

class StereoDelayLine {
public:
    static constexpr size_t kCapacity = 262144; // 2^18 (~5.46s @ 48 kHz) — power-of-2 for 1-cycle bitmask
    static constexpr size_t kMask = kCapacity - 1;

    explicit StereoDelayLine(int /*maxSamples*/ = static_cast<int>(kMask)) {}

    // O(1) audio-thread-safe reset: zero std::fill, zero memory stalls on transport start!
    void reset() {
        writeIdx_ = 0;
        validSamples_ = 0;
    }

    // Only allocates RAM on End instances that actually apply delay (> 0 samples);
    // Start, Master, and 0-delay End tracks use 0 bytes of delay buffer memory.
    void ensureAllocated() {
        if (bufL_.empty()) {
            bufL_.assign(kCapacity, 0.0f);
            bufR_.assign(kCapacity, 0.0f);
        }
    }

    inline void processSample(float inL, float inR, int delaySamples, float& outL, float& outR) {
        if (delaySamples <= 0) {
            outL = inL;
            outR = inR;
            return;
        }
        ensureAllocated();
        const size_t d = std::min(static_cast<size_t>(delaySamples), kMask);
        bufL_[writeIdx_] = inL;
        bufR_[writeIdx_] = inR;

        if (validSamples_ < d) {
            outL = 0.0f;
            outR = 0.0f;
            ++validSamples_;
        } else {
            const size_t readIdx = (writeIdx_ - d) & kMask;
            outL = bufL_[readIdx];
            outR = bufR_[readIdx];
        }
        writeIdx_ = (writeIdx_ + 1) & kMask;
    }

private:
    std::vector<float> bufL_;
    std::vector<float> bufR_;
    size_t writeIdx_ = 0;
    size_t validSamples_ = 0;
};

} // namespace PdcFixer
