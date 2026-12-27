#pragma once

#include <array>
#include <atomic>

namespace PdcFixer {

enum class Role : int {
    End = 0,
    Start = 1,
    Master = 2
};

enum class CompMode : int {
    GridSync = 0,
    AlignTracks = 1
};

struct ChannelSlot {
    // Reference-counted so cloning a plugin on Ch1 and reassigning it to Ch2 never wipes out Ch1!
    std::atomic<int> endCount{0};
    std::atomic<int> startCount{0};
    std::atomic<bool> pingRequested{false};
    std::atomic<bool> pingInFlight{false};
    std::atomic<int> pingElapsed{0};
    std::atomic<int> measuredLatency{-1};  // -1 = not pinged yet
    std::atomic<int> activeLatency{0};     // current effective latency (samples)

    bool hasEnd() const { return endCount.load(std::memory_order_relaxed) > 0; }
    bool hasStart() const { return startCount.load(std::memory_order_relaxed) > 0; }
};

class PdcHub {
public:
    static constexpr int kNumChannels = 128;

    static PdcHub& instance();

    ChannelSlot& channel(int ch1Based);
    void requestPing(int ch1Based);
    void requestPingAll();
    bool isAnyPingInFlight() const;
    int computeGlobalMaxLatency() const;
    void resetAll();

    std::atomic<int> masterCount{0};
    std::atomic<int> globalMode{0}; // 0=GridSync (Auto Closest Bar), 1=AlignTracks
    std::atomic<int> globalGrid{2}; // Kept for state compatibility (Auto Closest Bar is always used)

    bool hasMaster() const { return masterCount.load(std::memory_order_relaxed) > 0; }

private:
    PdcHub() = default;
    std::array<ChannelSlot, kNumChannels> channels_{};
};

// Computes closest-bar Grid Sync delay: smallest non-negative delay making
// (chainLatency + delay) an exact whole multiple of 1 musical bar
// using the host's BPM and time signature (defaults to 4/4).
inline int computeClosestBarDelay(int chainLatency, double bpm, double sampleRate,
                                  int timeSigNum, int timeSigDen, int maxDelay) {
    if (chainLatency <= 0 || bpm <= 0.0 || sampleRate <= 0.0) return 0;
    const double num = (timeSigNum > 0) ? static_cast<double>(timeSigNum) : 4.0;
    const double den = (timeSigDen > 0) ? static_cast<double>(timeSigDen) : 4.0;
    const double beatsPerBar = num * (4.0 / den);
    const double barExact = (60.0 / bpm) * beatsPerBar * sampleRate;
    const int barSamples = static_cast<int>(barExact + 0.5);
    if (barSamples <= 0) return 0;
    const int rem = chainLatency % barSamples;
    if (rem == 0) return 0;
    const int delay = barSamples - rem;
    return (delay > maxDelay) ? maxDelay : delay;
}

// Legacy helper kept for backward compatibility in tests
inline int computeGridWrapDelay(int chainLatency, double bpm, double sampleRate, int /*gridIndex*/, int maxDelay) {
    return computeClosestBarDelay(chainLatency, bpm, sampleRate, 4, 4, maxDelay);
}

} // namespace PdcFixer
