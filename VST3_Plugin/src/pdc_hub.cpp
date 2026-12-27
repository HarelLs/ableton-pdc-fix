#include "pdc_hub.h"
#include "delay_line.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <system_error>
#include <thread>
#include <unordered_map>
#include <vector>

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
        slot.measuredLatency.store(-1, std::memory_order_relaxed);
        slot.manualAtPing.store(-1, std::memory_order_relaxed);
        slot.preAtPing.store(-1, std::memory_order_relaxed);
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
        ch.manualAtPing.store(-1, std::memory_order_relaxed);
        ch.preAtPing.store(-1, std::memory_order_relaxed);
        ch.activeLatency.store(0, std::memory_order_relaxed);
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
