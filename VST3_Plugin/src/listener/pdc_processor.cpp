#include "listener/pdc_processor.h"

#include "base/source/fstreamer.h"
#include "pluginterfaces/vst/ivstparameterchanges.h"
#include "pluginterfaces/vst/ivstprocesscontext.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <thread>

namespace PdcFixer {

namespace {
constexpr int kMaxPingTimeoutSamples = 96000; // ~2.0s @ 48 kHz so muted/broken chains never stall long
constexpr int kPingPeakHold = 256;            // after arming, listen at least this long for the strongest arrival
constexpr int kRegisteredSync = 3;            // Sync Point listeners never count as End/Start in the hub
constexpr float kFadeStep = 1.0f / 64.0f;

inline void copyThrough(const float* in, float* out, int n) {
    if (out != in) std::memcpy(out, in, static_cast<size_t>(n) * sizeof(float));
}

inline void clearOut(float* outL, float* outR, int n) {
    std::memset(outL, 0, static_cast<size_t>(n) * sizeof(float));
    if (outR != outL) std::memset(outR, 0, static_cast<size_t>(n) * sizeof(float));
}
} // namespace

static std::atomic<uint32_t> gListenerSerial{0};

PdcFixerProcessor::PdcFixerProcessor() : serial_(++gListenerSerial) {
    setControllerClass(kControllerUID);
}

PdcFixerProcessor::~PdcFixerProcessor() {
    unregisterCurrentRole();
}

Steinberg::tresult PLUGIN_API PdcFixerProcessor::initialize(Steinberg::FUnknown* context) {
    auto res = AudioEffect::initialize(context);
    if (res != Steinberg::kResultOk) return res;

    addAudioInput(STR16("Stereo In"), Steinberg::Vst::SpeakerArr::kStereo);
    addAudioOutput(STR16("Stereo Out"), Steinberg::Vst::SpeakerArr::kStereo);

    registerCurrentRole();
    if (!mailbox_) {
        mailbox_ = std::make_shared<LatencyMailbox>();
        mailboxToken_ = LatencyMailboxRegistry::instance().add(mailbox_);
    }
    if (!pingCorr_) {
        pingCorr_ = std::make_unique<PingCorrelator>();
    }
    return Steinberg::kResultOk;
}

Steinberg::tresult PLUGIN_API PdcFixerProcessor::terminate() {
    unregisterCurrentRole();
    if (mailboxToken_ != 0) {
        LatencyMailboxRegistry::instance().remove(mailboxToken_);
        mailboxToken_ = 0;
    }
    return AudioEffect::terminate();
}

Steinberg::tresult PLUGIN_API PdcFixerProcessor::connect(Steinberg::Vst::IConnectionPoint* other) {
    const auto res = AudioEffect::connect(other);
    // Non-RT (host UI thread): hand the controller our latency mailbox so it can call
    // restartComponent(kLatencyChanged) from its own UI-thread timer.
    if (res == Steinberg::kResultOk && mailboxToken_ != 0) {
        if (auto* msg = allocateMessage()) {
            msg->setMessageID(kLatencyMailboxMsgId);
            if (auto* attrs = msg->getAttributes()) attrs->setInt("token", mailboxToken_);
            sendMessage(msg);
            msg->release();
        }
    }
    return res;
}

Steinberg::tresult PLUGIN_API PdcFixerProcessor::setupProcessing(Steinberg::Vst::ProcessSetup& newSetup) {
    if (newSetup.sampleRate > 0.0) sampleRate_ = newSetup.sampleRate;
    delayLine_.reset();
    lastDelayApplied_ = -1;
    wasPlaying_ = false;
    tailGate_.reset();
    fadeGain_ = 1.0f;
    unrepHist_.assign(static_cast<size_t>(kUnrepHistSize) * 2, 0.0f);
    histInUse_ = nullptr;
    unrepWp_ = 0;
    unrepFilled_ = 0;
    hasLastContTime_ = false;
    expectedNextContTime_ = 0;
    pingArmAt_ = -1;
    pingPick_.reset();
    longPing_.reset();
    longDone_ = false;
    if (pingCorr_) pingCorr_->reset(0);
    phaseConv_.allocate(std::max<int>(newSetup.maxSamplesPerBlock, 1024));
    switchLine_.prepare(std::max<int>(newSetup.maxSamplesPerBlock, 1024));
    phaseWasOn_ = false;
    // Non-RT context: eagerly allocate when the restored state already needs a delay.
    const bool mayDelay = role_.load(std::memory_order_relaxed) != static_cast<int>(Role::Start) &&
                          (directDelay_.load(std::memory_order_relaxed) > 0 ||
                           mode_.load(std::memory_order_relaxed) == 1);
    if (mayDelay || delayLine_.allocationRequested()) delayLine_.allocate();
    if (longLatency_.load(std::memory_order_relaxed) > 0 || longHist_.allocationRequested()) longHist_.allocate();
    if (longSwitch_.allocationRequested()) longSwitch_.allocate();
    return AudioEffect::setupProcessing(newSetup);
}

Steinberg::tresult PLUGIN_API PdcFixerProcessor::setActive(Steinberg::TBool state) {
    if (state && delayLine_.allocationRequested()) delayLine_.allocate(); // non-RT host callback
    return AudioEffect::setActive(state);
}

Steinberg::tresult PLUGIN_API PdcFixerProcessor::setProcessing(Steinberg::TBool /*state*/) {
    // Host may suspend/resume processing across silent gaps (P0-5): clear contiguous null-history
    // tracking so resumed audio never differences against stale pre-gap samples.
    unrepFilled_ = 0;
    hasLastContTime_ = false;
    expectedNextContTime_ = 0;
    delayLine_.reset();
    lastDelayApplied_ = -1;
    phaseWasOn_ = false;
    return Steinberg::kResultOk;
}

Steinberg::uint32 PLUGIN_API PdcFixerProcessor::getLatencySamples() {
    return static_cast<Steinberg::uint32>(std::max(0, reportedPdc_.load(std::memory_order_relaxed)));
}

void PdcFixerProcessor::readMeasurement(const ChannelSlot& slot, int& measured, int& manualAt, int& preAt) const {
    const uint32_t owner = slot.measOwner.load(std::memory_order_acquire);
    if (owner == serial_ || (owner == 0 && slot.measuredLatency.load(std::memory_order_relaxed) >= 0)) {
        measured = slot.measuredLatency.load(std::memory_order_relaxed);
        manualAt = slot.manualAtPing.load(std::memory_order_relaxed);
        preAt = slot.preAtPing.load(std::memory_order_relaxed);
    } else {
        // The slot belongs to another track's End: this track moved to a new channel number
        measured = ownMeasured_.load(std::memory_order_relaxed);
        manualAt = ownManualAtPing_.load(std::memory_order_relaxed);
        preAt = ownPreAtPing_.load(std::memory_order_relaxed);
    }
}

void PdcFixerProcessor::unregisterCurrentRole() {
    while (regBusy_.test_and_set(std::memory_order_acquire)) {
    }
    unregisterRoleLocked();
    regBusy_.clear(std::memory_order_release);
}

void PdcFixerProcessor::unregisterRoleLocked() {
    auto& hub = PdcHub::instance();
    if (registeredRole_ == static_cast<int>(Role::End) && registeredChannel_ >= 1) {
        auto& sl = hub.channel(registeredChannel_);
        const int before = sl.endCount.fetch_sub(1, std::memory_order_relaxed);
        if (before <= 1) {
            if (before < 1) sl.endCount.store(0, std::memory_order_relaxed);
            sl.pingRequested.store(false, std::memory_order_relaxed);
            sl.pingInFlight.store(false, std::memory_order_relaxed);
            sl.activeLatency.store(0, std::memory_order_relaxed);
            sl.unreportedLat.store(0, std::memory_order_relaxed);
            sl.phaseState.store(0, std::memory_order_relaxed);
            sl.phaseDelay.store(0, std::memory_order_relaxed);
            sl.inRack.store(false, std::memory_order_relaxed);
        }
    } else if (registeredRole_ == static_cast<int>(Role::Start) && registeredChannel_ >= 1) {
        auto& sl = hub.channel(registeredChannel_);
        const int before = sl.startCount.fetch_sub(1, std::memory_order_relaxed);
        if (before <= 1) {
            if (before < 1) sl.startCount.store(0, std::memory_order_relaxed);
            sl.pingRequested.store(false, std::memory_order_relaxed);
            sl.pingInFlight.store(false, std::memory_order_relaxed);
            // Keep sl.measuredLatency intact so toggling Fix: ON/OFF (A/B bypass) never wipes ping results!
        }
    } else if (registeredRole_ == static_cast<int>(Role::Master)) {
        if (hub.masterCount.fetch_sub(1, std::memory_order_relaxed) <= 1) {
            hub.masterCount.store(0, std::memory_order_relaxed);
        }
    }
    registeredRole_ = -1;
    registeredChannel_ = -1;
}

void PdcFixerProcessor::registerCurrentRole() {
    const int r = role_.load(std::memory_order_relaxed);
    const int ch = channel_.load(std::memory_order_relaxed);
    const bool isSync = (r == static_cast<int>(Role::End)) &&
                        (position_.load(std::memory_order_relaxed) == static_cast<int>(Position::SyncPoint));
    const int key = isSync ? kRegisteredSync : r;
    if (regBusy_.test_and_set(std::memory_order_acquire)) return;  // never wait: the next block retries
    if (key == registeredRole_ && ch == registeredChannel_) {
        regBusy_.clear(std::memory_order_release);
        return;
    }

    unregisterRoleLocked();
    auto& hub = PdcHub::instance();
    if (key == static_cast<int>(Role::End)) {
        hub.channel(ch).endCount.fetch_add(1, std::memory_order_relaxed);
    } else if (key == static_cast<int>(Role::Start)) {
        hub.channel(ch).startCount.fetch_add(1, std::memory_order_relaxed);
    } else if (key == static_cast<int>(Role::Master)) {
        hub.masterCount.fetch_add(1, std::memory_order_relaxed);
    }
    registeredRole_ = key;
    registeredChannel_ = ch;
    regBusy_.clear(std::memory_order_release);
}

void PdcFixerProcessor::notifyLatencyChanged(int newLatency, bool isPlaying) {
    // Called from process(): never allocate or call into the host here (the previous IMessage +
    // restartComponent from the audio thread broke RT safety and Live ignored it). The controller's
    // UI-thread timer picks this up with debounce/hysteresis and notifies the host.
    if (mailbox_) {
        mailbox_->desiredLatency.store(newLatency, std::memory_order_relaxed);
        mailbox_->playing.store(isPlaying, std::memory_order_relaxed);
        mailbox_->dirty.store(true, std::memory_order_release);
    }
}

// Audio thread, Sync Point: listens to the same ping as the Chain End. Its window can't end later than the Chain
// End's (which has at least as much reported latency in front), so the ping is never over before this is done.
void PdcFixerProcessor::measureAtSync(const ChannelSlot& slot, const float* inL, const float* inR, int n, double sr) {
    if (!pingCorr_) return;
    auto found = [&](const PingCorrelator::Result& corr, int declaredHere) {
        syncDone_ = true;
        if (!corr.matchedProbe || corr.lagSamples < 0 || corr.lagSamples - declaredHere > kMaxLongUnreported) return;
        matchCount_ = matchCount_ >= kMaxMatchCount ? 1 : matchCount_ + 1;
        syncManualAt_.store(manualLatency_.load(std::memory_order_relaxed), std::memory_order_relaxed);
        syncMeasured_.store(corr.lagSamples, std::memory_order_relaxed);
    };
    if (!slot.pingInFlight.load(std::memory_order_acquire)) {
        longPing_.reset();
        return;
    }
    const int manual = manualLatency_.load(std::memory_order_relaxed);
    const int declared = std::max(0, manual - slot.startLatency.load(std::memory_order_relaxed));
    const int elapsed = slot.pingElapsed.load(std::memory_order_relaxed);
    if (elapsed == 0) {
        pingCorr_->reset(declared);
        longPing_.reset();
        syncMeasured_.store(-1, std::memory_order_relaxed);
        syncDone_ = false;
    }
    if (syncDone_) return;
    const int last = declared + kMaxPingUnreported + PingCorrelator::kProbeLen + 128;
    for (int i = 0; i < n; ++i) {
        pingCorr_->push(elapsed + i, 0.5f * (inL[i] + inR[i]));
        if (longPing_.active()) {
            PingCorrelator::Result corr{};
            if (!longPing_.step(*pingCorr_, declared + kMaxLongUnreported, sr, corr)) continue;
            found(corr, declared);
            return;
        }
        if (elapsed + i < last) continue;
        const PingCorrelator::Result corr = pingCorr_->analyze(sr);
        if (corr.matchedProbe && corr.lagSamples - declared <= kMaxPingUnreported) {
            found(corr, declared);
            return;
        }
        longPing_.begin();
    }
}

// Audio thread: tells the Remote Script a measured latency and that it is a new one (read-only parameters).
void PdcFixerProcessor::publishResult(Steinberg::Vst::ProcessData& data, int latency) {
    if (!data.outputParameterChanges) return;
    Steinberg::int32 idx = 0;
    if (latency != lastReportedMeasured_) {
        if (auto* outQ = data.outputParameterChanges->addParameterData(kParamMeasuredLatency, idx)) {
            outQ->addPoint(0, std::clamp(static_cast<double>(latency) / static_cast<double>(kMaxManualLatency), 0.0, 1.0),
                           idx);
            lastReportedMeasured_ = latency;
        }
    }
    if (matchCount_ != lastPublishedMatch_) {
        if (auto* outQ = data.outputParameterChanges->addParameterData(kParamMatchCount, idx)) {
            outQ->addPoint(0, static_cast<double>(matchCount_) / static_cast<double>(kMaxMatchCount), idx);
            lastPublishedMatch_ = matchCount_;
        }
    }
}

void PdcFixerProcessor::holdBack(const float* inL, const float* inR, int n, int most, bool restart, const float*& srcL,
                                 const float*& srcR) {
    float* store = nullptr;
    if (most >= SwitchDelay::kSize) {  // more than its own buffer holds
        store = longSwitch_.data();
        if (store == nullptr) longSwitch_.requestAllocation();  // until then it holds back what it can
    }
    switchLine_.useStore(store, static_cast<int>(StereoDelayLine::kCapacity));
    if (lastSwitchBlock_ + 1 != procBlock_ || restart) switchLine_.reset();
    lastSwitchBlock_ = procBlock_;
    switchLine_.process(inL, inR, n, std::min(switchDelay_.load(std::memory_order_relaxed), most));
    srcL = switchLine_.outL();
    srcR = switchLine_.outR();
}

// Audio thread, right after a ping: turn the measured phase into the correction filter.
void PdcFixerProcessor::updatePhaseFir(const PingCorrelator::Result& corr, double sr) {
    if (corr.dispersion < 3) {  // the same latency at every frequency: nothing to correct
        clearPhaseFir();
        lastDesign_.taps = 1;  // = "no correction", for the next ping to compare with
        lastDesign_.pre = 0;
        lastDesign_.h[0] = 1.0f;
        lastDesign_.sampleRate = sr;
        return;
    }
    if (!pingCorr_->designPhaseFir(corr, sr, newDesign_)) {
        clearPhaseFir();
        phaseFail_ = PhaseState::Unusable;
        return;
    }
    // A filter measured once can't show whether the chain holds still. The Remote Script pings a track with Phase
    // Fix on twice in a row, so a changed setting settles while a phaser or chorus keeps disagreeing with itself.
    constexpr float kSameFilter = 0.98f;
    const bool moving = phaseFix_.load(std::memory_order_relaxed) != 0 && lastDesign_.valid() && std::fabs(lastDesign_.sampleRate - newDesign_.sampleRate) < 1.0 &&
                        pingCorr_->phaseAgreement(lastDesign_, newDesign_) < kSameFilter;
    lastDesign_ = newDesign_;
    phaseFir_ = newDesign_;
    phaseFail_ = PhaseState::None;
    if (moving) {
        phaseFir_.taps = 0;
        phaseFail_ = PhaseState::Moving;
    }
    phasePublishPending_ = true;
}

void PdcFixerProcessor::clearPhaseFir() {
    phaseFir_.taps = 0;
    lastDesign_.taps = 0;
    phaseFail_ = PhaseState::None;
    phasePublishPending_ = true;
}

void PdcFixerProcessor::processDelayed(const float* inL, const float* inR, float* outL, float* outR,
                                       int n, int delay) {
    if (delay != lastDelayApplied_) {
        const bool wasDelaying = lastDelayApplied_ > 0;  // dropping a delay jumps in time too: fade
        delayLine_.reset();
        lastDelayApplied_ = delay;
        fadeGain_ = (delay > 0 || wasDelaying) ? 0.0f : 1.0f;
    }

    // Ultra-fast block memcpy path for 0-delay listeners (zero per-sample overhead, bit-exact)
    if (delay <= 0 && fadeGain_ >= 1.0f) {
        copyThrough(inL, outL, n);
        if (outR != outL) copyThrough(inR, outR, n);
        return;
    }

    for (int i = 0; i < n; ++i) {
        float yL = 0.0f;
        float yR = 0.0f;
        const bool valid = delayLine_.processSample(inL[i], inR[i], delay, yL, yR);
        if (!valid) {
            // Delay-line warm-up: silence, and only start the 64-sample fade once real audio arrives.
            outL[i] = 0.0f;
            if (outR != outL) outR[i] = 0.0f;
            continue;
        }
        if (fadeGain_ < 1.0f) fadeGain_ = std::min(1.0f, fadeGain_ + kFadeStep);
        outL[i] = yL * fadeGain_;
        if (outR != outL) outR[i] = yR * fadeGain_;
    }
}

Steinberg::tresult PLUGIN_API PdcFixerProcessor::process(Steinberg::Vst::ProcessData& data) {
    auto& hub = PdcHub::instance();

    // 1. Read incoming parameter automation/UI changes
    if (data.inputParameterChanges) {
        const int32_t count = data.inputParameterChanges->getParameterCount();
        for (int32_t i = 0; i < count; ++i) {
            auto* q = data.inputParameterChanges->getParameterData(i);
            if (!q || q->getPointCount() == 0) continue;
            Steinberg::Vst::ParamValue val = 0.0;
            Steinberg::int32 offset = 0;
            if (q->getPoint(q->getPointCount() - 1, offset, val) != Steinberg::kResultOk) continue;

            switch (q->getParameterId()) {
                case kParamRole: {
                    const int r = std::clamp(static_cast<int>(std::llround(val * 2.0)), 0, 2);
                    role_.store(r, std::memory_order_relaxed);
                    registerCurrentRole();
                    break;
                }
                case kParamChannel: {
                    const int ch = std::clamp(1 + static_cast<int>(std::llround(val * (kMaxChannels - 1))), 1, kMaxChannels);
                    channel_.store(ch, std::memory_order_relaxed);
                    registerCurrentRole();
                    break;
                }
                case kParamPosition: {
                    const int p = std::clamp(static_cast<int>(std::llround(val * 2.0)), 0, 2);
                    position_.store(p, std::memory_order_relaxed);
                    registerCurrentRole();
                    break;
                }
                case kParamMode: {
                    mode_.store((val >= 0.5) ? 1 : 0, std::memory_order_relaxed);
                    break;
                }
                case kParamGrid: {
                    grid_.store(std::clamp(static_cast<int>(std::llround(val * 4.0)), 0, 4), std::memory_order_relaxed);
                    break;
                }
                case kParamManualLatency: {
                    const int lat = std::clamp(static_cast<int>(std::llround(val * kMaxManualLatency)), 0, kMaxManualLatency);
                    manualLatency_.store(lat, std::memory_order_relaxed);
                    break;
                }
                case kParamPreLatency: {
                    const int pre = std::clamp(static_cast<int>(std::llround(val * kMaxManualLatency)), 0, kMaxManualLatency);
                    preLatency_.store(pre, std::memory_order_relaxed);
                    break;
                }
                case kParamDirectDelay: {
                    const int dd = std::clamp(static_cast<int>(std::llround(val * kMaxDelaySamples)), 0, kMaxDelaySamples);
                    directDelay_.store(dd, std::memory_order_relaxed);
                    hasDirectDelay_.store(true, std::memory_order_relaxed);
                    break;
                }
                case kParamProbeRounds:
                    probeRounds_.store(std::clamp(static_cast<int>(std::llround(val * kMaxProbeRounds)), 0, kMaxProbeRounds),
                                       std::memory_order_relaxed);
                    break;
                case kParamProbeCode:
                    probeCode_.store(std::clamp(static_cast<int>(std::llround(val * kMaxProbeMask)), 0, kMaxProbeMask),
                                     std::memory_order_relaxed);
                    break;
                case kParamListenerId:
                    listenerId_.store(std::clamp(static_cast<int>(std::llround(val * kMaxListenerId)), 0, kMaxListenerId),
                                      std::memory_order_relaxed);
                    break;
                case kParamProbeKey:
                    probeKey_.store(std::clamp(static_cast<int>(std::llround(val * kMaxListenerId)), 0, kMaxListenerId),
                                    std::memory_order_relaxed);
                    break;
                case kParamPhaseFix:
                    phaseFix_.store((val >= 0.5) ? 1 : 0, std::memory_order_relaxed);
                    break;
                case kParamSwitchDelay:
                    switchDelay_.store(std::clamp(static_cast<int>(std::llround(val * kMaxLongUnreported)), 0,
                                                  kMaxLongUnreported), std::memory_order_relaxed);
                    break;
                case kParamHeldAhead:
                    heldAhead_.store(std::clamp(static_cast<int>(std::llround(val * kMaxLongUnreported)), 0,
                                                kMaxLongUnreported), std::memory_order_relaxed);
                    break;
                case kParamLongLatency:
                    longLatency_.store(std::clamp(static_cast<int>(std::llround(val * kMaxLongUnreported)), 0,
                                                  kMaxLongUnreported), std::memory_order_relaxed);
                    break;
                case kParamListenerVersion:
                    versionPublished_ = false;  // the host wrote a (saved / stale) value: publish ours again
                    break;
                case kParamPing: {
                    if (val >= 0.5) {
                        if (role_.load(std::memory_order_relaxed) == static_cast<int>(Role::Master)) {
                            hub.requestPingAll();
                        } else {
                            hub.requestPing(channel_.load(std::memory_order_relaxed));
                        }
                    }
                    break;
                }
                default: break;
            }
        }
    }

    registerCurrentRole();  // picks up a change that setState() couldn't register while a block was running

    // Listener Version always shows the running build, whatever value Live restored from a saved set.
    if (!versionPublished_ && data.outputParameterChanges) {
        Steinberg::int32 idx = 0;
        if (auto* outQ = data.outputParameterChanges->addParameterData(kParamListenerVersion, idx)) {
            outQ->addPoint(0, static_cast<double>(kVersionCode) / static_cast<double>(kMaxVersionCode), idx);
            versionPublished_ = true;
        }
    }

    if (data.numInputs == 0 || data.numOutputs == 0 || data.numSamples <= 0 ||
        data.inputs[0].numChannels <= 0 || data.outputs[0].numChannels <= 0 ||
        !data.inputs[0].channelBuffers32 || !data.outputs[0].channelBuffers32 ||
        !data.inputs[0].channelBuffers32[0] || !data.outputs[0].channelBuffers32[0]) {
        return Steinberg::kResultOk;
    }

    const int n = data.numSamples;
    ++procBlock_;
    bool contGap = false;  // the host skipped blocks since the last one
    if (data.processContext &&
        (data.processContext->state & Steinberg::Vst::ProcessContext::kContTimeValid) != 0) {
        const int64_t contTime = data.processContext->continousTimeSamples;
        if (hasLastContTime_ && contTime != expectedNextContTime_) {
            unrepFilled_ = 0;
            contGap = true;
        }
        expectedNextContTime_ = contTime + static_cast<int64_t>(n);
        hasLastContTime_ = true;
    }
    const float* inL = data.inputs[0].channelBuffers32[0];
    const float* inR = (data.inputs[0].numChannels > 1) ? data.inputs[0].channelBuffers32[1] : inL;
    float* outL = data.outputs[0].channelBuffers32[0];
    float* outR = (data.outputs[0].numChannels > 1) ? data.outputs[0].channelBuffers32[1] : outL;

    const int currentRole = role_.load(std::memory_order_relaxed);
    const int ch = channel_.load(std::memory_order_relaxed);
    auto& slot = hub.channel(ch);

    // Sidechain probe: (re)start or stop the fixed round schedule when the Remote Script changes the request.
    double sr = sampleRate_;
    bool isPlayingCtx = false;
    if (data.processContext) {
        if (data.processContext->sampleRate > 8000.0) sr = data.processContext->sampleRate;
        isPlayingCtx = (data.processContext->state & Steinberg::Vst::ProcessContext::kPlaying) != 0;
    }
    // A ping whose Start or End stopped running (device switched off) would mute every channel for good
    if (hub.isAnyPingInFlight()) {
        pingWaitSamples_ += n;
        if (pingWaitSamples_ > static_cast<int64_t>(sr * 15.0)) {
            hub.cancelPings();
            pingWaitSamples_ = 0;
        }
    } else {
        pingWaitSamples_ = 0;
    }
    const int probeRounds = probeRounds_.load(std::memory_order_relaxed);
    if (probeRounds != probeRoundsSeen_) {
        probeRoundsSeen_ = probeRounds;
        if (probeRounds > 0) {
            probe_.start(probeRounds, sr, manualLatency_.load(std::memory_order_relaxed));
        } else {
            probe_.stop();
        }
        lastDelayApplied_ = -1;  // re-lock (with fade) once the probe ends
    }
    if (mailbox_) mailbox_->playing.store(isPlayingCtx, std::memory_order_relaxed);

    const bool isChainStart = position_.load(std::memory_order_relaxed) == static_cast<int>(Position::ChainStart);
    if (probe_.active() && isChainStart && currentRole != static_cast<int>(Role::End)) {
        // Any Chain Start (also a passthrough one on a reverb track) feeds its chain the steady test noise.
        if (reportedPdc_.exchange(0, std::memory_order_relaxed) != 0) notifyLatencyChanged(0, isPlayingCtx);
        probe_.renderNoise(outL, outR, n);
        return Steinberg::kResultOk;
    }

    // -------------------------------------------------------------------------
    // ROLE: MASTER / TRUE A/B BYPASS (0-latency memcpy passthrough + 0 PDC)
    // -------------------------------------------------------------------------
    if (currentRole == static_cast<int>(Role::Master)) {
        if (reportedPdc_.exchange(0, std::memory_order_relaxed) != 0) notifyLatencyChanged(0, isPlayingCtx);
        if (!slot.hasEnd()) slot.unreportedLat.store(0, std::memory_order_relaxed);
        lastDelayApplied_ = -1; // Force clean delay-line re-lock when restored from A/B bypass
        tailGate_.reset();
        copyThrough(inL, outL, n);
        if (outR != outL) copyThrough(inR, outR, n);
        return Steinberg::kResultOk;
    }

    // -------------------------------------------------------------------------
    // ROLE: START (transparent passthrough + injects 512-smp MLS ping on request)
    // -------------------------------------------------------------------------
    if (currentRole == static_cast<int>(Role::Start)) {
        slot.startLatency.store(manualLatency_.load(std::memory_order_relaxed), std::memory_order_relaxed);
        if (reportedPdc_.exchange(0, std::memory_order_relaxed) != 0) notifyLatencyChanged(0, isPlayingCtx);

        if (!slot.pingRequested.load(std::memory_order_acquire)) {
            pingWake_ = 0;
        } else if (pingWake_ < static_cast<int>(kPingWakeSec * sr)) {
            // Live suspends effects while they are silent, and an LFO or a smoothed gain then glides to its place on
            // the ping's first samples. Wake the chain first with noise nobody hears (-90 dBFS).
            for (int i = 0; i < n; ++i) {
                wakeSeed_ = wakeSeed_ * 1664525u + 1013904223u;
                const float s = kPingWakeAmp * static_cast<float>(static_cast<int32_t>(wakeSeed_)) / 2147483648.0f;
                outL[i] = s;
                if (outR != outL) outR[i] = s;
            }
            pingWake_ += n;
            return Steinberg::kResultOk;
        } else {
            pingWake_ = 0;
            slot.pingRequested.store(false, std::memory_order_relaxed);
            slot.pingElapsed.store(0, std::memory_order_relaxed);
            slot.pingInFlight.store(true, std::memory_order_release);
            probeEmitter_.start();
            // Output clean silence + 512-sample broadband MLS burst so pre-Start tails never false-trigger End
            for (int i = 0; i < n; ++i) {
                const float s = probeEmitter_.next();
                outL[i] = s;
                if (outR != outL) outR[i] = s;
            }
            return Steinberg::kResultOk;
        }

        if (slot.pingInFlight.load(std::memory_order_acquire)) {
            if (probeEmitter_.active()) {
                for (int i = 0; i < n; ++i) {
                    const float s = probeEmitter_.next();
                    outL[i] = s;
                    if (outR != outL) outR[i] = s;
                }
            } else {
                clearOut(outL, outR, n);
            }
            return Steinberg::kResultOk;
        }

        copyThrough(inL, outL, n);
        if (outR != outL) copyThrough(inR, outR, n);
        return Steinberg::kResultOk;
    }

    // Host tempo / signature / sample rate for the optional closest-bar wrap
    double bpm = 120.0;
    int timeSigNum = 4;
    int timeSigDen = 4;
    bool isPlaying = false;
    if (data.processContext) {
        const auto& pc = *data.processContext;
        if ((pc.state & Steinberg::Vst::ProcessContext::kTempoValid) && pc.tempo > 0.0) bpm = pc.tempo;
        if ((pc.state & Steinberg::Vst::ProcessContext::kTimeSigValid) &&
            pc.timeSigNumerator > 0 && pc.timeSigDenominator > 0) {
            timeSigNum = pc.timeSigNumerator;
            timeSigDen = pc.timeSigDenominator;
        }
        isPlaying = (pc.state & Steinberg::Vst::ProcessContext::kPlaying) != 0;
    }

    const int align = directDelay_.load(std::memory_order_relaxed);
    const bool barWrap = mode_.load(std::memory_order_relaxed) == 1;
    const bool isSync = position_.load(std::memory_order_relaxed) == static_cast<int>(Position::SyncPoint);

    int delayToApply = 0;
    int pdcToReport = 0;
    const float* srcL = inL;  // what the delay line gets: the input, or the phase-aligned input
    const float* srcR = inR;
    bool muteOutput = false;
    bool bypassDelay = false;

    if (isSync) {
        // ---------------------------------------------------------------------
        // ROLE: END @ SYNC POINT (immediately before a sidechain / tempo-synced device)
        // Applies the exact Align Delay computed by the Remote Script so the device's main input
        // and its sidechain key arrive with identical accumulated latency (+ optional bar wrap so
        // tempo-synced duckers see a whole-bar song-position offset). Reports it all as latency.
        // ---------------------------------------------------------------------
        const int upstream = manualLatency_.load(std::memory_order_relaxed) +
                             preLatency_.load(std::memory_order_relaxed);
        delayToApply = align;
        if (barWrap) {
            delayToApply += computeClosestBarDelay(upstream + align, bpm, sr, timeSigNum, timeSigDen,
                                                   kMaxDelaySamples - align,
                                                   wrapBarsFromGrid(grid_.load(std::memory_order_relaxed)));
        }
        delayToApply = std::clamp(delayToApply, 0, kMaxDelaySamples);
        if (delayToApply > 0 && !delayLine_.isReady()) {
            delayLine_.requestAllocation();
            delayToApply = 0;
        }
        pdcToReport = delayToApply;
        // While this channel is being pinged, pass the impulse through untouched so the End
        // listener measures the raw Start->End chain (pads are added back by the Remote Script).
        bypassDelay = slot.pingRequested.load(std::memory_order_relaxed) ||
                      slot.pingInFlight.load(std::memory_order_acquire);
        measureAtSync(slot, inL, inR, n, sr);
        const int here = slot.hasStart() && syncManualAt_.load(std::memory_order_relaxed) ==
                                                manualLatency_.load(std::memory_order_relaxed)
                             ? std::max(0, syncMeasured_.load(std::memory_order_relaxed))
                             : 0;
        publishResult(data, here);
        if (here > 0 && !bypassDelay && probeRoundsSeen_ == 0 && n <= switchLine_.maxBlock()) {
            holdBack(inL, inR, n, here, contGap || (isPlaying && !wasPlaying_), srcL, srcR);
        }
    } else {
        // ---------------------------------------------------------------------
        // ROLE: END @ CHAIN END (measures ping if Start is present, applies key-side Align Delay)
        // ---------------------------------------------------------------------
        const bool inFlight = slot.pingInFlight.load(std::memory_order_acquire);
        int elapsed = inFlight ? slot.pingElapsed.load(std::memory_order_relaxed) : 0;
        const int declared = std::max(0, manualLatency_.load(std::memory_order_relaxed) -
                                             preLatency_.load(std::memory_order_relaxed));
        if (inFlight && elapsed == 0) ownMeasured_.store(-1, std::memory_order_relaxed);
        if (!inFlight || elapsed == 0) {
            pingArmAt_ = -1;  // a new ping (the Start rewinds pingElapsed)
            pingPick_.reset();
            longPing_.reset();
            longDone_ = false;
            if (pingCorr_) pingCorr_->reset(declared);
        }
        if (inFlight) {
            const int minExpected = std::max(0, declared - 128);
            const int pingTimeout = std::max(
                static_cast<int>(std::lround(2.0 * (sr > 8000.0 ? sr : 48000.0))),
                declared + kMaxLongUnreported + 4 * PingCorrelator::kFftN);  // (the last window and the wait after it)
            const int quietEnd = std::min(
                pingTimeout,
                declared + kMaxPingUnreported + PingCorrelator::kProbeLen + 128);
            bool done = false;
            auto finalizePing = [&]() {
                PingCorrelator::Result corr = longResult_;
                if (!longDone_) {
                    // (a match that is cut off by the end of the window may be wrong: the long search looks again)
                    corr = pingCorr_ ? pingCorr_->analyze(sr) : PingCorrelator::Result{};
                    const int normal = declared + kMaxPingUnreported;
                    if (pingCorr_ && (!corr.matchedProbe || corr.lagSamples > normal) && (pingArmAt_ < 0 || pingArmAt_ > normal)) {
                        longPing_.begin();
                        return;
                    }
                }
                if (corr.matchedProbe) {
                    matchCount_ = matchCount_ >= kMaxMatchCount ? 1 : matchCount_ + 1;
                    slot.pingConfidence.store(corr.confidence, std::memory_order_relaxed);
                    slot.pingDispersion.store(corr.dispersion, std::memory_order_relaxed);
                    slot.pingVarBands.store(corr.varBandMask, std::memory_order_relaxed);
                    slot.pingVarLoHz.store(corr.varLoHz, std::memory_order_relaxed);
                    slot.pingVarHiHz.store(corr.varHiHz, std::memory_order_relaxed);
                    // Always compensate the measured bulk lag even when frequency-dependent dispersion is
                    // present (VAR): the UI flags the lagging frequency range without leaving bulk PDC unfixed.
                    slot.measuredLatency.store(corr.lagSamples, std::memory_order_relaxed);
                    updatePhaseFir(corr, sr);
                    slot.manualAtPing.store(manualLatency_.load(std::memory_order_relaxed), std::memory_order_relaxed);
                    slot.preAtPing.store(preLatency_.load(std::memory_order_relaxed), std::memory_order_relaxed);
                } else if (pingArmAt_ >= 0 && !longDone_) {
                    // Fallback to impulse arrival picker (e.g. synthetic 1-sample spike)
                    slot.measuredLatency.store(pingPick_.pick(), std::memory_order_relaxed);
                    clearPhaseFir();
                    slot.manualAtPing.store(manualLatency_.load(std::memory_order_relaxed), std::memory_order_relaxed);
                    slot.preAtPing.store(preLatency_.load(std::memory_order_relaxed), std::memory_order_relaxed);
                    slot.pingConfidence.store(80, std::memory_order_relaxed);
                    slot.pingDispersion.store(0, std::memory_order_relaxed);
                    slot.pingVarBands.store(0, std::memory_order_relaxed);
                    slot.pingVarLoHz.store(0, std::memory_order_relaxed);
                    slot.pingVarHiHz.store(0, std::memory_order_relaxed);
                } else {
                    slot.pingConfidence.store(0, std::memory_order_relaxed);
                    slot.pingDispersion.store(0, std::memory_order_relaxed);
                    slot.pingVarBands.store(0, std::memory_order_relaxed);
                    slot.pingVarLoHz.store(0, std::memory_order_relaxed);
                    slot.pingVarHiHz.store(0, std::memory_order_relaxed);
                }
                ownMeasured_.store(slot.measuredLatency.load(std::memory_order_relaxed), std::memory_order_relaxed);
                ownManualAtPing_.store(slot.manualAtPing.load(std::memory_order_relaxed), std::memory_order_relaxed);
                ownPreAtPing_.store(slot.preAtPing.load(std::memory_order_relaxed), std::memory_order_relaxed);
                slot.measOwner.store(serial_, std::memory_order_release);
                slot.pingInFlight.store(false, std::memory_order_release);
                pingArmAt_ = -1;
                done = true;
            };
            for (int i = 0; i < n; ++i) {
                const float mono = 0.5f * (inL[i] + inR[i]);
                if (longDone_) {  // the result is in, and Sync Points in front have had their time too
                    if (elapsed >= longDoneAt_) {
                        finalizePing();
                        break;
                    }
                    ++elapsed;
                    continue;
                }
                if (pingCorr_) pingCorr_->push(elapsed, mono);
                if (longPing_.active()) {
                    if (longPing_.step(*pingCorr_, declared + kMaxLongUnreported, sr, longResult_)) {
                        longDone_ = true;
                        longDoneAt_ = elapsed + PingCorrelator::kHop + 64;
                    }
                    ++elapsed;
                    continue;
                }
                const float peak = std::max(std::fabs(inL[i]), std::fabs(inR[i]));
                if (pingArmAt_ < 0) {
                    // Before the chain's declared LOM latency only a strong spike (> 0.35) arms the ping.
                    const float thr = (elapsed < minExpected) ? 0.35f : 0.05f;
                    if (peak > thr) {
                        pingArmAt_ = elapsed;
                        pingPick_.reset();
                    }
                }
                if (pingArmAt_ >= 0) {
                    pingPick_.add(elapsed, elapsed < minExpected ? 0.5f * peak : peak);
                    // (later than the normal limit: the long search takes over in time, before the window is full)
                    const int searchEnd = pingArmAt_ > declared + kMaxPingUnreported ? quietEnd : std::min(
                        pingTimeout,
                        std::max(pingArmAt_ + PingCorrelator::kProbeLen + 128,
                                 declared + kMaxPingUnreported + PingCorrelator::kProbeLen + 128));
                    if (elapsed >= searchEnd) finalizePing();
                } else if (elapsed >= quietEnd) {
                    // Even if attenuated below PingPick's threshold, GCC-PHAT can lock onto -30 dB MLS bursts.
                    finalizePing();
                }
                if (done) break;
                ++elapsed;
                if (elapsed > pingTimeout) {
                    finalizePing();
                    break;
                }
            }
            if (!done) {
                slot.pingElapsed.store(elapsed, std::memory_order_relaxed);
            }
        }

        // Active latency: measured ping (+ pre-Start instrument latency) if Start is present & the ping
        // still matches the current LOM snapshot, else the LOM sum.
        int measured = -1, pingManual = -1, pingPre = -1;
        readMeasurement(slot, measured, pingManual, pingPre);
        const int manualLat = manualLatency_.load(std::memory_order_relaxed);
        const int preLat = preLatency_.load(std::memory_order_relaxed);
        const bool pingFresh = (pingManual < 0) || (pingManual == manualLat && pingPre == preLat);
        const int claimed = (measured + preLat) - manualLat;
        const int allowed = longLatency_.load(std::memory_order_relaxed);
        bool pingPlausible = claimed <= kMaxPingUnreported;
        if (!pingPlausible && allowed > 0 && claimed <= allowed + kLongTolerance) {
            // The user confirmed that this much is latency. It counts as soon as there is a buffer for it.
            pingPlausible = longHist_.isReady();
            if (!pingPlausible) longHist_.requestAllocation();
        }
        const int pingTotal = (slot.hasStart() && measured >= 0 && pingFresh && pingPlausible)
                                  ? std::min(kMaxManualLatency, measured + preLat)
                                  : -1;
        const int activeLat = (pingTotal > 0 || (pingTotal == 0 && manualLat == 0)) ? pingTotal : manualLat;
        slot.activeLatency.store(activeLat, std::memory_order_relaxed);

        // Phase alignment: a filter only fits the chain and sample rate it was measured on. Its delay counts as
        // chain latency everywhere: reported to Live, published to the Remote Script, used by the null residual.
        if (phasePublishPending_) {
            phasePublishPending_ = !phaseStore_.tryPublish(phaseFir_);
        } else if (phaseStore_.generation() != phaseGen_) {
            phaseStore_.tryRead(phaseFir_, phaseGen_);  // our own ping's, or one restored with the set
        }
        const bool phaseUsable = pingTotal >= 0 && phaseFir_.valid() && std::fabs(phaseFir_.sampleRate - sr) < 1.0 &&
                                 n <= phaseConv_.maxBlock();
        const bool phaseOn = phaseUsable && phaseFix_.load(std::memory_order_relaxed) != 0;
        const int phaseDelay = phaseOn ? phaseFir_.pre : 0;
        slot.phaseState.store(static_cast<int>(phaseOn ? PhaseState::Active
                                                       : (phaseUsable ? PhaseState::Available : phaseFail_)),
                              std::memory_order_relaxed);
        slot.phaseDelay.store(phaseUsable ? phaseFir_.pre : 0, std::memory_order_relaxed);
        // One that isn't used is published all the same: the Remote Script asks the user what it is (LONG).
        const bool unconfirmed = slot.hasStart() && measured >= 0 && pingFresh && !pingPlausible;
        const int publishedLat = std::min(kMaxManualLatency, unconfirmed ? measured + preLat : activeLat + phaseDelay);

        publishResult(data, publishedLat);

        // Unreported latency that Ableton's LOM didn't know about (measured ping minus LOM sum).
        // Reported (never applied) so Live's PDC compensates it like any well-behaved plug-in.
        const int unreportedLat = (pingTotal > manualLat) ? (pingTotal - manualLat) : 0;
        slot.unreportedLat.store(unreportedLat, std::memory_order_relaxed);

        const bool pinging = inFlight || hub.isAnyPingInFlight();
        const bool ringing = tailGate_.process(inL, inR, n, sr, pinging || probeRoundsSeen_ > 0, isPlaying);
        if (phaseOn != phaseWasOn_) {
            // The audio jumps in time: restart the pad too, or the step would come out of it (its delay) later
            delayLine_.reset();
            fadeGain_ = 0.0f;
        }
        if (phaseOn && !pinging && probeRoundsSeen_ == 0) {
            const bool gap = !phaseWasOn_ || lastPhaseBlock_ + 1 != procBlock_ || contGap;
            const bool started = isPlaying && !wasPlaying_;
            if (gap || started) {
                phaseConv_.reset(!started);
                unrepFilled_ = 0;
            }
            lastPhaseBlock_ = procBlock_;
            phaseConv_.process(phaseFir_, inL, inR, n);
            srcL = phaseConv_.outL();
            srcR = phaseConv_.outR();
        }
        phaseWasOn_ = phaseOn;
        const int heldAhead = phaseOn ? 0 : std::min(heldAhead_.load(std::memory_order_relaxed), unreportedLat);
        // An effect whose hidden latency was measured is switched off: hold the track back by what is missing, so
        // it stays where the reported (longest) latency puts it. Never more than that; Phase Fix fits one state only.
        if (unreportedLat > 0 && !phaseOn && !pinging && probeRoundsSeen_ == 0 && n <= switchLine_.maxBlock()) {
            holdBack(inL, inR, n, unreportedLat - heldAhead, contGap || (isPlaying && !wasPlaying_), srcL, srcR);
        }
        // Without the fix this track would arrive unreportedLat late, plus the time the correction takes
        // (what a Sync Point holds back would have come early instead, so that much is no lag)
        const int nullLag = unreportedLat + phaseDelay - heldAhead;
        const int nullWarmup = phaseOn ? std::max({nullLag, phaseFir_.taps, phaseFir_.pre + PhaseConvolver::kFadeLen}) : nullLag;

        // Same-pass live Null bus: keep the small input history warm whenever unreportedLat > 0, and
        // while Master's NULL button or its DIFF panel is engaged emit (out(t) - in(t - nullLag)) * mixGain into the
        // current callback's block accumulator — zero bypass, zero loop capture, LFO/synth safe.
        // A Chain End inside a rack chain only tells Live that chain's latency; it never writes to the NULL timeline.
        const bool insideRack = grid_.load(std::memory_order_relaxed) == kGridRackEnd;
        slot.inRack.store(insideRack, std::memory_order_relaxed);
        if (insideRack) unrepFilled_ = 0;
        const bool longHist = nullWarmup >= static_cast<int>(kUnrepHistSize);
        float* hist = longHist ? longHist_.data() : (unrepHist_.empty() ? nullptr : unrepHist_.data());
        const uint32_t histSize = longHist ? static_cast<uint32_t>(StereoDelayLine::kCapacity) : kUnrepHistSize;
        if (!insideRack && (unreportedLat > 0 || phaseOn) && hist != nullptr && probeRoundsSeen_ == 0 && !ringing) {
            if (lastHistBlock_ + 1 != procBlock_ || hist != histInUse_) unrepFilled_ = 0;  // a block skipped the history
            histInUse_ = hist;
            lastHistBlock_ = procBlock_;
            // Write on the null timeline (pdc_hub.h) at Master's next block start + i + nullDelay, and only
            // while Master Control keeps consuming (it advanced masterFreePos since our last block).
            const uint64_t masterPos = hub.masterFreePos();
            const bool masterAlive = masterPos != lastMasterPos_;
            lastMasterPos_ = masterPos;
            const float gLL = slot.mixGainL.load(std::memory_order_relaxed);
            const float gLR = slot.mixCrossLR.load(std::memory_order_relaxed);
            const float gRL = slot.mixCrossRL.load(std::memory_order_relaxed);
            const float gRR = slot.mixGainR.load(std::memory_order_relaxed);
            const bool hasDirectGain = (gLL > 0.0f || gLR > 0.0f || gRL > 0.0f || gRR > 0.0f);

            struct ActiveSend {
                int delay;
                float gLL, gLR, gRL, gRR;
            };
            std::array<ActiveSend, ChannelSlot::kMaxSendRoutes> activeSends{};
            int activeSendCount = 0;
            bool sendDelayChanged = false;
            for (int si = 0; si < ChannelSlot::kMaxSendRoutes; ++si) {
                const auto& srSlot = slot.sendRoutes_[static_cast<size_t>(si)];
                const float sLL = srSlot.gainL.load(std::memory_order_relaxed);
                const float sLR = srSlot.crossLR.load(std::memory_order_relaxed);
                const float sRL = srSlot.crossRL.load(std::memory_order_relaxed);
                const float sRR = srSlot.gainR.load(std::memory_order_relaxed);
                const bool sHas = (sLL > 0.0f || sLR > 0.0f || sRL > 0.0f || sRR > 0.0f);
                const int sDelay = std::clamp(srSlot.nullDelay.load(std::memory_order_relaxed), 0, PdcHub::kMaxNullDelay);
                if (sHas) {
                    activeSends[static_cast<size_t>(activeSendCount++)] = {sDelay, sLL, sLR, sRL, sRR};
                    if (lastSendDelays_[static_cast<size_t>(si)] >= 0 &&
                        sDelay != lastSendDelays_[static_cast<size_t>(si)]) {
                        sendDelayChanged = true;
                    }
                    lastSendDelays_[static_cast<size_t>(si)] = sDelay;
                } else {
                    lastSendDelays_[static_cast<size_t>(si)] = -1;
                }
            }

            const bool hasGain = hasDirectGain || (activeSendCount > 0);
            const int nullDelay = std::clamp(slot.nullDelay.load(std::memory_order_relaxed), 0, PdcHub::kMaxNullDelay);
            bool emitNull = hub.nullBusWanted() && hasGain;
            if (emitNull && !masterAlive) {
                // Master skipped a block (off, removed, or a split block): what we wrote last time won't be read
                // in order, so have Master clear the timeline first and write nothing until it runs again.
                hub.markNullStale();
                emitNull = false;
            }
            if (emitNull && n > PdcHub::kMaxNullBlock) {
                // Master only reads the first kMaxNullBlock frames of a block: leave nothing behind it
                hub.markNullStale();
                emitNull = false;
            }
            if (nullDelay != lastNullDelay_ || sendDelayChanged) {
                // (also while NULL / DIFF is off: they may come back before the old residuals have passed)
                if (lastNullDelay_ >= 0 || sendDelayChanged) {
                    // residuals already ahead on the timeline used the old delay
                    hub.markNullStale();
                    emitNull = false;
                }
                lastNullDelay_ = nullDelay;
            }
            const uint32_t mask = histSize - 1;
            for (int i = 0; i < n; ++i) {
                hist[2 * static_cast<size_t>(unrepWp_ & mask)] = inL[i];
                hist[2 * static_cast<size_t>(unrepWp_ & mask) + 1] = inR[i];
                // in(t - nullLag) must come from this unbroken run, not from before a gap (ping, probe)
                const bool histValid = unrepFilled_ >= static_cast<uint32_t>(nullWarmup);
                if (unrepFilled_ < histSize) ++unrepFilled_;
                if (emitNull && histValid && i < PdcHub::kMaxNullBlock) {
                    const size_t rp = 2 * static_cast<size_t>((unrepWp_ - static_cast<uint32_t>(nullLag)) & mask);
                    const float rawL = srcL[i] - hist[rp];
                    const float rawR = srcR[i] - hist[rp + 1];
                    if (hasDirectGain) {
                        const float dL = rawL * gLL + rawR * gLR;
                        const float dR = rawL * gRL + rawR * gRR;
                        hub.addLiveNullSample(masterPos + static_cast<uint64_t>(i) + static_cast<uint64_t>(nullDelay), dL, dR);
                    }
                    for (int si = 0; si < activeSendCount; ++si) {
                        const auto& s = activeSends[static_cast<size_t>(si)];
                        const float sL = rawL * s.gLL + rawR * s.gLR;
                        const float sR = rawL * s.gRL + rawR * s.gRR;
                        hub.addLiveNullSample(masterPos + static_cast<uint64_t>(i) + static_cast<uint64_t>(s.delay), sL, sR);
                    }
                }
                ++unrepWp_;
            }
        }

        delayToApply = align;
        if (barWrap) {
            delayToApply += computeClosestBarDelay(activeLat + phaseDelay + align, bpm, sr, timeSigNum, timeSigDen,
                                                   kMaxDelaySamples - align);
        }
        delayToApply = std::clamp(delayToApply, 0, kMaxDelaySamples);
        if (delayToApply > 0 && !delayLine_.isReady()) {
            delayLine_.requestAllocation();
            delayToApply = 0;
        }
        // The unreported part isn't buffered here, so the delay line's capacity doesn't limit it
        pdcToReport = std::max(0, delayToApply + unreportedLat + phaseDelay);
        // Do not output audio while ANY channel is pinging/calibrating, nor what that leaves ringing in the chain
        muteOutput = pinging || ringing;
    }

    if (reportedPdc_.exchange(pdcToReport, std::memory_order_relaxed) != pdcToReport) {
        notifyLatencyChanged(pdcToReport, isPlaying);
    }

    if (!isSync && probeRoundsSeen_ > 0) {
        // Chain End during a probe: burst in this listener's rounds, otherwise silence (also once the schedule
        // is over, until the Remote Script has read the result and ends the probe), and measure the input.
        if (probe_.active()) {
            probe_.processEnd(inL, inR, outL, outR, n, probeCode_.load(std::memory_order_relaxed));
        } else {
            clearOut(outL, outR, n);
        }
        delayLine_.reset();
        lastDelayApplied_ = -1;
        const int probeResult = probe_.result();
        if (data.outputParameterChanges && probeResult != lastPublishedProbe_) {
            Steinberg::int32 idx = 0;
            if (auto* outQ = data.outputParameterChanges->addParameterData(kParamProbeResult, idx)) {
                outQ->addPoint(0, static_cast<double>(probeResult) / static_cast<double>(kMaxProbeMask), idx);
                lastPublishedProbe_ = probeResult;
            }
        }
        return Steinberg::kResultOk;
    }

    // On transport start, O(1)-reset stale pre-stop audio WITHOUT muting Ableton's PDC pre-roll!
    if (isPlaying && !wasPlaying_) {
        delayLine_.reset();
        fadeGain_ = 1.0f;
    }
    wasPlaying_ = isPlaying;

    if (muteOutput) {
        clearOut(outL, outR, n);
        delayLine_.reset();
        lastDelayApplied_ = -1; // re-lock (with fade) once calibration ends
        return Steinberg::kResultOk;
    }
    if (bypassDelay) {
        copyThrough(inL, outL, n);
        if (outR != outL) copyThrough(inR, outR, n);
        lastDelayApplied_ = -1;
        return Steinberg::kResultOk;
    }

    processDelayed(srcL, srcR, outL, outR, n, delayToApply);
    return Steinberg::kResultOk;
}

Steinberg::tresult PLUGIN_API PdcFixerProcessor::getState(Steinberg::IBStream* state) {
    Steinberg::IBStreamer s(state, kLittleEndian);
    s.writeInt32u(kStateMagic);
    s.writeInt32u(kStateVersion);
    s.writeInt32(role_.load(std::memory_order_relaxed));
    s.writeInt32(channel_.load(std::memory_order_relaxed));
    s.writeInt32(mode_.load(std::memory_order_relaxed));
    s.writeInt32(grid_.load(std::memory_order_relaxed));
    s.writeInt32(manualLatency_.load(std::memory_order_relaxed));
    s.writeInt32(preLatency_.load(std::memory_order_relaxed));
    s.writeInt32(directDelay_.load(std::memory_order_relaxed));
    s.writeInt32(hasDirectDelay_.load(std::memory_order_relaxed) ? 1 : 0);
    // Chain End and Sync Point keep their ping result, if it still matches the chain
    int measured = -1, pingManual = -1, pingPre = -1;
    if (position_.load(std::memory_order_relaxed) == static_cast<int>(Position::ChainEnd)) {
        readMeasurement(PdcHub::instance().channel(channel_.load(std::memory_order_relaxed)), measured, pingManual,
                        pingPre);
        if (pingManual >= 0 && (pingManual != manualLatency_.load(std::memory_order_relaxed) ||
                                pingPre != preLatency_.load(std::memory_order_relaxed))) {
            measured = -1;
        }
    } else if (position_.load(std::memory_order_relaxed) == static_cast<int>(Position::SyncPoint) &&
               syncManualAt_.load(std::memory_order_relaxed) == manualLatency_.load(std::memory_order_relaxed)) {
        measured = syncMeasured_.load(std::memory_order_relaxed);
    }
    s.writeInt32(measured);
    s.writeInt32(position_.load(std::memory_order_relaxed));
    s.writeInt32(listenerId_.load(std::memory_order_relaxed));
    s.writeInt32(probeKey_.load(std::memory_order_relaxed));
    s.writeInt32(longLatency_.load(std::memory_order_relaxed));
    // The correction filter goes with the ping it came from, so a reopened set plays aligned without a new ping
    const bool phaseFix = phaseFix_.load(std::memory_order_relaxed) != 0;
    s.writeInt32(phaseFix ? 1 : 0);
    auto fir = std::make_unique<PhaseFir>();
    uint32_t gen = 0;
    if (phaseFix && measured >= 0) {
        while (!phaseStore_.tryRead(*fir, gen)) std::this_thread::yield();
    }
    const int taps = fir->valid() ? fir->taps : 0;
    s.writeInt32(taps);
    s.writeInt32(fir->pre);
    s.writeDouble(fir->sampleRate);
    for (int i = 0; i < taps; ++i) s.writeFloat(fir->h[static_cast<size_t>(i)]);
    return Steinberg::kResultOk;
}

Steinberg::tresult PLUGIN_API PdcFixerProcessor::setState(Steinberg::IBStream* state) {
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

    role_.store(std::clamp<int>(r, 0, 2), std::memory_order_relaxed);
    channel_.store(std::clamp<int>(ch, 1, kMaxChannels), std::memory_order_relaxed);
    mode_.store(m ? 1 : 0, std::memory_order_relaxed);
    grid_.store(std::clamp<int>(g, 0, 4), std::memory_order_relaxed);
    manualLatency_.store(std::clamp<int>(lat, 0, kMaxManualLatency), std::memory_order_relaxed);

    if (ver >= 2) {
        Steinberg::int32 pre = 0, dd = 0, hasDd = 0;
        if (s.readInt32(pre)) preLatency_.store(std::clamp<int>(pre, 0, kMaxManualLatency), std::memory_order_relaxed);
        if (s.readInt32(dd)) directDelay_.store(std::clamp<int>(dd, 0, kMaxDelaySamples), std::memory_order_relaxed);
        if (s.readInt32(hasDd)) hasDirectDelay_.store(hasDd != 0, std::memory_order_relaxed);
    } else {
        preLatency_.store(0, std::memory_order_relaxed);
    }
    Steinberg::int32 meas = -1;
    if (ver >= 3 && !s.readInt32(meas)) meas = -1;
    if (ver >= 4) {
        Steinberg::int32 pos = 0;
        if (s.readInt32(pos)) position_.store(std::clamp<int>(pos, 0, 2), std::memory_order_relaxed);
    } else {
        // Before v4 "Align Delay" was an unused M4L-era value: never apply a stale delay from old sets.
        directDelay_.store(0, std::memory_order_relaxed);
        hasDirectDelay_.store(false, std::memory_order_relaxed);
        position_.store(static_cast<int>(Position::ChainEnd), std::memory_order_relaxed);
    }
    if (ver >= 5) {
        Steinberg::int32 lid = 0, key = 0;
        if (s.readInt32(lid)) listenerId_.store(std::clamp<int>(lid, 0, kMaxListenerId), std::memory_order_relaxed);
        if (s.readInt32(key)) probeKey_.store(std::clamp<int>(key, 0, kMaxListenerId), std::memory_order_relaxed);
    } else {
        listenerId_.store(0, std::memory_order_relaxed);
        probeKey_.store(0, std::memory_order_relaxed);
    }

    Steinberg::int32 longLat = 0;
    if (ver >= 7 && !s.readInt32(longLat)) longLat = 0;
    auto fir = std::make_unique<PhaseFir>();
    Steinberg::int32 phaseFix = 0;
    if (ver >= 6 && s.readInt32(phaseFix)) {
        Steinberg::int32 taps = 0, pre = 0;
        double rate = 0.0;
        bool ok = s.readInt32(taps) && s.readInt32(pre) && s.readDouble(rate) && std::isfinite(rate) && taps > 0 &&
                  taps <= PhaseFir::kMaxTaps;
        for (int i = 0; ok && i < taps; ++i) {
            float v = 0.0f;
            ok = s.readFloat(v) && std::isfinite(v) && std::fabs(v) <= 4.0f;
            fir->h[static_cast<size_t>(i)] = v;
        }
        fir->taps = ok ? taps : 0;
        fir->pre = pre;
        fir->sampleRate = rate;
        if (!fir->valid()) fir->taps = 0;
    }
    longLatency_.store(std::clamp<int>(longLat, 0, kMaxLongUnreported), std::memory_order_relaxed);
    if (longLat > 0) longHist_.requestAllocation();
    phaseFix_.store(phaseFix ? 1 : 0, std::memory_order_relaxed);
    while (!phaseStore_.tryPublish(*fir)) std::this_thread::yield();

    // A restored ping is only valid for the latency it was measured against
    const bool keep = meas >= 0 && position_.load(std::memory_order_relaxed) == static_cast<int>(Position::ChainEnd);
    const int restored = keep ? std::clamp<int>(meas, 0, kMaxManualLatency) : -1;
    const int atManual = keep ? manualLatency_.load(std::memory_order_relaxed) : -1;
    const int atPre = keep ? preLatency_.load(std::memory_order_relaxed) : -1;
    ownMeasured_.store(restored, std::memory_order_relaxed);
    ownManualAtPing_.store(atManual, std::memory_order_relaxed);
    ownPreAtPing_.store(atPre, std::memory_order_relaxed);
    const bool sync = meas >= 0 && position_.load(std::memory_order_relaxed) == static_cast<int>(Position::SyncPoint);
    syncMeasured_.store(sync ? std::clamp<int>(meas, 0, kMaxManualLatency) : -1, std::memory_order_relaxed);
    syncManualAt_.store(sync ? manualLatency_.load(std::memory_order_relaxed) : -1, std::memory_order_relaxed);
    if (keep) {
        auto& slot = PdcHub::instance().channel(channel_.load(std::memory_order_relaxed));
        slot.measuredLatency.store(restored, std::memory_order_relaxed);
        slot.manualAtPing.store(atManual, std::memory_order_relaxed);
        slot.preAtPing.store(atPre, std::memory_order_relaxed);
        slot.measOwner.store(serial_, std::memory_order_release);
    }

    registerCurrentRole();
    return Steinberg::kResultOk;
}

} // namespace PdcFixer
