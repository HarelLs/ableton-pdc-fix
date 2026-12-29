#pragma once

#include <algorithm>
#include <cstddef>
#include <vector>

namespace PdcFixer {

// Makes up for hidden latency that goes away when an effect is switched off: the track then arrives early by
// that much. The last samples are always kept, so a change of the delay is a crossfade between two places in the
// same audio: no gap and no click.
class SwitchDelay {
public:
    static constexpr int kSize = 4096;       // power of 2
    static constexpr int kMaxDelay = 2048;  // = kMaxPingUnreported (checked in pdc_processor.h)
    static_assert(kMaxDelay < kSize);
    static constexpr int kFadeLen = 256;

    // Allocates: not on the audio thread.
    void prepare(int maxBlock) {
        histL_.assign(static_cast<size_t>(kSize), 0.0f);
        histR_.assign(static_cast<size_t>(kSize), 0.0f);
        outL_.assign(static_cast<size_t>(std::max(1, maxBlock)), 0.0f);
        outR_.assign(outL_.size(), 0.0f);
        reset();
    }
    int maxBlock() const { return static_cast<int>(outL_.size()); }

    // Forgets the audio (playback starts, a block was skipped); the next block starts at its delay, without a fade.
    void reset() {
        std::fill(histL_.begin(), histL_.end(), 0.0f);
        std::fill(histR_.begin(), histR_.end(), 0.0f);
        cur_ = -1;
        fade_ = 0;
    }

    void process(const float* inL, const float* inR, int n, int delay) {
        delay = std::clamp(delay, 0, kMaxDelay);
        if (cur_ < 0) cur_ = delay;
        constexpr int kMask = kSize - 1;
        for (int i = 0; i < n; ++i) {
            if (fade_ == 0 && delay != cur_) {
                from_ = cur_;
                cur_ = delay;
                fade_ = kFadeLen;
            }
            histL_[static_cast<size_t>(wp_)] = inL[i];
            histR_[static_cast<size_t>(wp_)] = inR[i];
            const auto to = static_cast<size_t>((wp_ - cur_) & kMask);
            float l = histL_[to];
            float r = histR_[to];
            if (fade_ > 0) {
                const auto old = static_cast<size_t>((wp_ - from_) & kMask);
                const float g = static_cast<float>(fade_) / static_cast<float>(kFadeLen);
                l += (histL_[old] - l) * g;
                r += (histR_[old] - r) * g;
                --fade_;
            }
            outL_[static_cast<size_t>(i)] = l;
            outR_[static_cast<size_t>(i)] = r;
            wp_ = (wp_ + 1) & kMask;
        }
    }
    const float* outL() const { return outL_.data(); }
    const float* outR() const { return outR_.data(); }

private:
    std::vector<float> histL_, histR_, outL_, outR_;
    int wp_ = 0;
    int cur_ = -1;   // delay in use; -1 = nothing played yet
    int from_ = 0;
    int fade_ = 0;   // samples left of a crossfade
};

} // namespace PdcFixer
