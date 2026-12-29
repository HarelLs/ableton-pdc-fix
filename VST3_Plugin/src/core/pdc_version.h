#pragma once

// The one place the plug-in version lives: the VST3 factory class info (pdc_entry.cpp), the Master UI footer,
// every listener's "Listener Version" parameter and, via CMakeLists.txt (which reads this line), the macOS
// bundle Info.plist. Bump it together with the Remote Script's VERSION (Remote_Script/PDCFixer/constants.py)
// and CHANGELOG.md.
#define PDCFIXER_VERSION_STR "0.4.3"

namespace PdcFixer {

// "1.2.3" -> 10203 (what listeners publish and the Remote Script reports per track).
constexpr int versionCodeFrom(const char* s) {
    int parts[3] = {0, 0, 0};
    int k = 0;
    for (; *s != '\0' && k < 3; ++s) {
        if (*s == '.') {
            ++k;
        } else if (*s >= '0' && *s <= '9') {
            parts[k] = parts[k] * 10 + (*s - '0');
        }
    }
    return parts[0] * 10000 + parts[1] * 100 + parts[2];
}

constexpr int kVersionCode = versionCodeFrom(PDCFIXER_VERSION_STR);
constexpr int kMaxVersionCode = 999999;
static_assert(kVersionCode > 0 && kVersionCode <= kMaxVersionCode, "PDCFIXER_VERSION_STR must look like 1.2.3");

} // namespace PdcFixer
