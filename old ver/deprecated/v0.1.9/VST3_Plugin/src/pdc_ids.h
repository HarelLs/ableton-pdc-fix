#pragma once

#include "pluginterfaces/base/funknown.h"
#include "pluginterfaces/vst/vsttypes.h"
#include <cstdint>

namespace PdcFixer {

static const Steinberg::FUID kProcessorUID(0x5B8F32C0, 0x1A2B4C3D, 0x9E8D7C6B, 0x20394857);
static const Steinberg::FUID kControllerUID(0x5B8F32C1, 0x1A2B4C3D, 0x9E8D7C6B, 0x20394858);

enum ParamIds : Steinberg::Vst::ParamID {
    kParamRole = 100,             // 0 = End, 1 = Start, 2 = Master
    kParamChannel = 101,          // 1..64
    kParamMode = 102,             // 0 = Grid Sync, 1 = Align Tracks
    kParamGrid = 103,             // 0 = 1/4, 1 = 1/2, 2 = 1 Bar, 3 = 2 Bars, 4 = 4 Bars
    kParamManualLatency = 104,    // 0..240000 samples (auto-filled by M4L LOM or manual)
    kParamPing = 105,             // Momentary trigger (Ping this channel, or Ping All on Master)
    kParamMeasuredLatency = 106,  // Read-only output (0..240000 samples) for M4L LOM readback
    kParamPreLatency = 107,       // 0..240000 samples (Instrument / pre-Start LOM latency offset)
    kParamDirectDelay = 108       // 0..262143 samples (Exact Align Tracks delay pushed by M4L Master)
};

constexpr int kMaxChannels = 128;
constexpr int kMaxDelaySamples = 262143;
constexpr int kMaxManualLatency = 240000;
constexpr uint32_t kStateMagic = 0x50444346; // 'PDCF'
constexpr uint32_t kStateVersion = 3;

} // namespace PdcFixer
