#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <memory>

namespace PdcFixer {

enum class Role : int {
    End = 0,
    Start = 1,
    Master = 2
};

// Where the Remote Script placed this listener in the track's device chain.
// ChainEnd + Role::End  = classic End listener (ping receiver, key-side sidechain pad).
// SyncPoint + Role::End = listener placed immediately BEFORE a sidechain/tempo-synced device:
//                         applies the exact Align Delay (+ optional bar wrap), never takes part in pings.
enum class Position : int {
    ChainEnd = 0,
    ChainStart = 1,
    SyncPoint = 2
};

enum class CompMode : int {
    GridSync = 0,
    AlignTracks = 1
};

// What a Chain End can do about frequency-dependent latency (VAR tracks)
enum class PhaseState : int {
    None = 0,      // constant latency, or not pinged
    Available = 1, // a correction is ready, Phase Fix is off
    Active = 2,    // every frequency aligned
    Unusable = 3,  // too long or too distorted for a clean correction
    Moving = 4     // two pings disagree (modulation): nothing fixed can align it
};

struct ChannelSlot {
    // Reference-counted so cloning a plugin on Ch1 and reassigning it to Ch2 never wipes out Ch1!
    std::atomic<int> endCount{0};
    std::atomic<int> startCount{0};
    std::atomic<bool> pingRequested{false};
    std::atomic<bool> pingInFlight{false};
    std::atomic<int> pingElapsed{0};
    std::atomic<int> measuredLatency{-1};  // -1 = not pinged yet
    std::atomic<int> manualAtPing{-1};     // manualLatency snapshot at last completed ping
    std::atomic<int> startLatency{0};      // reported latency in front of the Chain Start
    std::atomic<int> preAtPing{-1};        // preLatency snapshot at last completed ping
    std::atomic<uint32_t> measOwner{0};    // Chain End instance that stored the ping result (channels move
                                           // when tracks are added or deleted, so each End keeps its own)
    std::atomic<int> activeLatency{0};     // current effective latency (samples)
    std::atomic<int> unreportedLat{0};     // live unreported latency reported to host (samples)
    std::atomic<int> pingConfidence{-1};   // -1 = not pinged, 0..100 = GCC-PHAT confidence (<50 = VAR dispersion)
    std::atomic<int> pingDispersion{0};    // max - min lag across frequency bands (0 = constant)
    std::atomic<int> pingVarBands{0};      // bitmask of bands lagging >= 3 smp
    std::atomic<int> pingVarLoHz{0};       // lowest Hz of dispersed band(s)
    std::atomic<int> pingVarHiHz{0};       // highest Hz of dispersed band(s)
    std::atomic<int> phaseState{0};        // PhaseState
    std::atomic<int> phaseDelay{0};        // samples the phase correction adds (or would add) to this track
    // Effective 2x2 stereo mixer matrix (outL = gLL*inL + gLR*inR, outR = gRL*inL + gRR*inR), updated by Remote Script
    std::atomic<float> mixGainL{1.0f};     // L->L linear gain (0 if muted/Master/hard-right)
    std::atomic<float> mixGainR{1.0f};     // R->R linear gain (0 if muted/Master/hard-left)
    std::atomic<float> mixCrossLR{0.0f};   // R->L linear gain (non-zero in Split Stereo Pan)
    std::atomic<float> mixCrossRL{0.0f};   // L->R linear gain (non-zero in Split Stereo Pan)
    std::atomic<int> nullDelay{0};         // samples Live delays this End's input before the Master, relative to the
                                           // latest track (Remote Script); lines residuals up on the null timeline
    std::atomic<bool> inRack{false};       // Chain End is inside a rack chain: reports latency, never writes NULL

    static constexpr int kMaxSendRoutes = 4;
    struct SendRoute {
        std::atomic<int> nullDelay{0};
        std::atomic<float> gainL{0.0f};
        std::atomic<float> gainR{0.0f};
        std::atomic<float> crossLR{0.0f};
        std::atomic<float> crossRL{0.0f};
    };
    std::array<SendRoute, kMaxSendRoutes> sendRoutes_{};

