#pragma once

#include "core/pdc_hub.h"
#include "core/pdc_ids.h"
#include "base/source/timer.h"
#include "public.sdk/source/vst/vsteditcontroller.h"

#include <atomic>
#include <memory>

namespace PdcFixer {

class PdcFixerController : public Steinberg::Vst::EditControllerEx1 {
public:
    static Steinberg::FUnknown* createInstance(void*) {
        return static_cast<Steinberg::Vst::IEditController*>(new PdcFixerController());
    }

    Steinberg::tresult PLUGIN_API initialize(Steinberg::FUnknown* context) override;
    Steinberg::tresult PLUGIN_API setComponentState(Steinberg::IBStream* state) override;
    Steinberg::tresult PLUGIN_API setParamNormalized(Steinberg::Vst::ParamID tag,
                                                     Steinberg::Vst::ParamValue value) override;
    Steinberg::IPlugView* PLUGIN_API createView(Steinberg::FIDString name) override;
    Steinberg::tresult PLUGIN_API notify(Steinberg::Vst::IMessage* message) override;
    Steinberg::tresult PLUGIN_API terminate() override;
    ~PdcFixerController() override;

    // UI thread: forwards a latency change reported by the processor to the host,
    // with settle/cooldown hysteresis to prevent host PDC graph churn mid-playback.
    static constexpr uint64_t kStopSettleMs = 80;
    static constexpr uint64_t kPlayCooldownMs = 1000;

    void pollLatency();
    void pollLatency(uint64_t nowMs);
    bool hasPendingLatencyChange() const {
        return hasPending_ || (mailbox_ && mailbox_->dirty.load(std::memory_order_acquire));
    }

private:
    static uint64_t steadyNowMs();
    struct LatencyTimerTarget final : Steinberg::ITimerCallback {
        PdcFixerController* owner = nullptr;
        void onTimer(Steinberg::Timer*) override {
            if (owner) owner->pollLatency();
        }
    };
    void stopLatencyTimer();

    std::shared_ptr<LatencyMailbox> mailbox_;
    Steinberg::Timer* latencyTimer_ = nullptr;
    LatencyTimerTarget timerTarget_;
    std::shared_ptr<std::atomic<int>> roleDisplay_ = std::make_shared<std::atomic<int>>(0);
    int lastCommittedLatency_ = -1;
    int pendingLatency_ = -1;
    uint64_t pendingSinceMs_ = 0;
    uint64_t lastCommitMs_ = 0;
    bool hasPending_ = false;
};

} // namespace PdcFixer
