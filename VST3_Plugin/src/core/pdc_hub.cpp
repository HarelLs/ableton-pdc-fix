#include "core/pdc_hub.h"
#include "core/delay_line.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <vector>

namespace PdcFixer {

PdcHub::PdcHub() {
    for (auto& v : nullAccL_) v.store(0, std::memory_order_relaxed);
    for (auto& v : nullAccR_) v.store(0, std::memory_order_relaxed);
}

PdcHub& PdcHub::instance() {
    static PdcHub hub;
    return hub;
}

void PdcHub::setLiveNullEnabled(bool enabled) {
    if (!enabled) {
        liveNullEnabled_.store(false, std::memory_order_release);
        liveNullRmsDb_.store(-120.0f, std::memory_order_relaxed);
        return;
    }
    // No clearing here: tracks may be writing on the audio threads right now. Master drains its block on
    // every callback, so the accumulator never holds more than the current callback.
    liveNullRmsDb_.store(-120.0f, std::memory_order_relaxed);
    liveNullEnabled_.store(true, std::memory_order_release);
}

void PdcHub::setNullAnalysisEnabled(bool enabled) {
    nullAnalysis_.store(enabled, std::memory_order_release);
}

int PdcHub::liveNullStats(int& outMaxUnreported) const {
    int count = 0;
    int maxU = 0;
    for (const auto& ch : channels_) {
        if (!ch.hasEnd() || ch.inRack.load(std::memory_order_relaxed)) continue;
        const int u = ch.unreportedLat.load(std::memory_order_relaxed);
        const bool phaseOn = ch.phaseState.load(std::memory_order_relaxed) == static_cast<int>(PhaseState::Active);
        if ((u > 0 || phaseOn) && ch.hasMixGain()) {
            ++count;
            if (u > maxU) maxU = u;
        }
    }
    outMaxUnreported = maxU;
    return count;
}

ChannelSlot& PdcHub::channel(int ch1Based) {
    const int idx = std::clamp(ch1Based - 1, 0, kNumChannels - 1);
    return channels_[static_cast<size_t>(idx)];
}

void PdcHub::requestPing(int ch1Based) {
    auto& slot = channel(ch1Based);
    if (slot.hasStart() && slot.hasEnd()) {  // without an End nothing would ever finish the ping
        slot.measOwner.store(0, std::memory_order_relaxed);
        slot.pingInFlight.store(false, std::memory_order_relaxed);
        slot.pingElapsed.store(0, std::memory_order_relaxed);
        slot.measuredLatency.store(-1, std::memory_order_relaxed);
        slot.manualAtPing.store(-1, std::memory_order_relaxed);
        slot.preAtPing.store(-1, std::memory_order_relaxed);
        slot.pingConfidence.store(-1, std::memory_order_relaxed);
        slot.pingDispersion.store(0, std::memory_order_relaxed);
        slot.pingVarBands.store(0, std::memory_order_relaxed);
        slot.pingVarLoHz.store(0, std::memory_order_relaxed);
        slot.pingVarHiHz.store(0, std::memory_order_relaxed);
        slot.pingRequested.store(true, std::memory_order_release);
    }
}

void PdcHub::requestPingAll() {
    for (int ch = 1; ch <= kNumChannels; ++ch) {
        requestPing(ch);
    }
}

void PdcHub::cancelPings() {
    for (auto& ch : channels_) {
        ch.pingRequested.store(false, std::memory_order_relaxed);
        ch.pingInFlight.store(false, std::memory_order_relaxed);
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
    liveNullEnabled_.store(false, std::memory_order_release);
    nullAnalysis_.store(false, std::memory_order_release);
    masterFreePos_.store(0, std::memory_order_relaxed);
    masterOwner_.store(0, std::memory_order_relaxed);
    nullStale_.store(false, std::memory_order_relaxed);
    liveNullRmsDb_.store(-120.0f, std::memory_order_relaxed);
    for (auto& v : nullAccL_) v.store(0, std::memory_order_relaxed);
    for (auto& v : nullAccR_) v.store(0, std::memory_order_relaxed);
    for (auto& ch : channels_) {
        ch.endCount.store(0, std::memory_order_relaxed);
        ch.startCount.store(0, std::memory_order_relaxed);
        ch.pingRequested.store(false, std::memory_order_relaxed);
        ch.pingInFlight.store(false, std::memory_order_relaxed);
        ch.pingElapsed.store(0, std::memory_order_relaxed);
        ch.measuredLatency.store(-1, std::memory_order_relaxed);
        ch.manualAtPing.store(-1, std::memory_order_relaxed);
        ch.preAtPing.store(-1, std::memory_order_relaxed);
        ch.measOwner.store(0, std::memory_order_relaxed);
        ch.activeLatency.store(0, std::memory_order_relaxed);
        ch.unreportedLat.store(0, std::memory_order_relaxed);
        ch.pingConfidence.store(-1, std::memory_order_relaxed);
        ch.pingDispersion.store(0, std::memory_order_relaxed);
        ch.pingVarBands.store(0, std::memory_order_relaxed);
        ch.pingVarLoHz.store(0, std::memory_order_relaxed);
        ch.pingVarHiHz.store(0, std::memory_order_relaxed);
        ch.phaseState.store(0, std::memory_order_relaxed);
        ch.phaseDelay.store(0, std::memory_order_relaxed);
        ch.setMixGain(1.0f);
        ch.clearSendRoutes();
        ch.nullDelay.store(0, std::memory_order_relaxed);
        ch.inRack.store(false, std::memory_order_relaxed);
    }
}

// -----------------------------------------------------------------------------
// StereoDelayLine registration + DelayBufferService (background, non-RT allocation)
// -----------------------------------------------------------------------------

StereoDelayLine::StereoDelayLine() {
    DelayBufferService::instance().registerLine(this);
}

StereoDelayLine::~StereoDelayLine() {
    DelayBufferService::instance().unregisterLine(this);
}

struct DelayBufferService::Impl {
    std::mutex mu;
    std::condition_variable cv;
    std::vector<StereoDelayLine*> lines;
    std::thread worker;
    uint64_t generation = 0;
};

DelayBufferService& DelayBufferService::instance() {
    static DelayBufferService svc;
    return svc;
}

DelayBufferService::Impl& DelayBufferService::impl() {
    // Intentionally leaked: avoids static-destruction-order issues at module unload.
    static Impl* p = new Impl();
    return *p;
}

void DelayBufferService::registerLine(StereoDelayLine* line) {
    auto& d = impl();
    std::lock_guard<std::mutex> lock(d.mu);
    d.lines.push_back(line);
    if (!d.worker.joinable()) {
        const uint64_t myGen = d.generation;
        try {
            d.worker = std::thread([this, myGen]() {
                auto& s = impl();
                std::unique_lock<std::mutex> lk(s.mu);
                while (s.generation == myGen) {
                    s.cv.wait_for(lk, std::chrono::milliseconds(20));
                    if (s.generation != myGen) break;
                    for (auto* l : s.lines) {
                        if (l->allocationRequested() && !l->isReady()) l->allocate();
                    }
                }
            });
        } catch (const std::system_error&) {
            // No worker: lines without an eager allocate() simply stay pass-through (0 delay, 0 PDC).
        }
    }
}

void DelayBufferService::unregisterLine(StereoDelayLine* line) {
    auto& d = impl();
    std::thread toJoin;
    {
        std::lock_guard<std::mutex> lock(d.mu);
        d.lines.erase(std::remove(d.lines.begin(), d.lines.end(), line), d.lines.end());
        if (d.lines.empty() && d.worker.joinable()) {
            ++d.generation;
            toJoin = std::move(d.worker);
        }
    }
    d.cv.notify_all();
    if (toJoin.joinable()) toJoin.join();
}

void DelayBufferService::serviceNow() {
    auto& d = impl();
    std::lock_guard<std::mutex> lock(d.mu);
    for (auto* l : d.lines) {
        if (l->allocationRequested() && !l->isReady()) l->allocate();
    }
}

// ---------------------------------------------------------------------------
// LatencyMailboxRegistry
// ---------------------------------------------------------------------------
struct LatencyMailboxRegistry::Impl {
    std::mutex mu;
    std::unordered_map<int64_t, std::weak_ptr<LatencyMailbox>> boxes;
    int64_t next = 1;
};

LatencyMailboxRegistry& LatencyMailboxRegistry::instance() {
    static LatencyMailboxRegistry reg;
    return reg;
}

LatencyMailboxRegistry::Impl& LatencyMailboxRegistry::impl() {
    static Impl* p = new Impl(); // intentionally leaked: safe during static destruction
    return *p;
}

int64_t LatencyMailboxRegistry::add(const std::shared_ptr<LatencyMailbox>& mailbox) {
    auto& im = impl();
    std::lock_guard<std::mutex> lock(im.mu);
    const int64_t token = im.next++;
    im.boxes[token] = mailbox;
    return token;
}

void LatencyMailboxRegistry::remove(int64_t token) {
    auto& im = impl();
    std::lock_guard<std::mutex> lock(im.mu);
    im.boxes.erase(token);
}

std::shared_ptr<LatencyMailbox> LatencyMailboxRegistry::find(int64_t token) {
    auto& im = impl();
    std::lock_guard<std::mutex> lock(im.mu);
    auto it = im.boxes.find(token);
    return (it == im.boxes.end()) ? nullptr : it->second.lock();
}

} // namespace PdcFixer
