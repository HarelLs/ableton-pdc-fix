// Stand-in for Ableton Live on the web: the Remote Script bridge, the audio hub and the audio itself.
// Everything here is made up. If the UI starts calling a new bridge or hub function, the web build fails
// to link until a stand-in for it is added here.
#include "core/pdc_hub.h"
#include "core/pdc_version.h"
#include "master/pdc_master_spectrum.h"
#include "master/pdc_remote_client.h"

#include <emscripten.h>

#include <algorithm>
#include <cmath>
#include <memory>

using namespace PdcFixer;

EM_JS(void, js_selected_track, (const char* name), { Module.onSelectTrack?.(UTF8ToString(name)); });

namespace {

struct DemoTrack {
    const char* name;
    int samples;
    char kind;  // 'P' pingable, 'V' pingable but varies with frequency, 'L' Live's own figure
    int align;  // sidechain pad shown after the name, 0 = none
};
constexpr DemoTrack kTracks[] = {
    {"Kick", 131, 'P', 0},          {"Perc Bus", 9555, 'P', 78},    {"Bass", 1280, 'P', 131},
    {"Lead Synth", 512, 'P', 0},    {"Guitars", 2140, 'P', 0},      {"Analog EQ Bus", 256, 'V', 0},
    {"[GRP] Drums", 78, 'P', 0},    {"[RET] Reverb", 1024, 'L', 0}, {"[RET] Delay", 0, 'L', 0},
    {"Master", 64, 'L', 0},
};
constexpr int kTrackCount = static_cast<int>(sizeof(kTracks) / sizeof(kTracks[0]));
constexpr int kPingable = 7;
constexpr int kPhaseFixDelay = 212;  // samples Phase Fix adds on the 'V' track

struct Demo {
    enum Job { kIdle, kInserting, kPinging };
    int added = kTrackCount;
    bool starts = true;
    int measured = kPingable;
    int mode = 1;
    int bypass = 0;
    bool phaseFix = false;  // on the 'V' track
    bool readSet = false;   // READ .ALS (off by default; the preview has no set to read)
    Job job = kIdle;
    double since = 0.0;
    std::string message;  // overrides the "Synced..." line until the next action
} demo;

bool insertingWithStarts = false;

// Advances timed jobs (inserting, pinging) from the clock.
void advance() {
    const double ms = emscripten_get_now() - demo.since;
    if (demo.job == Demo::kInserting) {
        const int done = static_cast<int>(ms / 220.0);
        demo.added = std::min(done, kTrackCount);
        if (done <= kTrackCount) {
            demo.message = "Inserting listeners (" + std::to_string(kTrackCount - demo.added) + " left)...";
        } else if (ms < 220.0 * (kTrackCount + 1) + 1600.0) {
            demo.message = "Inserted " + std::to_string(kTrackCount) + " End + " +
                           std::to_string(insertingWithStarts ? kPingable : 0) + " Start + 2 Sync Point VST3(s).";
        } else {
            demo.job = Demo::kIdle;
            demo.message.clear();
        }
    } else if (demo.job == Demo::kPinging) {
        demo.measured = std::min(static_cast<int>(ms / 280.0), kPingable);
        if (ms > 280.0 * kPingable + 300.0) {
            demo.job = Demo::kIdle;
            demo.message.clear();
        }
    }
}

std::string syncedLine() {
    if (!demo.added) return "Click AUTO ADD LISTENERS to insert PDCFixer Listener across tracks.";
    if (demo.bypass) return "BYPASS ON (0-latency passthrough)";
    std::string line = demo.mode ? "Synced (MAX LATENCY)." : "Synced (MIN LATENCY - 0 extra delay).";
    if (demo.measured == kPingable) line += " 6 sidechain key(s) sample-aligned.";
    return line;
}

std::vector<TrackLatencyRow> rows() {
    std::vector<TrackLatencyRow> out;
    int pinged = 0;
    for (int i = 0; i < demo.added; ++i) {
        const DemoTrack& t = kTracks[i];
        TrackLatencyRow row;
        row.trackId = i + 1;
        row.channel = i + 1;
        row.listenerVersion = kVersionCode;
        row.name = t.name;
        row.type = "LOM";
        row.samples = t.kind == 'L' ? t.samples : 0;
        int confidence = -1;
        if (t.kind != 'L' && demo.starts) {
            const bool done = pinged++ < demo.measured;
            row.type = "PING";
            row.samples = done ? t.samples : 0;
            if (done && t.align && !demo.bypass) row.name += "  [ALIGN +" + std::to_string(t.align) + "]";
            confidence = done ? (t.kind == 'V' ? 30 : 100) : -1;
        }
        const bool varies = confidence >= 0 && t.kind == 'V';
        const bool aligned = varies && demo.phaseFix && !demo.bypass;
        row.phaseFix = t.kind == 'V' && demo.phaseFix;
        if (aligned) row.samples += kPhaseFixDelay;
        auto& slot = PdcHub::instance().channel(row.channel);
        slot.pingConfidence.store(confidence);
        slot.phaseDelay.store(varies ? kPhaseFixDelay : 0);
        slot.phaseState.store(static_cast<int>(aligned  ? PhaseState::Active
                                               : varies ? PhaseState::Available
                                                        : PhaseState::None));
        out.push_back(row);
    }
    return out;
}

// Tracks whose unreported latency the fix is currently correcting.
int fixedChannels(int& maxSamples) {
    int count = 0;
    maxSamples = 0;
    if (demo.bypass) return 0;
    for (const auto& row : rows()) {
        if (row.type == "PING" && row.samples > 0) {
            ++count;
            maxSamples = std::max(maxSamples, row.samples);
        }
    }
    return count;
}

} // namespace

