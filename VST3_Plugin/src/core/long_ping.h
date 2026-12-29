#pragma once

#include "core/ping_correlator.h"

namespace PdcFixer {

// Goes on listening when a ping found nothing within the normal limit (kMaxPingUnreported): a linear-phase EQ in a
// large FFT mode can hide 8000 samples and more. The correlator's window moves on in steps, with enough overlap that
// each possible arrival lies completely inside one of them, so no longer buffer is needed. Audio thread only.
//
// An arrival at the end of a window can be cut off, or its first ringing can match a little. So the window after the
// first match is looked at too, and the clearer of the two counts.
class LongPing {
public:
    using Result = PingCorrelator::Result;

    void reset() {
        active_ = false;
        first_ = Result{};
    }
    void begin() {
        active_ = true;
        first_ = Result{};
    }
    bool active() const { return active_; }
    const Result& firstMatch() const { return first_; }

    // Call after every sample pushed. True once the search is over: `out` is the result (matchedProbe = false: nothing
    // came), and `corr` holds the window it came from, for designPhaseFir(). lastStart: where the last window may begin.
    bool step(PingCorrelator& corr, int lastStart, double sampleRate, Result& out) {
        if (!active_ || !corr.full()) return false;
        const Result r = corr.analyze(sampleRate);
        if (first_.matchedProbe) {
            active_ = false;
            if (r.matchedProbe && r.psr > first_.psr) {
                out = r;
            } else {
                corr.restoreWindow();
                out = corr.analyze(sampleRate);
            }
            return true;
        }
        if (r.matchedProbe) {
            first_ = r;
            corr.saveWindow();
        } else if (corr.windowStart() + PingCorrelator::kHop > lastStart) {
            active_ = false;
            out = Result{};
            return true;
        }
        corr.nextWindow();
        return false;
    }

private:
    bool active_ = false;
    Result first_{};
};

} // namespace PdcFixer
