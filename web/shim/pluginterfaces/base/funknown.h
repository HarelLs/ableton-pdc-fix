// Web preview only: the few VST3 SDK names that core/pdc_ids.h needs.
#pragma once
#include <cstdint>

namespace Steinberg {
struct FUID {
    FUID(uint32_t, uint32_t, uint32_t, uint32_t) {}
};
} // namespace Steinberg
