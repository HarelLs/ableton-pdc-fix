#pragma once

#include "master/pdc_master_ui.h"
#include "pluginterfaces/gui/iplugview.h"

#include <memory>

namespace PdcFixer {

// Creates the native, zero-JUCE C++ VST3 editor view for PDCFixer Control
// (CoreGraphics/Cocoa on macOS, double-buffered GDI+ + IPlugViewContentScaleSupport on Windows).
Steinberg::IPlugView* createMasterView(std::shared_ptr<MasterUiController> uiController);

} // namespace PdcFixer
