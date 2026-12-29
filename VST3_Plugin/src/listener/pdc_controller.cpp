#include "listener/pdc_controller.h"
#include "platform/pdc_view.h"

#include "base/source/fstreamer.h"
#include "pluginterfaces/base/fstrdefs.h"
#include "pluginterfaces/vst/ivstcomponent.h"
#include "public.sdk/source/vst/vstparameters.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>

namespace PdcFixer {

Steinberg::tresult PLUGIN_API PdcFixerController::initialize(Steinberg::FUnknown* context) {
    auto res = EditControllerEx1::initialize(context);
    if (res != Steinberg::kResultOk) return res;

    auto* roleParam = new Steinberg::Vst::StringListParameter(STR16("Role"), kParamRole);
    roleParam->appendString(STR16("End of the chain"));
    roleParam->appendString(STR16("Start of the chain"));
    roleParam->appendString(STR16("Master Hub"));
    parameters.addParameter(roleParam);

    parameters.addParameter(new Steinberg::Vst::RangeParameter(
        STR16("Channel"), kParamChannel, STR16(""), 1.0, static_cast<double>(kMaxChannels), 1.0,
        kMaxChannels - 1));

    auto* modeParam = new Steinberg::Vst::StringListParameter(STR16("Mode"), kParamMode);
    modeParam->appendString(STR16("Min Latency"));
    modeParam->appendString(STR16("Max Latency"));
    parameters.addParameter(modeParam);

    auto* gridParam = new Steinberg::Vst::StringListParameter(STR16("Grid"), kParamGrid);
    gridParam->appendString(STR16("Auto (Closest Bar)"));
    gridParam->appendString(STR16("Auto (Closest Bar)"));
    gridParam->appendString(STR16("Auto (Closest Bar)"));
    gridParam->appendString(STR16("Auto (2 Bars)"));
    gridParam->appendString(STR16("Auto (4 Bars)"));
    gridParam->setNormalized(0.5);
    parameters.addParameter(gridParam);

    parameters.addParameter(new Steinberg::Vst::RangeParameter(
        STR16("Manual Latency"), kParamManualLatency, STR16("smp"),
        0.0, static_cast<double>(kMaxManualLatency), 0.0, kMaxManualLatency));

    parameters.addParameter(
        STR16("Ping / Ping All"), STR16(""), 1, 0.0,
        Steinberg::Vst::ParameterInfo::kCanAutomate, kParamPing);

    parameters.addParameter(new Steinberg::Vst::RangeParameter(
        STR16("Measured Latency"), kParamMeasuredLatency, STR16("smp"),
        0.0, static_cast<double>(kMaxManualLatency), 0.0, kMaxManualLatency));
    // Not kIsReadOnly: Live hides read-only plug-in parameters from the LOM, and the Remote Script must read
    // this to account for unreported latency. The processor ignores host writes to it (output-only).

    parameters.addParameter(new Steinberg::Vst::RangeParameter(
        STR16("Pre-Start Latency"), kParamPreLatency, STR16("smp"),
        0.0, static_cast<double>(kMaxManualLatency), 0.0, kMaxManualLatency));

    parameters.addParameter(new Steinberg::Vst::RangeParameter(
        STR16("Align Delay"), kParamDirectDelay, STR16("smp"),
        0.0, static_cast<double>(kMaxDelaySamples), 0.0, kMaxDelaySamples));

    auto* positionParam = new Steinberg::Vst::StringListParameter(STR16("Position"), kParamPosition);
    positionParam->appendString(STR16("Chain End"));
    positionParam->appendString(STR16("Chain Start"));
    positionParam->appendString(STR16("Sync Point"));
    parameters.addParameter(positionParam);

    // Sidechain probe (driven by the Remote Script). None is kIsReadOnly: Live hides those from the LOM.
    parameters.addParameter(new Steinberg::Vst::RangeParameter(
        STR16("Probe Rounds"), kParamProbeRounds, STR16(""), 0.0, static_cast<double>(kMaxProbeRounds), 0.0,
        kMaxProbeRounds));
    parameters.addParameter(new Steinberg::Vst::RangeParameter(
        STR16("Probe Code"), kParamProbeCode, STR16(""), 0.0, static_cast<double>(kMaxProbeMask), 0.0, kMaxProbeMask));
    parameters.addParameter(new Steinberg::Vst::RangeParameter(
        STR16("Probe Result"), kParamProbeResult, STR16(""), 0.0, static_cast<double>(kMaxProbeMask), 0.0,
        kMaxProbeMask));  // output-only: the processor ignores host writes
    parameters.addParameter(new Steinberg::Vst::RangeParameter(
        STR16("Listener ID"), kParamListenerId, STR16(""), 0.0, static_cast<double>(kMaxListenerId), 0.0,
        kMaxListenerId));
    parameters.addParameter(new Steinberg::Vst::RangeParameter(
        STR16("Probe Key"), kParamProbeKey, STR16(""), 0.0, static_cast<double>(kMaxListenerId), 0.0, kMaxListenerId));
    // The running build's version code (e.g. 302 = 0.3.2). Master Control compares it with its own build; a
    // listener restored from an older set doesn't have this parameter at all (Live keeps the saved list).
    parameters.addParameter(new Steinberg::Vst::RangeParameter(
        STR16("Listener Version"), kParamListenerVersion, STR16(""), 0.0, static_cast<double>(kMaxVersionCode),
        static_cast<double>(kVersionCode), kMaxVersionCode));
    // Not "Phase Align": Remote Scripts up to v0.4.1 take any name containing "align" for Align Delay.
    auto* phaseParam = new Steinberg::Vst::StringListParameter(STR16("Phase Fix"), kParamPhaseFix);
    phaseParam->appendString(STR16("Off"));
    phaseParam->appendString(STR16("On"));
    parameters.addParameter(phaseParam);
    // Neither is saved with the set: the Remote Script sets the first again, the second is an output.
    // (Names without "ping", "align", "manual" or "measured": the script matches those by substring.)
    parameters.addParameter(new Steinberg::Vst::RangeParameter(
        STR16("Switch Delay"), kParamSwitchDelay, STR16("smp"), 0.0, static_cast<double>(kMaxLongUnreported), 0.0,
        kMaxLongUnreported));
    parameters.addParameter(new Steinberg::Vst::RangeParameter(
        STR16("Held Ahead"), kParamHeldAhead, STR16("smp"), 0.0, static_cast<double>(kMaxLongUnreported), 0.0,
        kMaxLongUnreported, Steinberg::Vst::ParameterInfo::kCanAutomate));
    parameters.addParameter(new Steinberg::Vst::RangeParameter(
        STR16("Match Count"), kParamMatchCount, STR16(""), 0.0, static_cast<double>(kMaxMatchCount), 0.0,
        kMaxMatchCount));
    // Set by the Remote Script when the user confirms a hidden latency above the normal limit (LONG).
    parameters.addParameter(new Steinberg::Vst::RangeParameter(
        STR16("Long Latency"), kParamLongLatency, STR16("smp"), 0.0, static_cast<double>(kMaxLongUnreported), 0.0,
        kMaxLongUnreported));

    return Steinberg::kResultOk;
}

Steinberg::tresult PLUGIN_API PdcFixerController::setParamNormalized(
    Steinberg::Vst::ParamID tag, Steinberg::Vst::ParamValue value) {
    if (tag == kParamRole && roleDisplay_) {
        const int r = std::clamp(static_cast<int>(std::llround(value * 2.0)), 0, 2);
        roleDisplay_->store(r, std::memory_order_relaxed);
    }
    return EditControllerEx1::setParamNormalized(tag, value);
}

uint64_t PdcFixerController::steadyNowMs() {
    using namespace std::chrono;
    return static_cast<uint64_t>(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

void PdcFixerController::pollLatency() {
    pollLatency(steadyNowMs());
}

void PdcFixerController::pollLatency(uint64_t nowMs) {
    if (!mailbox_ || !componentHandler) return;

    if (mailbox_->dirty.exchange(false, std::memory_order_acq_rel)) {
        const int desired = mailbox_->desiredLatency.load(std::memory_order_relaxed);
        if (desired == lastCommittedLatency_) {
            // Latency bounced back to what the host already knows -> cancel pending restart
            hasPending_ = false;
            return;
        }
        if (!hasPending_ || desired != pendingLatency_) {
            pendingLatency_ = desired;
            pendingSinceMs_ = nowMs;
            hasPending_ = true;
        }
    }

    if (!hasPending_) return;

    const bool playing = mailbox_->playing.load(std::memory_order_relaxed);
    if (lastCommittedLatency_ >= 0) {
        // Wait for consecutive parameter writes (e.g. Manual + Pre + Align + Role) to settle into one restart.
        if (nowMs < pendingSinceMs_ || (nowMs - pendingSinceMs_) < kStopSettleMs) return;
        if (playing) {
            // Never churn the host's PDC graph more than once per cooldown while transport is rolling;
            // 1-sample jitter waits twice as long so rounding wobble never causes audio drops.
            const uint64_t minGap = (std::abs(pendingLatency_ - lastCommittedLatency_) <= 1)
                                        ? (2 * kPlayCooldownMs)
                                        : kPlayCooldownMs;
            if (nowMs < lastCommitMs_ || (nowMs - lastCommitMs_) < minGap) return;
        }
    }

    lastCommittedLatency_ = pendingLatency_;
    lastCommitMs_ = nowMs;
    hasPending_ = false;
    componentHandler->restartComponent(Steinberg::Vst::kLatencyChanged);
}

void PdcFixerController::stopLatencyTimer() {
    if (latencyTimer_) {
        latencyTimer_->stop();
        latencyTimer_->release();
        latencyTimer_ = nullptr;
    }
    timerTarget_.owner = nullptr;
}

Steinberg::tresult PLUGIN_API PdcFixerController::terminate() {
    stopLatencyTimer();
    mailbox_.reset();
    return EditControllerEx1::terminate();
}

PdcFixerController::~PdcFixerController() {
    stopLatencyTimer();
}

Steinberg::IPlugView* PLUGIN_API PdcFixerController::createView(Steinberg::FIDString /*name*/) {
    // Return nullptr so Ableton Live never pops open a floating VST3 window
    return nullptr;
}

Steinberg::tresult PLUGIN_API PdcFixerController::setComponentState(Steinberg::IBStream* state) {
    if (!state) return Steinberg::kResultFalse;
    Steinberg::IBStreamer s(state, kLittleEndian);
    Steinberg::uint32 magic = 0, ver = 0;
    if (!s.readInt32u(magic) || magic != kStateMagic) return Steinberg::kResultFalse;
    if (!s.readInt32u(ver) || ver < 1 || ver > kStateVersion) return Steinberg::kResultFalse;

    Steinberg::int32 r = 0, ch = 1, m = 0, g = 2, lat = 0;
    s.readInt32(r);
    s.readInt32(ch);
    s.readInt32(m);
    s.readInt32(g);
    s.readInt32(lat);

    if (roleDisplay_) {
        roleDisplay_->store(std::clamp<int>(r, 0, 2), std::memory_order_relaxed);
    }
    setParamNormalized(kParamRole, static_cast<double>(r) / 2.0);
    setParamNormalized(kParamChannel, static_cast<double>(ch - 1) / static_cast<double>(kMaxChannels - 1));
    setParamNormalized(kParamMode, m ? 1.0 : 0.0);
    setParamNormalized(kParamGrid, static_cast<double>(g) / 4.0);
    setParamNormalized(kParamManualLatency, static_cast<double>(lat) / static_cast<double>(kMaxManualLatency));
    Steinberg::int32 dd = 0;
    if (ver >= 2) {
        Steinberg::int32 pre = 0, hasDd = 0;
        if (s.readInt32(pre)) {
            setParamNormalized(kParamPreLatency, static_cast<double>(std::clamp<int>(pre, 0, kMaxManualLatency)) / static_cast<double>(kMaxManualLatency));
        }
        (void)s.readInt32(dd);
        (void)s.readInt32(hasDd);
    }
    if (ver >= 3) {
        Steinberg::int32 meas = -1;
        (void)s.readInt32(meas);
    }
    Steinberg::int32 pos = 0;
    if (ver >= 4) {
        (void)s.readInt32(pos);
    } else {
        dd = 0; // mirrors PdcFixerProcessor::setState: pre-v4 Align Delay values are never applied
    }
    setParamNormalized(kParamDirectDelay, static_cast<double>(std::clamp<int>(dd, 0, kMaxDelaySamples)) / static_cast<double>(kMaxDelaySamples));
    setParamNormalized(kParamPosition, static_cast<double>(std::clamp<int>(pos, 0, 2)) / 2.0);
    Steinberg::int32 lid = 0, key = 0;
    if (ver >= 5) {
        (void)s.readInt32(lid);
        (void)s.readInt32(key);
    }
    setParamNormalized(kParamListenerId, static_cast<double>(std::clamp<int>(lid, 0, kMaxListenerId)) / kMaxListenerId);
    setParamNormalized(kParamProbeKey, static_cast<double>(std::clamp<int>(key, 0, kMaxListenerId)) / kMaxListenerId);
    Steinberg::int32 longLat = 0;
    if (ver >= 7) (void)s.readInt32(longLat);
    setParamNormalized(kParamLongLatency, static_cast<double>(std::clamp<int>(longLat, 0, kMaxLongUnreported)) / kMaxLongUnreported);
    Steinberg::int32 phaseFix = 0;
    if (ver >= 6) (void)s.readInt32(phaseFix);
    setParamNormalized(kParamPhaseFix, phaseFix ? 1.0 : 0.0);
    // never the version a set was saved with: always this build
    setParamNormalized(kParamListenerVersion, static_cast<double>(kVersionCode) / kMaxVersionCode);
    return Steinberg::kResultOk;
}

Steinberg::tresult PLUGIN_API PdcFixerController::notify(Steinberg::Vst::IMessage* message) {
    if (message && message->getMessageID() && std::strcmp(message->getMessageID(), kLatencyMailboxMsgId) == 0) {
        Steinberg::int64 token = 0;
        if (auto* attrs = message->getAttributes()) attrs->getInt("token", token);
        mailbox_ = LatencyMailboxRegistry::instance().find(static_cast<int64_t>(token));
        if (mailbox_ && !latencyTimer_) {
            timerTarget_.owner = this;
            latencyTimer_ = Steinberg::Timer::create(&timerTarget_, 20); // fires on the UI/main run loop
        }
        pollLatency();
        return Steinberg::kResultOk;
    }
    return EditControllerEx1::notify(message);
}

} // namespace PdcFixer