/* ---------- Audio ---------- */

namespace PdcWeb {

std::shared_ptr<MasterSpectrumRing> ring() {
    static auto shared = std::make_shared<MasterSpectrumRing>();
    return shared;
}

void reset() {
    demo = Demo{};
    ring()->reset();
}

// Pink-ish noise and a few notes as the mix; its high-passed copy stands in for the timing residual.
void feedAudio(double seconds) {
    static uint32_t seed = 1;
    static double time = 0.0;
    static float b0 = 0, b1 = 0, b2 = 0, low = 0;
    constexpr double kRate = 48000.0;
    constexpr double kTau = 6.283185307179586;
    const int count = static_cast<int>(std::clamp(seconds, 0.0, 0.2) * kRate);
    if (count <= 0) return;
    int maxSamples = 0;
    const bool differs = fixedChannels(maxSamples) > 0;
    const uint64_t start = ring()->beginBlock();
    double residual = 0.0;
    for (int i = 0; i < count; ++i) {
        time += 1.0 / kRate;
        seed = seed * 1664525u + 1013904223u;
        const float white = static_cast<float>(seed >> 8) / 8388608.0f - 1.0f;
        b0 = 0.99765f * b0 + white * 0.0990460f;
        b1 = 0.96300f * b1 + white * 0.2965164f;
        b2 = 0.57000f * b2 + white * 1.0526913f;
        const float beat = static_cast<float>(std::exp(-6.0 * std::fmod(time, 0.5)));
        const float mix = 0.02f * (b0 + b1 + b2 + white * 0.1848f) +
                          static_cast<float>(0.12 * beat * std::sin(kTau * 55.0 * time) +
                                             0.03 * std::sin(kTau * 146.8 * time) +
                                             0.015 * std::sin(kTau * 440.0 * time) +
                                             0.008 * std::sin(kTau * 880.0 * time));
        low += 0.085f * (mix - low);  // about 700 Hz
        const float diff = differs ? mix - low : 0.0f;
        residual += static_cast<double>(diff) * diff;
        ring()->writeFrame(start + static_cast<uint64_t>(i), mix, mix, diff, diff);
    }
    ring()->endBlock(start + static_cast<uint64_t>(count), kRate);
    PdcHub::instance().setLiveNullRmsDb(
        differs ? static_cast<float>(10.0 * std::log10(residual / count + 1e-12)) : -120.0f);
}

} // namespace PdcWeb

/* ---------- Audio hub stand-in ---------- */

