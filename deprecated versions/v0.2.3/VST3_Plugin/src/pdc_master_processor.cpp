#include "pdc_master_processor.h"

#include "base/source/fstreamer.h"
#include "pluginterfaces/vst/ivstparameterchanges.h"
#include "pluginterfaces/vst/ivstprocesscontext.h"

#include <cstring>

namespace PdcFixer {

PdcMasterProcessor::PdcMasterProcessor() {
    setControllerClass(kMasterControllerUID);
}

Steinberg::tresult PLUGIN_API PdcMasterProcessor::initialize(Steinberg::FUnknown* context) {
    auto res = AudioEffect::initialize(context);
    if (res != Steinberg::kResultOk) return res;

    addAudioInput(STR16("Stereo In"), Steinberg::Vst::SpeakerArr::kStereo);
    addAudioOutput(STR16("Stereo Out"), Steinberg::Vst::SpeakerArr::kStereo);
    ring_ = MasterSpectrumRegistry::instance().getOrCreate(0);
    return Steinberg::kResultOk;
}

Steinberg::tresult PLUGIN_API PdcMasterProcessor::setupProcessing(Steinberg::Vst::ProcessSetup& newSetup) {
    if (newSetup.sampleRate > 8000.0) sampleRate_ = newSetup.sampleRate;
    if (ring_) ring_->reset();
    return AudioEffect::setupProcessing(newSetup);
}

Steinberg::tresult PLUGIN_API PdcMasterProcessor::process(Steinberg::Vst::ProcessData& data) {
    if (data.inputParameterChanges) {
        const int32_t count = data.inputParameterChanges->getParameterCount();
        for (int32_t i = 0; i < count; ++i) {
            auto* q = data.inputParameterChanges->getParameterData(i);
            if (!q || q->getPointCount() == 0) continue;
            Steinberg::Vst::ParamValue val = 0.0;
            Steinberg::int32 offset = 0;
            if (q->getPoint(q->getPointCount() - 1, offset, val) != Steinberg::kResultOk) continue;
            const int flag = (val >= 0.5) ? 1 : 0;
            switch (q->getParameterId()) {
                case kMasterParamMode: mode_.store(flag, std::memory_order_relaxed); break;
                case kMasterParamIncludeStart: includeStart_.store(flag, std::memory_order_relaxed); break;
                case kMasterParamBypass: bypass_.store(flag, std::memory_order_relaxed); break;
                case kMasterParamShowDiff: showDiff_.store(flag, std::memory_order_relaxed); break;
                case kMasterParamShowOrig: showOrig_.store(flag, std::memory_order_relaxed); break;
                case kMasterParamShowFixed: showFixed_.store(flag, std::memory_order_relaxed); break;
                case kMasterParamShowDiffTrace: showDiffTrace_.store(flag, std::memory_order_relaxed); break;
                default: break;
            }
        }
    }

    if (data.numInputs == 0 || data.numOutputs == 0 || data.numSamples <= 0) {
        return Steinberg::kResultOk;
    }

    const int n = data.numSamples;
    const float* inL = data.inputs[0].channelBuffers32[0];
    const float* inR = (data.inputs[0].numChannels > 1) ? data.inputs[0].channelBuffers32[1] : inL;
    float* outL = data.outputs[0].channelBuffers32[0];
    float* outR = (data.outputs[0].numChannels > 1) ? data.outputs[0].channelBuffers32[1] : outL;

    double sr = sampleRate_;
    if (data.processContext && data.processContext->sampleRate > 8000.0) {
        sr = data.processContext->sampleRate;
    }
    if (ring_) {
        ring_->pushStereoBlock(inL, inR, n, sr);
    }

    // Strict bit-exact 0-latency Master passthrough (never alters audio)
    if (outL != inL) std::memcpy(outL, inL, static_cast<size_t>(n) * sizeof(float));
    if (outR != inR) std::memcpy(outR, inR, static_cast<size_t>(n) * sizeof(float));
    return Steinberg::kResultOk;
}

Steinberg::tresult PLUGIN_API PdcMasterProcessor::getState(Steinberg::IBStream* state) {
    Steinberg::IBStreamer s(state, kLittleEndian);
    s.writeInt32u(kMasterStateMagic);
    s.writeInt32u(kMasterStateVersion);
    s.writeInt32(mode_.load(std::memory_order_relaxed));
    s.writeInt32(includeStart_.load(std::memory_order_relaxed));
    s.writeInt32(bypass_.load(std::memory_order_relaxed));
    s.writeInt32(showDiff_.load(std::memory_order_relaxed));
    s.writeInt32(showOrig_.load(std::memory_order_relaxed));
    s.writeInt32(showFixed_.load(std::memory_order_relaxed));
    s.writeInt32(showDiffTrace_.load(std::memory_order_relaxed));
    return Steinberg::kResultOk;
}

Steinberg::tresult PLUGIN_API PdcMasterProcessor::setState(Steinberg::IBStream* state) {
    if (!state) return Steinberg::kResultFalse;
    Steinberg::IBStreamer s(state, kLittleEndian);
    Steinberg::uint32 magic = 0, ver = 0;
    if (!s.readInt32u(magic) || magic != kMasterStateMagic) return Steinberg::kResultFalse;
    if (!s.readInt32u(ver) || ver < 1 || ver > kMasterStateVersion) return Steinberg::kResultFalse;

    Steinberg::int32 v = 0;
    if (s.readInt32(v)) mode_.store(v ? 1 : 0, std::memory_order_relaxed);
    if (s.readInt32(v)) includeStart_.store(v ? 1 : 0, std::memory_order_relaxed);
    if (s.readInt32(v)) bypass_.store(v ? 1 : 0, std::memory_order_relaxed);
    if (s.readInt32(v)) showDiff_.store(v ? 1 : 0, std::memory_order_relaxed);
    if (s.readInt32(v)) showOrig_.store(v ? 1 : 0, std::memory_order_relaxed);
    if (s.readInt32(v)) showFixed_.store(v ? 1 : 0, std::memory_order_relaxed);
    if (s.readInt32(v)) showDiffTrace_.store(v ? 1 : 0, std::memory_order_relaxed);
    return Steinberg::kResultOk;
}

} // namespace PdcFixer