    void setMixGain(float g) {
        mixGainL.store(g, std::memory_order_relaxed);
        mixGainR.store(g, std::memory_order_relaxed);
        mixCrossLR.store(0.0f, std::memory_order_relaxed);
        mixCrossRL.store(0.0f, std::memory_order_relaxed);
    }
    void setMixMatrix(float gLL, float gLR, float gRL, float gRR) {
        mixGainL.store(gLL, std::memory_order_relaxed);
        mixCrossLR.store(gLR, std::memory_order_relaxed);
        mixCrossRL.store(gRL, std::memory_order_relaxed);
        mixGainR.store(gRR, std::memory_order_relaxed);
    }
    void setSendRoute(int idx, int delay, float gLL, float gLR, float gRL, float gRR) {
        if (idx < 0 || idx >= kMaxSendRoutes) return;
        auto& s = sendRoutes_[static_cast<size_t>(idx)];
        s.nullDelay.store(delay, std::memory_order_relaxed);
        s.gainL.store(gLL, std::memory_order_relaxed);
        s.crossLR.store(gLR, std::memory_order_relaxed);
        s.crossRL.store(gRL, std::memory_order_relaxed);
        s.gainR.store(gRR, std::memory_order_relaxed);
    }
    void clearSendRoutes(int from = 0) {
        for (int i = from < 0 ? 0 : from; i < kMaxSendRoutes; ++i) {
            auto& s = sendRoutes_[static_cast<size_t>(i)];
            s.nullDelay.store(0, std::memory_order_relaxed);
            s.gainL.store(0.0f, std::memory_order_relaxed);
            s.crossLR.store(0.0f, std::memory_order_relaxed);
            s.crossRL.store(0.0f, std::memory_order_relaxed);
            s.gainR.store(0.0f, std::memory_order_relaxed);
        }
    }
    bool hasMixGain() const {
        if (mixGainL.load(std::memory_order_relaxed) > 0.0f ||
            mixGainR.load(std::memory_order_relaxed) > 0.0f ||
            mixCrossLR.load(std::memory_order_relaxed) > 0.0f ||
            mixCrossRL.load(std::memory_order_relaxed) > 0.0f) {
            return true;
        }
        for (const auto& s : sendRoutes_) {
            if (s.gainL.load(std::memory_order_relaxed) > 0.0f ||
                s.gainR.load(std::memory_order_relaxed) > 0.0f ||
                s.crossLR.load(std::memory_order_relaxed) > 0.0f ||
                s.crossRL.load(std::memory_order_relaxed) > 0.0f) {
                return true;
            }
        }
        return false;
    }

    bool hasEnd() const { return endCount.load(std::memory_order_relaxed) > 0; }
    bool hasStart() const { return startCount.load(std::memory_order_relaxed) > 0; }
};

class PdcHub {
public:
    static constexpr int kNumChannels = 128;
    // Lock-free same-pass live null timeline (131072 stereo frames, 2 MB), addressed by Master Control's own
    // free-running sample counter (masterFreePos), not by projectTimeSamples (frozen while stopped).
    // On each DAW audio callback, all tracks run before Master: a Chain End with unreportedLat > 0 adds
    // (x(t) - x(t - unreportedLat)) * mixGain at timeline position masterFreePos + i + nullDelay, where
    // nullDelay is the delay Live's PDC adds between that End's input and the Master (relative to the latest
    // track). Master consumes & clears position masterFreePos + i, then advances masterFreePos by its block.
    // So residuals of tracks with different latencies line up exactly like the mix does.
    // Master drains its block on every callback (NULL or DIFF on or off); a track only writes when Master ran since
    // its own last block. Anything that could leave data on the timeline that Master won't consume in order
    // (Master skipped a callback, a track's nullDelay changed) marks it stale and Master clears it first.
    static constexpr size_t kNullBusFrames = 131072;
    static constexpr size_t kNullBusMask = kNullBusFrames - 1;
    static constexpr int kMaxNullBlock = 16384;  // longest block written / read (longer blocks: the rest is skipped)
    static constexpr int kMaxNullDelay = static_cast<int>(kNullBusFrames) - kMaxNullBlock;  // ~2.4 s at 48 kHz
    static constexpr float kNullFixedScale = 8388608.0f; // 2^23: 24-bit precision
    static constexpr float kNullMaxAbs = 8.0f;           // +18 dBFS per contribution and per summed sample

    static PdcHub& instance();

    ChannelSlot& channel(int ch1Based);
    void requestPing(int ch1Based);
    void requestPingAll();
    void cancelPings();  // give up on pings whose Start or End stopped running
    bool isAnyPingInFlight() const;
    int computeGlobalMaxLatency() const;
    void resetAll();

