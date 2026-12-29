#pragma once

#include <algorithm>
#include <cmath>

namespace PdcFixer {

// Keeps a Chain End silent while something is measured and until its chain has rung out, so nobody hears what the
// test signals leave behind in a reverb, a delay or a resonant filter. Audio thread only.
class TailGate {
public:
    static constexpr double kMinHoldSec = 1.0;    // also covers the gaps between the pings of PING ALL
    static constexpr double kMaxHoldSec = 10.0;   // a chain that never gets quiet (self-oscillation) isn't kept off
    static constexpr double kQuietSec = 0.1;      // longer than half a period of anything audible
    static constexpr float kQuietLevel = 1e-3f;   // -60 dBFS
    static constexpr double kUsualDecaySec = 0.3;

    void reset() {
        holding_ = false;
        usual_ = 0.0f;
    }

    // Once per block; true: output silence. testing: a ping or the sidechain probe runs now.
    bool process(const float* l, const float* r, int n, double sr, bool testing, bool playing) {
        if (testing) {
            holding_ = true;
            held_ = quiet_ = 0.0;
            return true;
        }
        if (playing) {  // now it is music that comes in
            reset();
            return false;
        }
        float peak = 0.0f;
        for (int i = 0; i < n; ++i) peak = std::max({peak, std::fabs(l[i]), std::fabs(r[i])});
        const double sec = static_cast<double>(n) / sr;
        if (!holding_) {
            // What a stopped set plays by itself (hiss, someone on a synth) is no tail
            usual_ = std::max(peak, usual_ * static_cast<float>(std::exp(-sec / kUsualDecaySec)));
            return false;
        }
        held_ += sec;
        quiet_ = peak <= std::max(kQuietLevel, 1.4f * usual_) ? quiet_ + sec : 0.0;
        if ((held_ >= kMinHoldSec && quiet_ >= kQuietSec) || held_ >= kMaxHoldSec) holding_ = false;
        return holding_;
    }

private:
    bool holding_ = false;
    float usual_ = 0.0f;  // peak level before the measurement
    double held_ = 0.0;
    double quiet_ = 0.0;
};

} // namespace PdcFixer
