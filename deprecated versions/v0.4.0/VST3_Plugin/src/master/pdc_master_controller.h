#pragma once

#include "core/pdc_ids.h"
#include "master/pdc_master_ui.h"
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

private:
    void syncUiFromModel();
    void applyToModel(Steinberg::Vst::ParamID tag, Steinberg::Vst::ParamValue value);

    std::shared_ptr<MasterUiController> ui_;
    MasterUiModel model_{};
};

} // namespace PdcFixer
