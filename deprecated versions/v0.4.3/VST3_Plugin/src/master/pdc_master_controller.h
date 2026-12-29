#pragma once

#include "core/pdc_ids.h"
#include "master/pdc_master_ui.h"
#include "base/source/timer.h"
#include "public.sdk/source/vst/vsteditcontroller.h"

#include <memory>

namespace PdcFixer {

class PdcMasterController : public Steinberg::Vst::EditControllerEx1 {
public:
    static Steinberg::FUnknown* createInstance(void*) {
        return static_cast<Steinberg::Vst::IEditController*>(new PdcMasterController());
    }

    Steinberg::tresult PLUGIN_API initialize(Steinberg::FUnknown* context) override;
    Steinberg::tresult PLUGIN_API terminate() override;
    Steinberg::tresult PLUGIN_API setComponentState(Steinberg::IBStream* state) override;
    Steinberg::tresult PLUGIN_API setParamNormalized(Steinberg::Vst::ParamID tag,
                                                     Steinberg::Vst::ParamValue value) override;
    Steinberg::IPlugView* PLUGIN_API createView(Steinberg::FIDString name) override;
    ~PdcMasterController() override;

    // UI thread (timer): hands Bypass / Delay Mode to the Remote Script when they change, or a set is opened, with no
    // window open. Waits until the host really processes audio: by then the set is loaded and the Remote Script is
    // up, and a plug-in scanner or validator never gets here. Returns true once nothing is pending.
    static constexpr uint64_t kPostSettleMs = 1000;
    bool pollPendingState(uint64_t nowMs);
    bool statePending() const { return postPending_; }

private:
    struct PostTimerTarget final : Steinberg::ITimerCallback {
        PdcMasterController* owner = nullptr;
        void onTimer(Steinberg::Timer*) override;
    };
    static uint64_t steadyNowMs();
    void armStatePost();
    void stopPostTimer();
    Steinberg::Timer* postTimer_ = nullptr;
    PostTimerTarget postTarget_;
    bool postPending_ = false;
    uint64_t postSinceMs_ = 0;
    uint64_t postMasterPos_ = 0;

    void syncUiFromModel();
    void applyToModel(Steinberg::Vst::ParamID tag, Steinberg::Vst::ParamValue value);

    std::shared_ptr<MasterUiController> ui_;
    MasterUiModel model_{};
};

} // namespace PdcFixer
