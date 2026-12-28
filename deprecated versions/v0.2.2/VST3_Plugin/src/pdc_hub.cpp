#include "pdc_hub.h"
#include <algorithm>

namespace PdcFixer {

PdcHub& PdcHub::instance() {
    static PdcHub hub;
    return hub;
}

ChannelSlot& PdcHub::channel(int ch1Based) {
    const int idx = std::clamp(ch1Based - 1, 0, kNumChannels - 1);
    return channels_[static_cast<size_t>(idx)];
}

void PdcHub::requestPing(int ch1Based) {
    auto& slot = channel(ch1Based);
    if (slot.hasStart()) {
        slot.pingInFlight.store(false, std::memory_order_relaxed);
        slot.pingElapsed.store(0, std::memory_order_relaxed);
        slot.pingRequested.store(true, std::memory_order_release);
    }
}

void PdcHub::requestPingAll() {
    for (int ch = 1; ch <= kNumChannels; ++ch) {
        requestPing(ch);
    }
}

bool PdcHub::isAnyPingInFlight() const {
    for (const auto& ch : channels_) {
        if (ch.pingRequested.load(std::memory_order_relaxed) ||
            ch.pingInFlight.load(std::memory_order_relaxed)) {
            return true;
        }
    }
    return false;
}

int PdcHub::computeGlobalMaxLatency() const {
    int maxLat = 0;
    for (const auto& ch : channels_) {
        if (ch.hasEnd()) {
            const int lat = ch.activeLatency.load(std::memory_order_relaxed);
            if (lat > maxLat) maxLat = lat;
        }
    }
    return maxLat;
}

void PdcHub::resetAll() {
    globalMode.store(0, std::memory_order_relaxed);
    globalGrid.store(2, std::memory_order_relaxed);
    masterCount.store(0, std::memory_order_relaxed);
    for (auto& ch : channels_) {
        ch.endCount.store(0, std::memory_order_relaxed);
        ch.startCount.store(0, std::memory_order_relaxed);
        ch.pingRequested.store(false, std::memory_order_relaxed);
        ch.pingInFlight.store(false, std::memory_order_relaxed);
        ch.pingElapsed.store(0, std::memory_order_relaxed);
        ch.measuredLatency.store(-1, std::memory_order_relaxed);
        ch.activeLatency.store(0, std::memory_order_relaxed);
    }
}

} // namespace PdcFixer
