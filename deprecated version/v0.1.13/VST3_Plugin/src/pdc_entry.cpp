#include "pdc_controller.h"
#include "pdc_ids.h"
#include "pdc_processor.h"
#include "public.sdk/source/main/pluginfactory.h"

#define stringPluginName "PDCFixer"

BEGIN_FACTORY_DEF("OpenSourceAudio",
                  "https://github.com/opensourceaudio/pdcfixer-vst3",
                  "mailto:dev@opensourceaudio.org")

    DEF_CLASS2(INLINE_UID_FROM_FUID(PdcFixer::kProcessorUID),
               PClassInfo::kManyInstances,
               kVstAudioEffectClass,
               stringPluginName,
               Vst::kDistributable,
               Vst::PlugType::kFxTools,
               "1.0.0",
               kVstVersionString,
               PdcFixer::PdcFixerProcessor::createInstance)

    DEF_CLASS2(INLINE_UID_FROM_FUID(PdcFixer::kControllerUID),
               PClassInfo::kManyInstances,
               kVstComponentControllerClass,
               stringPluginName "Controller",
               0,
               "",
               "1.0.0",
               kVstVersionString,
               PdcFixer::PdcFixerController::createInstance)

END_FACTORY