namespace PdcFixer {

PdcHub::PdcHub() = default;

PdcHub& PdcHub::instance() {
    static PdcHub* hub = new PdcHub();
    return *hub;
}

ChannelSlot& PdcHub::channel(int ch1Based) { return channels_[std::clamp(ch1Based, 1, kNumChannels) - 1]; }
void PdcHub::setLiveNullEnabled(bool enabled) { liveNullEnabled_.store(enabled); }
void PdcHub::setNullAnalysisEnabled(bool enabled) { nullAnalysis_.store(enabled); }
int PdcHub::liveNullStats(int& outMaxUnreported) const { return fixedChannels(outMaxUnreported); }

/* ---------- Remote Script stand-in (messages as in surface.py) ---------- */

RemoteBridgeClient::RemoteBridgeClient() = default;
RemoteBridgeClient::~RemoteBridgeClient() = default;
void RemoteBridgeClient::start() {}
void RemoteBridgeClient::stop() {}

void RemoteBridgeClient::setDesiredState(int mode, int bypass) {
    demo.mode = mode;
    demo.bypass = bypass;
}

bool RemoteBridgeClient::postState(int mode, int bypass) {
    setDesiredState(mode, bypass);
    return true;
}

void RemoteBridgeClient::requestScan(int mode, int bypass) {
    setDesiredState(mode, bypass);
    if (demo.job == Demo::kIdle) demo.message.clear();
}

void RemoteBridgeClient::requestAutoInsert(int withStart, int mode, int bypass) {
    setDesiredState(mode, bypass);
    if (demo.job != Demo::kIdle) return;
    if (demo.added == kTrackCount && (!withStart || demo.starts)) {
        demo.message = "All audio tracks already have PDCFixer Listener VST3!";
        return;
    }
    insertingWithStarts = withStart != 0;
    demo.starts = insertingWithStarts;
    demo.added = 0;
    demo.measured = 0;
    demo.job = Demo::kInserting;
    demo.since = emscripten_get_now();
    demo.message = "Inserting " + std::to_string(kTrackCount) + " PDCFixer Listener VST3(s) via Live Browser...";
}

void RemoteBridgeClient::requestPingAll(int mode, int bypass) {
    setDesiredState(mode, bypass);
    if (demo.job != Demo::kIdle) return;
    if (bypass) {
        demo.message = "Turn BYPASS OFF before running Ping.";
    } else if (!demo.added || !demo.starts) {
        demo.message = "No Start+End pairs yet. Enable ADD PRE-FX LISTENERS + AUTO ADD.";
    } else {
        demo.measured = 0;
        demo.job = Demo::kPinging;
        demo.since = emscripten_get_now();
        demo.message = "Pinging " + std::to_string(kPingable) + " channel(s)...";
    }
}

void RemoteBridgeClient::requestRemoveAll(int mode, int bypass) {
    setDesiredState(mode, bypass);
    const int removed = demo.added + (demo.starts ? kPingable : 0);
    demo = Demo{};
    demo.added = 0;
    demo.starts = false;
    demo.measured = 0;
    demo.mode = mode;
    demo.bypass = bypass;
    demo.message = "Removed " + std::to_string(removed) + " PDCFixer Listener VST3(s).";
}

void RemoteBridgeClient::requestStop() {
    advance();
    demo.job = Demo::kIdle;
    demo.message = "Stopped.";
}

void RemoteBridgeClient::requestSetBypass(int bypass, int mode) {
    setDesiredState(mode, bypass);
    demo.message = bypass ? "BYPASS ON (0-latency passthrough)" : "BYPASS OFF (PDCFIX active)";
}

void RemoteBridgeClient::requestPhaseFix(int64_t trackId, bool on, int mode, int bypass) {
    setDesiredState(mode, bypass);
    if (demo.job != Demo::kIdle || trackId < 1 || trackId > kTrackCount || kTracks[trackId - 1].kind != 'V') return;
    demo.phaseFix = on;
    demo.message = std::string("Phase Fix ") + (on ? "on" : "off") + " on '" + kTracks[trackId - 1].name + "'.";
}

void RemoteBridgeClient::requestSelectTrack(int64_t trackId) {
    if (trackId >= 1 && trackId <= kTrackCount) js_selected_track(kTracks[trackId - 1].name);
}

// (no track of the preview hides that much)
void RemoteBridgeClient::requestLongLatency(int64_t, int, int mode, int bypass) { setDesiredState(mode, bypass); }

void RemoteBridgeClient::requestReadSet(bool on, int mode, int bypass) {
    setDesiredState(mode, bypass);
    demo.readSet = on;
    demo.message = on ? "READ .ALS on: the saved set is read on this computer only, and never changed."
                      : "READ .ALS off: your saved set is not opened any more. PING ALL finds hidden sidechains without it.";
}

RemoteSnapshot RemoteBridgeClient::snapshot() const {
    advance();
    RemoteSnapshot snap;
    snap.connected = true;
    snap.busy = demo.job != Demo::kIdle;
    snap.scriptVersion = PDCFIXER_VERSION_STR;
    snap.readSet = demo.readSet ? 1 : 0;
    snap.rows = rows();
    snap.onCount = static_cast<int>(snap.rows.size());
    for (const auto& row : snap.rows) {
        if (row.type == "PING") ++snap.pingCount;
        snap.maxLat = std::max(snap.maxLat, row.samples);
    }
    snap.status = demo.message.empty() ? syncedLine() : demo.message;
    return snap;
}

} // namespace PdcFixer
