#pragma once

#include "pdc_ids.h"
#include "public.sdk/source/vst/vsteditcontroller.h"

#include <atomic>
#include <memory>

namespace PdcFixer {

class PdcFixerController : public Steinberg::Vst::EditControllerEx1 {
public:
    static Steinberg::FUnknown* createInstance(void*) {
        return static_cast<Steinberg::Vst::IEditController*>(new PdcFixerController());
    }

    Steinberg::tresult PLUGIN_API initialize(Steinberg::FUnknown* context) override;
    Steinberg::tresult PLUGIN_API setComponentState(Steinberg::IBStream* state) override;
    Steinberg::tresult PLUGIN_API setParamNormalized(Steinberg::Vst::ParamID tag,
                                                     Steinberg::Vst::ParamValue value) override;
    Steinberg::IPlugView* PLUGIN_API createView(Steinberg::FIDString name) override;
    Steinberg::tresult PLUGIN_API notify(Steinberg::Vst::IMessage* message) override;

private:
    std::shared_ptr<std::atomic<int>> roleDisplay_ = std::make_shared<std::atomic<int>>(0);
};

} // namespace PdcFixer
