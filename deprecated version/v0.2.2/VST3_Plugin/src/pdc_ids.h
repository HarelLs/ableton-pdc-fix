#pragma once

#include "pluginterfaces/base/funknown.h"
#include "pluginterfaces/vst/vsttypes.h"
#include <cstdint>

namespace PdcFixer {

static const Steinberg::FUID kProcessorUID(0x5B8F32C0, 0x1A2B4C3D, 0x9E8D7C6B, 0x20394857);
static const Steinberg::FUID kControllerUID(0x5B8F32C1, 0x1A2B4C3D, 0x9E8D7C6B, 0x20394858);

static const Steinberg::FUID kMasterProcessorUID(0x5B8F32C2, 0x1A2B4C3D, 0x9E8D7C6B, 0x20394859);
static const Steinberg::FUID kMasterControllerUID(0x5B8F32C3, 0x1A2B4C3D, 0x9E8D7C6B, 0x2039485A);

enum ParamIds : Steinberg::Vst::ParamID {
    kParamRole = 100,             // 0 = End, 1 = Start, 2 = Master
    kParamChannel = 101,          // 1..128
    kParamMode = 102,             // 0 = Playhead Sync, 1 = Snap to Bar
    kParamGrid = 103,             // Legacy grid param
    kParamManualLatency = 104,    // 0..240000 samples (auto-filled by LOM or manual)
    kParamPing = 105,             // Momentary trigger (Ping this channel, or Ping All on Master)
    kParamMeasuredLatency = 106,  // Read-only output (0..240000 samples)
    kParamPreLatency = 107,       // 0..240000 samples (Instrument / pre-Start LOM latency offset)
    kParamDirectDelay = 108       // 0..262143 samples
};

enum MasterParamIds : Steinberg::Vst::ParamID {
    kMasterParamMode = 200,          // 0 = Lock to Playhead, 1 = Snap to Bar
    kMasterParamIncludeStart = 201,  // 0 = End only, 1 = Start + End
    kMasterParamBypass = 202,        // 0 = Active, 1 = Bypass
    kMasterParamShowDiff = 203,      // 0 = Collapsed (528px), 1 = Expanded (736px)
    kMasterParamShowOrig = 204,      // 0/1 spectrum trace toggle
    kMasterParamShowFixed = 205,     // 0/1 spectrum trace toggle
    kMasterParamShowDiffTrace = 206  // 0/1 spectrum trace toggle
};

constexpr int kMaxChannels = 128;
constexpr int kMaxDelaySamples = 262143;
constexpr int kMaxManualLatency = 240000;
constexpr uint32_t kStateMagic = 0x50444346;       // 'PDCF'
constexpr uint32_t kStateVersion = 3;
constexpr uint32_t kMasterStateMagic = 0x50444D53; // 'PDMS'
constexpr uint32_t kMasterStateVersion = 1;

} // namespace PdcFixer
