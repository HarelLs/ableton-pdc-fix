#pragma once

#include "pluginterfaces/base/funknown.h"
#include "pluginterfaces/vst/vsttypes.h"
#include "core/pdc_version.h"
#include <cstdint>

namespace PdcFixer {

// Processor -> controller IConnectionPoint message carrying the LatencyMailboxRegistry token.
constexpr const char* kLatencyMailboxMsgId = "PdcLatencyMailbox";

static const Steinberg::FUID kProcessorUID(0x5B8F32C0, 0x1A2B4C3D, 0x9E8D7C6B, 0x20394857);
static const Steinberg::FUID kControllerUID(0x5B8F32C1, 0x1A2B4C3D, 0x9E8D7C6B, 0x20394858);

static const Steinberg::FUID kMasterProcessorUID(0x5B8F32C2, 0x1A2B4C3D, 0x9E8D7C6B, 0x20394859);
static const Steinberg::FUID kMasterControllerUID(0x5B8F32C3, 0x1A2B4C3D, 0x9E8D7C6B, 0x2039485A);

enum ParamIds : Steinberg::Vst::ParamID {
    kParamRole = 100,             // 0 = End, 1 = Start, 2 = Master
    kParamChannel = 101,          // 1..128
    kParamMode = 102,             // 0 = Min Latency, 1 = Max Latency
    kParamGrid = 103,             // Legacy grid param
    kParamManualLatency = 104,    // 0..240000 samples (auto-filled by LOM or manual)
    kParamPing = 105,             // Momentary trigger (Ping this channel, or Ping All on Master)
    kParamMeasuredLatency = 106,  // Read-only output (0..240000 samples)
    kParamPreLatency = 107,       // 0..240000 samples (End: pre-Start LOM latency; Sync Point: upstream offset)
    kParamDirectDelay = 108,      // 0..262143 samples — exact Align Delay pushed by the Remote Script
    kParamPosition = 109,         // 0 = Chain End, 1 = Chain Start, 2 = Sync Point (before a sidechain/synced device)
    // Sidechain probe (finds keys picked in Live's plug-in sidechain panel, which the API hides)
    kParamProbeRounds = 110,      // 0 = idle, N = run N rounds (the last one is a silent control round)
    kParamProbeCode = 111,        // Chain End: bit r set = send a burst in round r
    kParamProbeResult = 112,      // Chain End output: bit r set = its input level reacted in round r
    kParamListenerId = 113,       // stable ID assigned by the Remote Script (persisted)
    kParamProbeKey = 114,         // Sync Point: Listener ID of the key track's Chain End (persisted)
    kParamListenerVersion = 115,  // running build's version code (pdc_version.h); Master Control compares it
    // 116 was legacy kParamPhaseFix (removed; moved to standalone repo — keep ID reserved)
    kParamSwitchDelay = 117,      // samples of the hidden latency in front that are missing now (effect switched off)
    kParamMatchCount = 118,       // Chain End / Sync Point output: goes up with every ping that found a match (wraps)
    kParamHeldAhead = 119,        // Chain End: samples its track's Sync Points make up for now (their Switch Delays)
    kParamLongLatency = 120       // Chain End: hidden latency above kMaxPingUnreported the user allowed (persisted)
};

enum MasterParamIds : Steinberg::Vst::ParamID {
    kMasterParamMode = 200,          // 0 = Min Latency, 1 = Max Latency
    kMasterParamIncludeStart = 201,  // 0 = End only, 1 = Start + End
    kMasterParamBypass = 202,        // 0 = Active, 1 = Bypass
    kMasterParamShowDiff = 203,      // 0 = Collapsed (528px), 1 = Expanded (736px)
    kMasterParamShowOrig = 204,      // 0/1 spectrum trace toggle
    kMasterParamShowFixed = 205,     // 0/1 spectrum trace toggle
    kMasterParamShowDiffTrace = 206, // 0/1 spectrum trace toggle
    kMasterParamMeterMode = 207      // 0 = RMS, 1 = True Peak, 2 = LUFS
};

constexpr int kMaxChannels = 4096;  // keep constants.MAX_CHANNELS in sync
constexpr int kMaxDelaySamples = 262143;
constexpr int kMaxManualLatency = 240000;
// A ping can't tell latency from a 100%-wet delay echo or reverb pre-delay (measured in Live: a Delay return
// "measured" 11025 smp). Pings claiming more unreported latency than this are ignored (LOM is used instead).
constexpr int kMaxPingUnreported = 2048;
// ... unless the user confirms for this track that it really is latency (Long Latency; mirrors MAX_LONG_UNREPORTED in
// the Remote Script). The allowance is for the amount that was measured, give or take kLongTolerance.
constexpr int kMaxLongUnreported = 32768;
constexpr int kLongTolerance = 64;  // mirrors LONG_TOLERANCE in the Remote Script
constexpr int kMaxMatchCount = 1000;  // kParamMatchCount runs 0..this, then starts over at 1
constexpr int kMaxProbeRounds = 16;     // mirrors MAX_PROBE_ROUNDS in the Remote Script
constexpr int kMaxProbeMask = 65535;    // one bit per round
constexpr int kMaxListenerId = 65535;
constexpr uint32_t kStateMagic = 0x50444346;       // 'PDCF'
constexpr uint32_t kStateVersion = 7;              // v4: Position + Align Delay is an applied delay; v5: Listener ID + Probe Key;
                                                   // v6: legacy Phase Fix fields (ignored on load); v7: Long Latency
constexpr uint32_t kMasterStateMagic = 0x50444D53; // 'PDMS'
constexpr uint32_t kMasterStateVersion = 2;              // v2: Meter Mode (RMS / True Peak / LUFS)

} // namespace PdcFixer
