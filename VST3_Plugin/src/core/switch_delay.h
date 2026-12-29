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
    static constexpr int kSize = 4096;       // frames kept, power of 2; the delay is always shorter (see useStore)
    static constexpr int kFadeLen = 256;

    // Allocates: not on the audio thread.
    void prepare(int maxBlock) {
        own_.assign(static_cast<size_t>(kSize) * 2, 0.0f);
        useStore(nullptr, 0);
        outL_.assign(static_cast<size_t>(std::max(1, maxBlock)), 0.0f);
        outR_.assign(outL_.size(), 0.0f);
        reset();
    }
    // Keeps the audio in a bigger buffer (interleaved, a power of 2 frames; nullptr = the own one). Forgets what was
    // kept when that is another one than before.
    void useStore(float* buf, int frames) {
        if (buf == nullptr) {
            buf = own_.data();
            frames = kSize;
        }
        if (buf == hist_ && frames == size_) return;
        hist_ = buf;
        size_ = frames;
        wp_ = 0;
        reset();
    }
    int maxBlock() const { return static_cast<int>(outL_.size()); }

    // Forgets the audio (playback starts, a block was skipped); the next block starts at its delay, without a fade.
    void reset() {
        filled_ = 0;
        cur_ = -1;
        fade_ = 0;
    }

    void process(const float* inL, const float* inR, int n, int delay) {
        delay = std::clamp(delay, 0, size_ - 1);
        if (cur_ < 0) cur_ = delay;
        const int mask = size_ - 1;
        auto at = [&](int d, float& l, float& r) {
            const auto k = static_cast<size_t>((wp_ - d) & mask) * 2;
            l = d < filled_ ? hist_[k] : 0.0f;
            r = d < filled_ ? hist_[k + 1] : 0.0f;
        };
        for (int i = 0; i < n; ++i) {
            if (fade_ == 0 && delay != cur_) {
                from_ = cur_;
                cur_ = delay;
                fade_ = kFadeLen;
            }
            hist_[static_cast<size_t>(wp_) * 2] = inL[i];
            hist_[static_cast<size_t>(wp_) * 2 + 1] = inR[i];
            if (filled_ < size_) ++filled_;
            float l = 0.0f, r = 0.0f;
            at(cur_, l, r);
            if (fade_ > 0) {
                float oldL = 0.0f, oldR = 0.0f;
                at(from_, oldL, oldR);
                const float g = static_cast<float>(fade_) / static_cast<float>(kFadeLen);
                l += (oldL - l) * g;
                r += (oldR - r) * g;
                --fade_;
            }
            outL_[static_cast<size_t>(i)] = l;
            outR_[static_cast<size_t>(i)] = r;
            wp_ = (wp_ + 1) & mask;
        }
    }
    const float* outL() const { return outL_.data(); }
    const float* outR() const { return outR_.data(); }

private:
    std::vector<float> own_, outL_, outR_;
    float* hist_ = nullptr;  // interleaved
    int size_ = 0;
    int filled_ = 0;         // frames kept since the last reset
    int wp_ = 0;
    int cur_ = -1;   // delay in use; -1 = nothing played yet
    int from_ = 0;
    int fade_ = 0;   // samples left of a crossfade
};

} // namespace PdcFixer
