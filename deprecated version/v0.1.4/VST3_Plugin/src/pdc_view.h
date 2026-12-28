#pragma once

#include "pluginterfaces/gui/iplugview.h"
#include <atomic>
#include <memory>

namespace PdcFixer {

// Creates a compact, read-only native badge UI ("Start of the chain" / "End of the chain")
// so users never have to touch per-track VST3 controls (everything is controlled from Master).
Steinberg::IPlugView* createBadgeView(std::shared_ptr<std::atomic<int>> roleState);

} // namespace PdcFixer
