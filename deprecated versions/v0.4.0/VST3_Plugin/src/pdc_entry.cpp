#include "listener/pdc_controller.h"
#include "core/pdc_ids.h"
#include "master/pdc_master_controller.h"
#include "master/pdc_master_processor.h"
#include "listener/pdc_processor.h"
#include "core/pdc_version.h"
#include "public.sdk/source/main/pluginfactory.h"

#define stringPluginName "PDCFixer Listener"
#define stringMasterName "PDCFixer Control"

BEGIN_FACTORY_DEF("HL-Plugins",
                  "https://github.com/HarelLs/ableton-pdc-fix",
                  "")

    // 1. Track/Channel listener (headless so auto-inserting across tracks never opens windows)
    DEF_CLASS2(INLINE_UID_FROM_FUID(PdcFixer::kProcessorUID),
               PClassInfo::kManyInstances,
               kVstAudioEffectClass,
               stringPluginName,
               Vst::kDistributable,
               Vst::PlugType::kFxTools,
               PDCFIXER_VERSION_STR,
               kVstVersionString,
               PdcFixer::PdcFixerProcessor::createInstance)

    DEF_CLASS2(INLINE_UID_FROM_FUID(PdcFixer::kControllerUID),
               PClassInfo::kManyInstances,
               kVstComponentControllerClass,
               stringPluginName "Controller",
               0,
               "",
               PDCFIXER_VERSION_STR,
               kVstVersionString,
               PdcFixer::PdcFixerController::createInstance)

    // 2. M4L-agnostic Master Companion VST3 (full Obsidian/Blue UI + Table + Diff Spectrum)
    DEF_CLASS2(INLINE_UID_FROM_FUID(PdcFixer::kMasterProcessorUID),
               PClassInfo::kManyInstances,
               kVstAudioEffectClass,
               stringMasterName,
               Vst::kDistributable,
               Vst::PlugType::kFxTools,
               PDCFIXER_VERSION_STR,
               kVstVersionString,
               PdcFixer::PdcMasterProcessor::createInstance)

    DEF_CLASS2(INLINE_UID_FROM_FUID(PdcFixer::kMasterControllerUID),
               PClassInfo::kManyInstances,
               kVstComponentControllerClass,
               stringMasterName "Controller",
               0,
               "",
               PDCFIXER_VERSION_STR,
               kVstVersionString,
               PdcFixer::PdcMasterController::createInstance)

END_FACTORY
