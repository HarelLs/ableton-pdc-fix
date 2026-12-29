#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace PdcFixer {

// Phase alignment for chains whose latency depends on frequency (P1-4, "VAR" tracks).
//
// Delaying each band by its own amount through a crossover notches the signal wherever two bands meet. The ping
// already measures the chain's complete phase response, so PingCorrelator::designPhaseFir() turns it into one short
// all-pass FIR instead: every frequency then leaves the listener with the same total delay (bulk latency + `pre`)
// and an unchanged level. `pre` is real latency and must be reported to the host.
struct PhaseFir {
    static constexpr int kMaxPre = 1024;   // also bounds the extra latency (mirrors MAX_PHASE_DELAY in constants.py)
    static constexpr int kMaxPost = 256;
    static constexpr int kMaxTaps = kMaxPre + kMaxPost + 1;

    int taps = 0;             // 0 = no correction available
    int pre = 0;              // index of the tap at the bulk latency = delay the filter adds
    double sampleRate = 0.0;  // only valid at the rate it was measured at
    std::array<float, kMaxTaps> h{};

    bool valid() const { return taps > 0 && taps <= kMaxTaps && pre >= 0 && pre < taps && pre <= kMaxPre; }
};

// The listener's correction as shared between the audio thread (a ping measured one) and the host's UI thread
// (saving / restoring the set). The audio thread only ever tries the lock.
class PhaseFirStore {
public:
    bool tryPublish(const PhaseFir& f) {
        if (busy_.test_and_set(std::memory_order_acquire)) return false;
        fir_ = f;
        gen_.fetch_add(1, std::memory_order_relaxed);
        busy_.clear(std::memory_order_release);
        return true;
    }
    bool tryRead(PhaseFir& out, uint32_t& gen) {
        if (busy_.test_and_set(std::memory_order_acquire)) return false;
        out = fir_;
        gen = gen_.load(std::memory_order_relaxed);
        busy_.clear(std::memory_order_release);
        return true;
    }
    uint32_t generation() const { return gen_.load(std::memory_order_relaxed); }

private:
    std::atomic_flag busy_ = ATOMIC_FLAG_INIT;
    std::atomic<uint32_t> gen_{0};
    PhaseFir fir_;
};

// Plain time-domain stereo FIR: no added block latency and the same cost in every block. The inner loops run over
// the block, so they vectorize without relaxed floating point. allocate() is not real-time safe; process() is.
class PhaseConvolver {
public:
    void allocate(int maxBlock) {
        maxBlock_ = std::max(1, maxBlock);
        const size_t n = static_cast<size_t>(PhaseFir::kMaxTaps - 1 + maxBlock_);
        histL_.assign(n, 0.0f);
        histR_.assign(n, 0.0f);
        outL_.assign(static_cast<size_t>(maxBlock_), 0.0f);
        outR_.assign(static_cast<size_t>(maxBlock_), 0.0f);
    }
    int maxBlock() const { return maxBlock_; }
    static constexpr int kFadeLen = 64;
    // fadeIn: the input starts in the middle of audio, which would come out as a step `pre` samples later. Ramp it in
    // there (a transport start doesn't want that: it would soften the first beat).
    void reset(bool fadeIn) {
        std::fill(histL_.begin(), histL_.end(), 0.0f);
        std::fill(histR_.begin(), histR_.end(), 0.0f);
        sinceReset_ = fadeIn ? 0 : kFadeDone;
    }
    // Requires n <= maxBlock(). The result is in outL() / outR(); inL / inR are not modified.
    void process(const PhaseFir& f, const float* inL, const float* inR, int n) {
        run(f, inL, histL_, outL_, n);
        run(f, inR, histR_, outR_, n);
        if (sinceReset_ < f.pre + kFadeLen) {
            for (int i = 0; i < n; ++i) {
                const float g = std::clamp(static_cast<float>(sinceReset_ + i - f.pre) / static_cast<float>(kFadeLen), 0.0f, 1.0f);
                outL_[static_cast<size_t>(i)] *= g;
                outR_[static_cast<size_t>(i)] *= g;
            }
            sinceReset_ += n;
        }
    }
    const float* outL() const { return outL_.data(); }
    const float* outR() const { return outR_.data(); }

private:
    static void run(const PhaseFir& f, const float* in, std::vector<float>& hist, std::vector<float>& out, int n) {
        constexpr int kPast = PhaseFir::kMaxTaps - 1;
        float* x = hist.data() + kPast;  // x[i - k] is the input k samples before in[i]
        float* y = out.data();
        std::memcpy(x, in, static_cast<size_t>(n) * sizeof(float));
        std::memset(y, 0, static_cast<size_t>(n) * sizeof(float));
        int k = 0;
        for (; k + 4 <= f.taps; k += 4) {
            const float h0 = f.h[static_cast<size_t>(k)];
            const float h1 = f.h[static_cast<size_t>(k + 1)];
            const float h2 = f.h[static_cast<size_t>(k + 2)];
            const float h3 = f.h[static_cast<size_t>(k + 3)];
            const float* xk = x - k;
            for (int i = 0; i < n; ++i) y[i] += h0 * xk[i] + h1 * xk[i - 1] + h2 * xk[i - 2] + h3 * xk[i - 3];
        }
        for (; k < f.taps; ++k) {
            const float hk = f.h[static_cast<size_t>(k)];
            const float* xk = x - k;
            for (int i = 0; i < n; ++i) y[i] += hk * xk[i];
        }
        std::memmove(hist.data(), hist.data() + n, static_cast<size_t>(kPast) * sizeof(float));
    }

    static constexpr int kFadeDone = PhaseFir::kMaxPre + kFadeLen;
    int maxBlock_ = 0;
    int sinceReset_ = kFadeDone;
    std::vector<float> histL_, histR_, outL_, outR_;
};

} // namespace PdcFixer