    void setLiveNullEnabled(bool enabled);
    bool liveNullEnabled() const { return liveNullEnabled_.load(std::memory_order_acquire); }
    // The DIFF analyzer needs the very same residual the NULL monitor plays, without playing it: while its
    // panel is open the tracks keep writing the timeline and Master feeds it to the spectrum ring.
    void setNullAnalysisEnabled(bool enabled);
    bool nullAnalysisEnabled() const { return nullAnalysis_.load(std::memory_order_acquire); }
    bool nullBusWanted() const { return liveNullEnabled() || nullAnalysisEnabled(); }
    static int64_t quantizeNull(float d) {
        if (!std::isfinite(d)) return 0;  // NaN would pass std::clamp and lround(NaN) is unspecified
        return static_cast<int64_t>(std::llround(std::clamp(d, -kNullMaxAbs, kNullMaxAbs) * kNullFixedScale));
    }
    void addLiveNullSample(uint64_t pos, float dL, float dR) {
        const size_t idx = static_cast<size_t>(pos) & kNullBusMask;
        nullAccL_[idx].fetch_add(quantizeNull(dL), std::memory_order_relaxed);
        nullAccR_[idx].fetch_add(quantizeNull(dR), std::memory_order_relaxed);
    }
    void consumeLiveNullSample(uint64_t pos, float& outL, float& outR) {
        const size_t idx = static_cast<size_t>(pos) & kNullBusMask;
        const int64_t qL = nullAccL_[idx].exchange(0, std::memory_order_relaxed);
        const int64_t qR = nullAccR_[idx].exchange(0, std::memory_order_relaxed);
        outL = std::clamp(static_cast<float>(qL) * (1.0f / kNullFixedScale), -kNullMaxAbs, kNullMaxAbs);
        outR = std::clamp(static_cast<float>(qR) * (1.0f / kNullFixedScale), -kNullMaxAbs, kNullMaxAbs);
    }
    // Only one PDCFixer Control may consume the null timeline and feed the analyzer. The first one to run owns them
    // until it is deactivated or removed; one that merely stopped running loses them to the next after `patience`
    // samples without progress. seenPos / idle are the caller's own bookkeeping (audio thread).
    bool ownsMaster(uint32_t serial, int n, int64_t patience, uint64_t& seenPos, int64_t& idle) {
        uint32_t cur = masterOwner_.load(std::memory_order_relaxed);
        if (cur == serial) return true;
        if (cur != 0) {
            const uint64_t pos = masterFreePos();
            if (pos != seenPos) {
                seenPos = pos;
                idle = 0;
                return false;
            }
            idle += n;
            if (idle < patience) return false;
        }
        idle = 0;
        return masterOwner_.compare_exchange_strong(cur, serial, std::memory_order_relaxed);
    }
    void releaseMaster(uint32_t serial) {
        masterOwner_.compare_exchange_strong(serial, 0, std::memory_order_relaxed);
    }
    uint32_t masterOwner() const { return masterOwner_.load(std::memory_order_relaxed); }
    uint64_t masterFreePos() const { return masterFreePos_.load(std::memory_order_relaxed); }
    void markNullStale() { nullStale_.store(true, std::memory_order_relaxed); }
    // Master (audio thread, before it reads): clear the whole timeline if a track flagged it stale.
    // Bounded work (2 x 131072 stores), only after such an event.
    void clearNullIfStale() {
        if (!nullStale_.exchange(false, std::memory_order_relaxed)) return;
        for (auto& v : nullAccL_) v.store(0, std::memory_order_relaxed);
        for (auto& v : nullAccR_) v.store(0, std::memory_order_relaxed);
    }
    uint64_t advanceMasterFreePos(int n) {
        return masterFreePos_.fetch_add(static_cast<uint64_t>(std::max(0, n)), std::memory_order_relaxed);
    }
    void setLiveNullRmsDb(float db) { liveNullRmsDb_.store(db, std::memory_order_relaxed); }
    float liveNullRmsDb() const { return liveNullRmsDb_.load(std::memory_order_relaxed); }
    int liveNullStats(int& outMaxUnreported) const;

    std::atomic<int> masterCount{0};
    std::atomic<int> globalMode{0}; // 0=GridSync (Auto Closest Bar), 1=AlignTracks
    std::atomic<int> globalGrid{2}; // Kept for state compatibility (Auto Closest Bar is always used)

