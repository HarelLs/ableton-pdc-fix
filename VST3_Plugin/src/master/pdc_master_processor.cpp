#include "master/pdc_master_processor.h"
#include "core/pdc_hub.h"

#include "base/source/fstreamer.h"
#include "pluginterfaces/vst/ivstparameterchanges.h"
#include "pluginterfaces/vst/ivstprocesscontext.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace PdcFixer {

static std::atomic<uint32_t> gMasterSerial{0};

PdcMasterProcessor::PdcMasterProcessor() : serial_(++gMasterSerial) {
    setControllerClass(kMasterControllerUID);
}

PdcMasterProcessor::~PdcMasterProcessor() {
    PdcHub::instance().releaseMaster(serial_);
}

Steinberg::tresult PLUGIN_API PdcMasterProcessor::setActive(Steinberg::TBool state) {
    if (!state) PdcHub::instance().releaseMaster(serial_);
    return AudioEffect::setActive(state);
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
    recentBlocks_.fill(0);
    recentBlockPos_ = 0;
    recentBlockCount_ = 0;
    nullFade_ = 0.0f;
    lastNullL_ = lastNullR_ = 0.0f;
    const uint32_t owner = PdcHub::instance().masterOwner();
    if (ring_ && (owner == 0 || owner == serial_)) ring_->reset();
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
                case kMasterParamMeterMode: {
                    const int mm = std::clamp(static_cast<int>(std::llround(val * 2.0)), 0, 2);
                    meterMode_.store(mm, std::memory_order_relaxed);
                    break;
                }
                default: break;
            }
        }
    }

    if (data.numInputs == 0 || data.numOutputs == 0 || data.numSamples <= 0 ||
        data.inputs[0].numChannels <= 0 || data.outputs[0].numChannels <= 0 ||
        !data.inputs[0].channelBuffers32 || !data.outputs[0].channelBuffers32 ||
        !data.inputs[0].channelBuffers32[0] || !data.outputs[0].channelBuffers32[0]) {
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
    auto& hub = PdcHub::instance();
    if (!hub.ownsMaster(serial_, n, static_cast<int64_t>(sr * 0.5), seenMasterPos_, masterIdle_)) {
        // A second PDCFixer Control: a plain wire. Two of them would each eat half of the null timeline.
        nullFade_ = 0.0f;
        if (outL != inL) std::memcpy(outL, inL, static_cast<size_t>(n) * sizeof(float));
        if (outR != inR && outR != outL) std::memcpy(outR, inR, static_cast<size_t>(n) * sizeof(float));
        return Steinberg::kResultOk;
    }
    hub.clearNullIfStale();
    const uint64_t nullPos = hub.masterFreePos();  // this block's start on the null timeline
    const bool nullOn = hub.liveNullEnabled();
    const uint64_t ringPos = ring_ ? ring_->beginBlock() : 0;

    // One pass over the block: drain this block's residual from the null timeline (always, so residuals from
    // before NULL / DIFF was switched off never reach a later session), feed the analyzer ring with the live
    // mix and that residual, and (NULL on) replace the output with the residual.
    constexpr float kFadeStep = 1.0f / 64.0f;
    double sumSq = 0.0;
    for (int i = 0; i < n; ++i) {
        float dL = 0.0f, dR = 0.0f;
        if (i < PdcHub::kMaxNullBlock) {
            hub.consumeLiveNullSample(nullPos + static_cast<uint64_t>(i), dL, dR);
        }
        const float mL = inL[i];
        const float mR = inR[i];
        if (ring_) ring_->writeFrame(ringPos + static_cast<uint64_t>(i), mL, mR, dL, dR);
        if (nullOn) {
            if (nullFade_ < 1.0f) nullFade_ = std::min(1.0f, nullFade_ + kFadeStep);
            sumSq += 0.5 * (static_cast<double>(dL) * dL + static_cast<double>(dR) * dR);
            outL[i] = mL + nullFade_ * (dL - mL);
            if (outR != outL) outR[i] = mR + nullFade_ * (dR - mR);
            lastNullL_ = dL;
            lastNullR_ = dR;
        }
    }
    if (ring_) {
        ring_->endBlock(ringPos + static_cast<uint64_t>(n), sr);
        recentBlocks_[static_cast<size_t>(recentBlockPos_)] = n;
        recentBlockPos_ = (recentBlockPos_ + 1) % kBlockHistLen;
        if (recentBlockCount_ < kBlockHistLen) ++recentBlockCount_;
        int maxRecent = 0;
        for (int b = 0; b < recentBlockCount_; ++b) {
            if (recentBlocks_[static_cast<size_t>(b)] > maxRecent) maxRecent = recentBlocks_[static_cast<size_t>(b)];
        }
        ring_->setBufferSize(maxRecent);
    }
    hub.advanceMasterFreePos(n);  // tracks write only while Master keeps consuming
    if (n > PdcHub::kMaxNullBlock) hub.markNullStale();  // frames past kMaxNullBlock were not drained

    if (nullOn) {
        const float blockDb = (sumSq > 1e-18)
                                  ? static_cast<float>(10.0 * std::log10(sumSq / static_cast<double>(n)))
                                  : -120.0f;
        const float prevDb = hub.liveNullRmsDb();
        float smoothDb = blockDb;
        if (prevDb > -115.0f && blockDb > -115.0f) {
            smoothDb = (blockDb > prevDb) ? (0.45f * blockDb + 0.55f * prevDb)
                                          : (0.15f * blockDb + 0.85f * prevDb);
        } else if (blockDb <= -115.0f && prevDb > -115.0f) {
            smoothDb = 0.15f * blockDb + 0.85f * prevDb;
        }
        hub.setLiveNullRmsDb(std::clamp(smoothDb, -120.0f, 24.0f));
        return Steinberg::kResultOk;
    }

    // NULL off: strict bit-exact 0-latency Master passthrough (with a smooth fade-out when leaving the NULL
    // monitor: the last null sample ramps down while the mix ramps up, so there is no step)
    if (nullFade_ > 0.0f) {
        for (int i = 0; i < n; ++i) {
            nullFade_ = std::max(0.0f, nullFade_ - kFadeStep);
            const float g = 1.0f - nullFade_;
            const float xL = inL[i], xR = inR[i];  // mono in, stereo out: inR may be the buffer outL writes
            outL[i] = xL * g + lastNullL_ * nullFade_;
            if (outR != outL) outR[i] = xR * g + lastNullR_ * nullFade_;
        }
        return Steinberg::kResultOk;
    }
    if (outL != inL) std::memcpy(outL, inL, static_cast<size_t>(n) * sizeof(float));
    if (outR != inR && outR != outL) std::memcpy(outR, inR, static_cast<size_t>(n) * sizeof(float));
    return Steinberg::kResultOk;
}

Steinberg::tresult PLUGIN_API PdcMasterProcessor::getState(Steinberg::IBStream* state) {
    if (!state) return Steinberg::kResultFalse;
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
    s.writeInt32(meterMode_.load(std::memory_order_relaxed));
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
    if (ver < 2) meterMode_.store(0, std::memory_order_relaxed);
    if (ver >= 2 && s.readInt32(v)) meterMode_.store(std::clamp<int>(v, 0, 2), std::memory_order_relaxed);
    return Steinberg::kResultOk;
}

} // namespace PdcFixer
