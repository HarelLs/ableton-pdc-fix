#include "pdc_controller.h"
#include "pdc_ids.h"
#include "pdc_master_controller.h"
#include "pdc_master_processor.h"
#include "pdc_processor.h"
#include "public.sdk/source/main/pluginfactory.h"

#define stringPluginName "PDCFixer"
#define stringMasterName "PDCFixer Master"

BEGIN_FACTORY_DEF("OpenSourceAudio",
                  "https://github.com/HarelLs/abelton-pdc-fix",
                  "mailto:dev@opensourceaudio.org")

    // 1. Track/Channel listener (headless so auto-inserting across tracks never opens windows)
    DEF_CLASS2(INLINE_UID_FROM_FUID(PdcFixer::kProcessorUID),
               PClassInfo::kManyInstances,
               kVstAudioEffectClass,
               stringPluginName,
               Vst::kDistributable,
               Vst::PlugType::kFxTools,
               "0.2.0",
               kVstVersionString,
               PdcFixer::PdcFixerProcessor::createInstance)

    DEF_CLASS2(INLINE_UID_FROM_FUID(PdcFixer::kControllerUID),
               PClassInfo::kManyInstances,
               kVstComponentControllerClass,
               stringPluginName "Controller",
               0,
               "",
               "0.2.0",
               kVstVersionString,
               PdcFixer::PdcFixerController::createInstance)

    // 2. M4L-agnostic Master Companion VST3 (full Obsidian/Blue UI + Table + Pro-Q Diff Spectrum)
    DEF_CLASS2(INLINE_UID_FROM_FUID(PdcFixer::kMasterProcessorUID),
               PClassInfo::kManyInstances,
               kVstAudioEffectClass,
               stringMasterName,
               Vst::kDistributable,
               Vst::PlugType::kFxTools,
               "0.2.0",
               kVstVersionString,
               PdcFixer::PdcMasterProcessor::createInstance)

    DEF_CLASS2(INLINE_UID_FROM_FUID(PdcFixer::kMasterControllerUID),
               PClassInfo::kManyInstances,
               kVstComponentControllerClass,
               stringMasterName "Controller",
               0,
               "",
               "0.2.0",
               kVstVersionString,
               PdcFixer::PdcMasterController::createInstance)

END_FACTORY