    bool hasMaster() const { return masterCount.load(std::memory_order_relaxed) > 0; }

private:
    PdcHub();
    std::array<ChannelSlot, kNumChannels> channels_{};
    static_assert(std::atomic<int64_t>::is_always_lock_free, "the null bus must stay lock-free");
    std::array<std::atomic<int64_t>, kNullBusFrames> nullAccL_{};
    std::array<std::atomic<int64_t>, kNullBusFrames> nullAccR_{};
    std::atomic<bool> liveNullEnabled_{false};
    std::atomic<bool> nullAnalysis_{false};
    std::atomic<uint64_t> masterFreePos_{0};
    std::atomic<uint32_t> masterOwner_{0};
    std::atomic<bool> nullStale_{false};
    std::atomic<float> liveNullRmsDb_{-120.0f};
};

// Audio-thread -> UI-thread latency-change mailbox, one per Listener instance. The processor only writes
// atomics from process() (lock-free, no allocation); the controller polls on a UI-thread timer with
// debounce/hysteresis and calls IComponentHandler::restartComponent(kLatencyChanged) on the UI thread.
struct LatencyMailbox {
    std::atomic<bool> dirty{false};
    std::atomic<int> desiredLatency{0};
    std::atomic<bool> playing{false};
};

// Maps the token the processor sends to its controller (IConnectionPoint message) to the mailbox.
// Non-RT: used only from initialize/terminate/notify.
class LatencyMailboxRegistry {
public:
    static LatencyMailboxRegistry& instance();
    int64_t add(const std::shared_ptr<LatencyMailbox>& mailbox);
    void remove(int64_t token);
    std::shared_ptr<LatencyMailbox> find(int64_t token);

private:
    LatencyMailboxRegistry() = default;
    struct Impl;
    Impl& impl();
};

// Computes closest-bar Grid Sync delay: smallest non-negative delay making
// (chainLatency + delay) an exact whole multiple of 1 musical bar
// using the host's BPM and time signature (defaults to 4/4). 0 when the wrap doesn't fit maxDelay: a partial
// bar lines up with nothing. `bars` > 1 wraps to that many bars (an LFO shape that long); when that doesn't fit, to
// one bar. Keep bit-identical with closest_bar_delay() in timing.py.
inline int computeClosestBarDelay(int chainLatency, double bpm, double sampleRate,
                                  int timeSigNum, int timeSigDen, int maxDelay, int bars = 1) {
    if (chainLatency <= 0 || bpm <= 0.0 || sampleRate <= 0.0) return 0;
    const double num = (timeSigNum > 0) ? static_cast<double>(timeSigNum) : 4.0;
    const double den = (timeSigDen > 0) ? static_cast<double>(timeSigDen) : 4.0;
    const double beatsPerBar = num * (4.0 / den);
    const double oneBar = (60.0 / bpm) * beatsPerBar * sampleRate;
    if (bars > 1) {
        const double cycle = oneBar * bars;
        if (cycle >= 1.0 && cycle < 2147483647.0) {
            const int cycleSamples = static_cast<int>(cycle + 0.5);
            const int over = chainLatency % cycleSamples;
            if (over == 0) return 0;
            if (cycleSamples - over <= maxDelay) return cycleSamples - over;
        }
    }
    const double barExact = oneBar;
    if (!(barExact >= 1.0 && barExact < 2147483647.0)) return 0;
    const int barSamples = static_cast<int>(barExact + 0.5);
    const int rem = chainLatency % barSamples;
    if (rem == 0) return 0;
    const int delay = barSamples - rem;
    return (delay > maxDelay) ? 0 : delay;
}

// Grid step 1 (0.25) on a Chain End marks it as inside a rack chain (no NULL writes; mirrors _GRID_RACK_END).
constexpr int kGridRackEnd = 1;

// Bars a Sync Point wraps to, from the listener's (formerly unused) Grid steps: 0..2 = 1, 3 = 2, 4 = 4 bars.
// Mirrors _GRID_FOR_BARS in constants.py; older builds ignore Grid and wrap to one bar.
inline int wrapBarsFromGrid(int grid) {
    return grid >= 4 ? 4 : (grid == 3 ? 2 : 1);
}

// Legacy helper kept for backward compatibility in tests
inline int computeGridWrapDelay(int chainLatency, double bpm, double sampleRate, int /*gridIndex*/, int maxDelay) {
    return computeClosestBarDelay(chainLatency, bpm, sampleRate, 4, 4, maxDelay);
}

} // namespace PdcFixer
