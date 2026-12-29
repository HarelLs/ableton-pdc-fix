#include "master/pdc_master_controller.h"
#include "core/pdc_hub.h"
#include "platform/pdc_view.h"

#include "base/source/fstreamer.h"
#include "pluginterfaces/base/fstrdefs.h"
#include "public.sdk/source/vst/vstparameters.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

namespace PdcFixer {

Steinberg::tresult PLUGIN_API PdcMasterController::initialize(Steinberg::FUnknown* context) {
    auto res = EditControllerEx1::initialize(context);
    if (res != Steinberg::kResultOk) return res;

    auto* modeParam = new Steinberg::Vst::StringListParameter(STR16("Delay Mode"), kMasterParamMode);
    modeParam->appendString(STR16("Min Latency"));
    modeParam->appendString(STR16("Max Latency"));
    parameters.addParameter(modeParam);

    parameters.addParameter(STR16("Add Pre-FX Listeners"), STR16(""), 1, 1.0,
                            Steinberg::Vst::ParameterInfo::kCanAutomate, kMasterParamIncludeStart);
    parameters.addParameter(STR16("Bypass"), STR16(""), 1, 0.0,
                            Steinberg::Vst::ParameterInfo::kCanAutomate, kMasterParamBypass);
    parameters.addParameter(STR16("Show Diff"), STR16(""), 1, 0.0,
                            Steinberg::Vst::ParameterInfo::kCanAutomate, kMasterParamShowDiff);
    parameters.addParameter(STR16("Show Orig"), STR16(""), 1, 1.0,
                            Steinberg::Vst::ParameterInfo::kCanAutomate, kMasterParamShowOrig);
    parameters.addParameter(STR16("Show Fixed"), STR16(""), 1, 1.0,
                            Steinberg::Vst::ParameterInfo::kCanAutomate, kMasterParamShowFixed);
    parameters.addParameter(STR16("Show Diff Trace"), STR16(""), 1, 1.0,
                            Steinberg::Vst::ParameterInfo::kCanAutomate, kMasterParamShowDiffTrace);

    auto* meterParam = new Steinberg::Vst::StringListParameter(STR16("Meter Mode"), kMasterParamMeterMode);
    meterParam->appendString(STR16("RMS"));
    meterParam->appendString(STR16("True Peak"));
    meterParam->appendString(STR16("LUFS"));
    parameters.addParameter(meterParam);

    auto ring = MasterSpectrumRegistry::instance().getOrCreate(0);
    ui_ = std::make_shared<MasterUiController>(ring);
    ui_->setParamCallback([this](Steinberg::Vst::ParamID id, double normValue) {
        beginEdit(id);
        performEdit(id, normValue);
        endEdit(id);
        // Keep model_ in step with UI edits, otherwise the next host-driven sync reverts them.
        applyToModel(id, normValue);
        EditControllerEx1::setParamNormalized(id, normValue);
    });
    syncUiFromModel();
    return Steinberg::kResultOk;
}

uint64_t PdcMasterController::steadyNowMs() {
    using namespace std::chrono;
    return static_cast<uint64_t>(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

void PdcMasterController::PostTimerTarget::onTimer(Steinberg::Timer*) {
    if (owner && owner->pollPendingState(steadyNowMs())) owner->stopPostTimer();
}

void PdcMasterController::armStatePost() {
    postPending_ = true;
    postSinceMs_ = steadyNowMs();  // restarts on every change, so automation sends only where it ends up
    postMasterPos_ = PdcHub::instance().masterFreePos();
    if (!postTimer_) {
        postTarget_.owner = this;
        postTimer_ = Steinberg::Timer::create(&postTarget_, 100);
    }
}

bool PdcMasterController::pollPendingState(uint64_t nowMs) {
    if (!postPending_) return true;
    if (!ui_ || nowMs < postSinceMs_ + kPostSettleMs || PdcHub::instance().masterFreePos() == postMasterPos_) return false;
    postPending_ = false;
    ui_->postStateWithoutView();
    return true;
}

void PdcMasterController::stopPostTimer() {
    if (postTimer_) {
        postTimer_->stop();
        postTimer_->release();
        postTimer_ = nullptr;
    }
}

PdcMasterController::~PdcMasterController() {
    stopPostTimer();
}

Steinberg::tresult PLUGIN_API PdcMasterController::terminate() {
    stopPostTimer();
    postPending_ = false;
    if (ui_) {
        // Open views may still hold ui_: drop the callback that captures `this` before we go away.
        ui_->setParamCallback(nullptr);
        ui_->shutdown();
        ui_.reset();
    }
    return EditControllerEx1::terminate();
}

void PdcMasterController::applyToModel(Steinberg::Vst::ParamID tag, Steinberg::Vst::ParamValue value) {
    const int flag = (value >= 0.5) ? 1 : 0;
    switch (tag) {
        case kMasterParamMode: model_.mode = flag; break;
        case kMasterParamIncludeStart: model_.includeStart = flag; break;
        case kMasterParamBypass: model_.bypass = flag; break;
        case kMasterParamShowDiff: model_.showDiff = flag; break;
        case kMasterParamShowOrig: model_.showOrig = flag; break;
        case kMasterParamShowFixed: model_.showFixed = flag; break;
        case kMasterParamShowDiffTrace: model_.showDiffTrace = flag; break;
        case kMasterParamMeterMode: model_.meterMode = std::clamp(static_cast<int>(std::llround(value * 2.0)), 0, 2); break;
        default: break;
    }
}

void PdcMasterController::syncUiFromModel() {
    if (!ui_) return;
    const auto cur = ui_->model();
    model_.unitMs = cur.unitMs;         // UI-only toggles, not host parameters
    model_.showTracks = cur.showTracks;
    model_.showLog = cur.showLog;
    ui_->setModel(model_);
}

Steinberg::tresult PLUGIN_API PdcMasterController::setParamNormalized(
    Steinberg::Vst::ParamID tag, Steinberg::Vst::ParamValue value) {
    const int mode = model_.mode, bypass = model_.bypass;
    applyToModel(tag, value);
    syncUiFromModel();
    if (model_.mode != mode || model_.bypass != bypass) armStatePost();
    return EditControllerEx1::setParamNormalized(tag, value);
}

Steinberg::tresult PLUGIN_API PdcMasterController::setComponentState(Steinberg::IBStream* state) {
    if (!state) return Steinberg::kResultFalse;
    Steinberg::IBStreamer s(state, kLittleEndian);
    Steinberg::uint32 magic = 0, ver = 0;
    if (!s.readInt32u(magic) || magic != kMasterStateMagic) return Steinberg::kResultFalse;
    if (!s.readInt32u(ver) || ver < 1 || ver > kMasterStateVersion) return Steinberg::kResultFalse;

    Steinberg::int32 v = 0;
    auto readBool = [&](Steinberg::Vst::ParamID pid, int& dst) {
        if (s.readInt32(v)) {
            dst = v ? 1 : 0;
            EditControllerEx1::setParamNormalized(pid, dst ? 1.0 : 0.0);
        }
    };
    readBool(kMasterParamMode, model_.mode);
    readBool(kMasterParamIncludeStart, model_.includeStart);
    readBool(kMasterParamBypass, model_.bypass);
    readBool(kMasterParamShowDiff, model_.showDiff);
    readBool(kMasterParamShowOrig, model_.showOrig);
    readBool(kMasterParamShowFixed, model_.showFixed);
    readBool(kMasterParamShowDiffTrace, model_.showDiffTrace);
    if (ver < 2) {
        model_.meterMode = 0;
        EditControllerEx1::setParamNormalized(kMasterParamMeterMode, 0.0);
    }
    if (ver >= 2 && s.readInt32(v)) {
        model_.meterMode = std::clamp<int>(v, 0, 2);
        EditControllerEx1::setParamNormalized(kMasterParamMeterMode, static_cast<double>(model_.meterMode) / 2.0);
    }
    syncUiFromModel();
    armStatePost();
    return Steinberg::kResultOk;
}

Steinberg::IPlugView* PLUGIN_API PdcMasterController::createView(Steinberg::FIDString name) {
    if (name && std::strcmp(name, Steinberg::Vst::ViewType::kEditor) == 0 && ui_) {
        syncUiFromModel();
        return createMasterView(ui_);
    }
    return nullptr;
}

} // namespace PdcFixer
