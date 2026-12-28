#pragma once

// Sidechain probe: finds which track keys a plug-in whose sidechain source is picked in Live's own plug-in
// sidechain panel (invisible to Live's API, and not lined up by Live). Every listener runs the same fixed
// round schedule on its own sample clock:
//   - a Chain Start replaces its input with quiet noise, so each probed chain carries a steady level;
//   - a Chain End sends a loud burst in the rounds its code selects and is silent otherwise (the Master's
//     End too, so nothing reaches the speakers), and measures whether its input level dipped (ducker) or
//     rose (gate) right after the burst slot.
// The Remote Script gives every key track a different code, so all keys are tested at once and the rounds
// in which a chain reacted spell the code of its key. Real-time safe: no allocation, locks or I/O.

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace PdcFixer {

struct ProbeTiming {
    int period = 0;     // samples per round
    int burstAt = 0;    // burst start inside a round
    int burstLen = 0;
    int win = 0;        // level window
    int baseFirst = 0;  // first baseline window (ends one window before the burst: tolerates start jitter)
    int baseWins = 4;
    int probeFirst = 0;
    int probeWins = 4;
};

class SidechainProbe {
public:
    static constexpr double kRoundSec = 0.7;     // mirrors PROBE_ROUND_S in the Remote Script
    static constexpr double kBurstAtSec = 0.2;
    static constexpr double kBurstSec = 0.08;    // long enough for slow attacks to pull the gain down
    static constexpr double kWinSec = 0.03;
    static constexpr double kProbeSec = 0.15;    // reaction window after the burst (+ the chain's own latency)
    static constexpr float kNoiseAmp = 0.125f;   // -18 dBFS steady test signal from a Chain Start
    // +6 dBFS RMS broadband (random-sign) key burst from a Chain End: crosses even a 0 dB threshold and gets
    // through sidechain EQ / HPF. It only ever reaches sidechain inputs and other listeners: every route ends
    // in a silent Chain End (Master too), and the Remote Script never lets an Ext. Out track burst.
    static constexpr float kBurstAmp = 2.0f;
    static constexpr double kMinReactDb = 3.0;   // smallest dip counted as a reaction (ducker)
    static constexpr double kMinRiseDb = 10.0;   // smallest rise counted (gate opening; a ducker's release is less)

    static ProbeTiming timing(double sampleRate, int chainLatency) {
        const double sr = sampleRate > 1000.0 ? sampleRate : 48000.0;
        ProbeTiming t;
        t.period = static_cast<int>(std::lround(kRoundSec * sr));
        t.burstAt = static_cast<int>(std::lround(kBurstAtSec * sr));
        t.burstLen = static_cast<int>(std::lround(kBurstSec * sr));
        t.win = std::max(64, static_cast<int>(std::lround(kWinSec * sr)));
        t.baseWins = 4;
        t.baseFirst = t.burstAt - (t.baseWins + 1) * t.win;
        t.probeFirst = t.burstAt;
        const int lat = std::max(0, chainLatency);
        const int wanted = static_cast<int>(std::ceil((kProbeSec * sr + lat) / t.win));
        const int room = (t.period - t.win - t.probeFirst) / t.win;
        t.probeWins = std::clamp(wanted, 1, std::max(1, room));
        return t;
    }

    void start(int rounds, double sampleRate, int chainLatency) {
        t_ = timing(sampleRate, chainLatency);
        rounds_ = std::max(0, rounds);
        total_ = static_cast<int64_t>(rounds_) * t_.period;
        pos_ = 0;
        result_ = 0;
        resetRound();
    }

    void stop() {
        rounds_ = 0;
        total_ = 0;
        pos_ = 0;
    }

    bool active() const { return rounds_ > 0 && pos_ < total_; }
    int result() const { return result_; }
    const ProbeTiming& timingInfo() const { return t_; }

    // Chain Start: steady noise replaces the input.
    void renderNoise(float* outL, float* outR, int n) {
        for (int i = 0; i < n; ++i) {
            const float v = noise() * kNoiseAmp;
            outL[i] = v;
            if (outR != outL) outR[i] = noise() * kNoiseAmp;
        }
        pos_ += n;
    }

    // Chain End: measure the input, output the burst for rounds in `code`, else silence. In-place safe.
    void processEnd(const float* inL, const float* inR, float* outL, float* outR, int n, int code) {
        for (int i = 0; i < n; ++i) {
            const double l = inL[i];
            const double r = inR[i];
            analyse(0.5 * (l * l + r * r));

            const int round = static_cast<int>(pos_ / t_.period);
            const int t = static_cast<int>(pos_ % t_.period);
            const bool burst = (code >> round) & 1;
            if (burst && t >= t_.burstAt && t < t_.burstAt + t_.burstLen) {
                outL[i] = noise() < 0.0f ? -kBurstAmp : kBurstAmp;
                if (outR != outL) outR[i] = noise() < 0.0f ? -kBurstAmp : kBurstAmp;
            } else {
                outL[i] = 0.0f;
                if (outR != outL) outR[i] = 0.0f;
            }
            if (++pos_ >= total_) {
                // finished: the rest of this block stays silent, the next block runs normally
                for (int k = i + 1; k < n; ++k) {
                    outL[k] = 0.0f;
                    if (outR != outL) outR[k] = 0.0f;
                }
                break;
            }
        }
    }

    // Decision used at the end of each round's reaction window (exposed for tests).
    static bool reacted(double baseMean, double baseMin, double baseMax, double probeMin, double probeMax) {
        const double spreadDb = (baseMin > 1e-12) ? 10.0 * std::log10(baseMax / baseMin) : 0.0;
        const double dip = std::pow(10.0, std::max(kMinReactDb, 2.0 * spreadDb) / 10.0);
        const double rise = std::pow(10.0, std::max(kMinRiseDb, 2.0 * spreadDb) / 10.0);
        if (baseMean > 1e-10) {
            return probeMin < baseMean / dip || probeMax > baseMean * rise;  // ducker dip / gate opening
        }
        return probeMax > 1e-7;  // silent chain (closed gate) that opened
    }

private:
    void resetRound() {
        acc_ = 0.0;
        accN_ = 0;
        baseSum_ = 0.0;
        baseMin_ = 1e300;
        baseMax_ = 0.0;
        baseCount_ = 0;
        probeMin_ = 1e300;
        probeMax_ = 0.0;
        probeCount_ = 0;
    }

    void analyse(double energy) {
        const int t = static_cast<int>(pos_ % t_.period);
        if (t == 0) resetRound();
        const int baseEnd = t_.baseFirst + t_.baseWins * t_.win;
        const int probeEnd = t_.probeFirst + t_.probeWins * t_.win;
        const bool inBase = t >= t_.baseFirst && t < baseEnd;
        const bool inProbe = t >= t_.probeFirst && t < probeEnd;
        if (inBase || inProbe) {
            acc_ += energy;
            if (++accN_ == t_.win) {
                const double v = acc_ / t_.win;
                if (inBase) {
                    baseSum_ += v;
                    baseMin_ = std::min(baseMin_, v);
                    baseMax_ = std::max(baseMax_, v);
                    ++baseCount_;
                } else {
                    probeMin_ = std::min(probeMin_, v);
                    probeMax_ = std::max(probeMax_, v);
                    ++probeCount_;
                }
                acc_ = 0.0;
                accN_ = 0;
            }
        }
        if (t == probeEnd - 1 && baseCount_ > 0 && probeCount_ > 0) {
            const int round = static_cast<int>(pos_ / t_.period);
            if (reacted(baseSum_ / baseCount_, baseMin_, baseMax_, probeMin_, probeMax_)) result_ |= (1 << round);
        }
    }

    float noise() {
        rng_ ^= rng_ << 13;
        rng_ ^= rng_ >> 17;
        rng_ ^= rng_ << 5;
        return static_cast<float>(static_cast<int32_t>(rng_)) * (1.0f / 2147483648.0f);
    }

    ProbeTiming t_ = timing(48000.0, 0);
    int rounds_ = 0;
    int64_t total_ = 0;
    int64_t pos_ = 0;
    int result_ = 0;
    uint32_t rng_ = 0x9E3779B9u;
    double acc_ = 0.0;
    int accN_ = 0;
    double baseSum_ = 0.0, baseMin_ = 1e300, baseMax_ = 0.0;
    int baseCount_ = 0;
    double probeMin_ = 1e300, probeMax_ = 0.0;
    int probeCount_ = 0;
};

} // namespace PdcFixer
