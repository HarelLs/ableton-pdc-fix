#include "pdc_processor.h"

#include "base/source/fstreamer.h"
#include "pluginterfaces/vst/ivstparameterchanges.h"
#include "pluginterfaces/vst/ivstprocesscontext.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace PdcFixer {

namespace {
constexpr int kMaxPingTimeoutSamples = 96000; // ~2.0s @ 48 kHz so muted/broken chains never stall long
}

PdcFixerProcessor::PdcFixerProcessor() {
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
    return Steinberg::kResultOk;
}

Steinberg::tresult PLUGIN_API PdcFixerProcessor::terminate() {
    unregisterCurrentRole();
    return AudioEffect::terminate();
}

Steinberg::tresult PLUGIN_API PdcFixerProcessor::setupProcessing(Steinberg::Vst::ProcessSetup& newSetup) {
    if (newSetup.sampleRate > 0.0) sampleRate_ = newSetup.sampleRate;
    delayLine_.reset();
    lastDelayApplied_ = -1;
    settleSamplesRemaining_ = 0;
    wasPlaying_ = false;
    fadeGain_ = 1.0f;
    return AudioEffect::setupProcessing(newSetup);
}

Steinberg::uint32 PLUGIN_API PdcFixerProcessor::getLatencySamples() {
    return static_cast<Steinberg::uint32>(std::max(0, reportedPdc_.load(std::memory_order_relaxed)));
}

void PdcFixerProcessor::unregisterCurrentRole() {
    auto& hub = PdcHub::instance();
    if (registeredRole_ == static_cast<int>(Role::End) && registeredChannel_ >= 1) {
        auto& sl = hub.channel(registeredChannel_);
        if (sl.endCount.fetch_sub(1, std::memory_order_relaxed) <= 1) {
            sl.endCount.store(0, std::memory_order_relaxed);
            sl.activeLatency.store(0, std::memory_order_relaxed);
        }
    } else if (registeredRole_ == static_cast<int>(Role::Start) && registeredChannel_ >= 1) {
        auto& sl = hub.channel(registeredChannel_);
        if (sl.startCount.fetch_sub(1, std::memory_order_relaxed) <= 1) {
            sl.startCount.store(0, std::memory_order_relaxed);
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
    if (r == registeredRole_ && ch == registeredChannel_) return;

    unregisterCurrentRole();
    auto& hub = PdcHub::instance();
    if (r == static_cast<int>(Role::End)) {
        hub.channel(ch).endCount.fetch_add(1, std::memory_order_relaxed);
    } else if (r == static_cast<int>(Role::Start)) {
        hub.channel(ch).startCount.fetch_add(1, std::memory_order_relaxed);
    } else if (r == static_cast<int>(Role::Master)) {
        hub.masterCount.fetch_add(1, std::memory_order_relaxed);
    }
    registeredRole_ = r;
    registeredChannel_ = ch;
}

void PdcFixerProcessor::notifyLatencyChanged() {
    if (auto* msg = allocateMessage()) {
        msg->setMessageID("LatencyChanged");
        sendMessage(msg);
        msg->release();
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
                case kParamMode: {
                    const int m = (val >= 0.5) ? 1 : 0;
                    mode_.store(m, std::memory_order_relaxed);
                    if (role_.load(std::memory_order_relaxed) == static_cast<int>(Role::Master)) {
                        hub.globalMode.store(m, std::memory_order_relaxed);
                    }
                    break;
                }
                case kParamGrid: {
                    const int g = std::clamp(static_cast<int>(std::llround(val * 4.0)), 0, 4);
                    grid_.store(g, std::memory_order_relaxed);
                    if (role_.load(std::memory_order_relaxed) == static_cast<int>(Role::Master)) {
                        hub.globalGrid.store(g, std::memory_order_relaxed);
                    }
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

    if (data.numInputs == 0 || data.numOutputs == 0 || data.numSamples <= 0) {
        return Steinberg::kResultOk;
    }

    const int n = data.numSamples;
    const float* inL = data.inputs[0].channelBuffers32[0];
    const float* inR = (data.inputs[0].numChannels > 1) ? data.inputs[0].channelBuffers32[1] : inL;
    float* outL = data.outputs[0].channelBuffers32[0];
    float* outR = (data.outputs[0].numChannels > 1) ? data.outputs[0].channelBuffers32[1] : outL;

    const int currentRole = role_.load(std::memory_order_relaxed);
    const int ch = channel_.load(std::memory_order_relaxed);
    auto& slot = hub.channel(ch);

    // -------------------------------------------------------------------------
    // ROLE: MASTER / TRUE A/B BYPASS (0-latency memcpy passthrough + 0 PDC)
    // -------------------------------------------------------------------------
    if (currentRole == static_cast<int>(Role::Master)) {
        if (reportedPdc_.exchange(0, std::memory_order_relaxed) != 0) notifyLatencyChanged();
        lastDelayApplied_ = -1; // Force clean delay-line re-lock if restored from A/B bypass
        if (outL != inL) std::memcpy(outL, inL, static_cast<size_t>(n) * sizeof(float));
        if (outR != inR) std::memcpy(outR, inR, static_cast<size_t>(n) * sizeof(float));
        return Steinberg::kResultOk;
    }

    // -------------------------------------------------------------------------
    // ROLE: START (transparent passthrough + injects 1-sample ping on request)
    // -------------------------------------------------------------------------
    if (currentRole == static_cast<int>(Role::Start)) {
        if (reportedPdc_.exchange(0, std::memory_order_relaxed) != 0) notifyLatencyChanged();

        if (slot.pingRequested.exchange(false, std::memory_order_acquire)) {
            slot.pingElapsed.store(0, std::memory_order_relaxed);
            slot.pingInFlight.store(true, std::memory_order_release);
            // Output a 100% clean silence buffer + 1-sample impulse so pre-Start tails never false-trigger End
            std::memset(outL, 0, static_cast<size_t>(n) * sizeof(float));
            if (outR != outL) std::memset(outR, 0, static_cast<size_t>(n) * sizeof(float));
            outL[0] = 1.0f;
            if (outR != outL) outR[0] = 1.0f;
            return Steinberg::kResultOk;
        }

        if (slot.pingInFlight.load(std::memory_order_acquire)) {
            std::memset(outL, 0, static_cast<size_t>(n) * sizeof(float));
            if (outR != outL) std::memset(outR, 0, static_cast<size_t>(n) * sizeof(float));
            return Steinberg::kResultOk;
        }

        if (outL != inL) std::memcpy(outL, inL, static_cast<size_t>(n) * sizeof(float));
        if (outR != inR) std::memcpy(outR, inR, static_cast<size_t>(n) * sizeof(float));
        return Steinberg::kResultOk;
    }

    // -------------------------------------------------------------------------
    // ROLE: END (measures ping if Start is present + applies Closest-Bar / Align delay)
    // -------------------------------------------------------------------------
    const bool inFlight = slot.pingInFlight.load(std::memory_order_acquire);
    if (inFlight) {
        int elapsed = slot.pingElapsed.load(std::memory_order_relaxed);
        bool detected = false;
        for (int i = 0; i < n; ++i) {
            const float peak = std::max(std::fabs(inL[i]), std::fabs(inR[i]));
            if (peak > 0.15f) {
                slot.measuredLatency.store(elapsed, std::memory_order_relaxed);
                slot.pingInFlight.store(false, std::memory_order_release);
                detected = true;
                break;
            }
            ++elapsed;
            if (elapsed > kMaxPingTimeoutSamples) {
                slot.pingInFlight.store(false, std::memory_order_release);
                break;
            }
        }
        if (!detected) {
            slot.pingElapsed.store(elapsed, std::memory_order_relaxed);
        }
    }

    // Choose active latency: measured ping (+ pre-Start instrument latency) if Start is present & pinged, else manual
    const int measured = slot.measuredLatency.load(std::memory_order_relaxed);
    const int manualLat = manualLatency_.load(std::memory_order_relaxed);
    const int pingTotal = (slot.hasStart() && measured >= 0)
                              ? std::min(kMaxManualLatency, measured + preLatency_.load(std::memory_order_relaxed))
                              : -1;
    const int activeLat = (pingTotal > 0 || (pingTotal == 0 && manualLat == 0))
                              ? pingTotal
                              : manualLat;
    slot.activeLatency.store(activeLat, std::memory_order_relaxed);

    // Publish active/measured latency back to host/M4L LOM via read-only parameter
    if (data.outputParameterChanges && activeLat != lastReportedMeasured_) {
        Steinberg::int32 idx = 0;
        if (auto* outQ = data.outputParameterChanges->addParameterData(kParamMeasuredLatency, idx)) {
            const double norm = std::clamp(
                static_cast<double>(activeLat) / static_cast<double>(kMaxManualLatency), 0.0, 1.0);
            outQ->addPoint(0, norm, idx);
            lastReportedMeasured_ = activeLat;
        }
    }

    // When driven by M4L Master Companion (hasDirectDelay_), always obey per-instance mode_
    // so transient Role::Master during A/B bypass never overrides Align Tracks.
    const bool useMasterHub = (!hasDirectDelay_.load(std::memory_order_relaxed)) && hub.hasMaster();
    const int effMode = useMasterHub ? hub.globalMode.load(std::memory_order_relaxed)
                                     : mode_.load(std::memory_order_relaxed);

    // Unreported latency that Ableton's LOM didn't know about (measured ping minus LOM sum)
    const int unreportedLat = (pingTotal > manualLat) ? (pingTotal - manualLat) : 0;

    int delayToApply = 0;
    int pdcToReport = 0;

    if (effMode == 0) {
        // Mode 0: Playhead Sync (Instant, ZERO extra audio delay!)
        // Reports only the missing/unreported latency to Ableton Live so Live pre-reads
        // this track and locks audio directly onto the visual playhead with zero wait before Play.
        delayToApply = 0;
        pdcToReport = std::clamp(unreportedLat, 0, kMaxDelaySamples);
    } else {
        // Mode 1: Grid (Auto Bar) — wraps track latency to the closest whole bar AND reports
        // (delayToApply + unreportedLat) to Ableton Live so audio stays locked to the playhead.
        double bpm = 120.0;
        double sr = sampleRate_;
        int timeSigNum = 4;
        int timeSigDen = 4;
        if (data.processContext) {
            if ((data.processContext->state & Steinberg::Vst::ProcessContext::kTempoValid) &&
                data.processContext->tempo > 0.0) {
                bpm = data.processContext->tempo;
            }
            if ((data.processContext->state & Steinberg::Vst::ProcessContext::kTimeSigValid) &&
                data.processContext->timeSigNumerator > 0 &&
                data.processContext->timeSigDenominator > 0) {
                timeSigNum = data.processContext->timeSigNumerator;
                timeSigDen = data.processContext->timeSigDenominator;
            }
            if (data.processContext->sampleRate > 0.0) sr = data.processContext->sampleRate;
        }
        delayToApply = computeClosestBarDelay(activeLat, bpm, sr, timeSigNum, timeSigDen, kMaxDelaySamples);
        pdcToReport = std::clamp(delayToApply + unreportedLat, 0, kMaxDelaySamples);
    }

    if (reportedPdc_.exchange(pdcToReport, std::memory_order_relaxed) != pdcToReport) {
        notifyLatencyChanged();
    }

    // On transport start, O(1)-reset stale pre-stop audio WITHOUT muting Ableton's PDC pre-roll!
    const bool isPlaying = (data.processContext != nullptr) &&
                           ((data.processContext->state & Steinberg::Vst::ProcessContext::kPlaying) != 0);
    if (isPlaying && !wasPlaying_) {
        delayLine_.reset();
        settleSamplesRemaining_ = 0;
        fadeGain_ = 1.0f;
    }
    wasPlaying_ = isPlaying;

    if (delayToApply != lastDelayApplied_) {
        delayLine_.reset();
        lastDelayApplied_ = delayToApply;
        settleSamplesRemaining_ = 0;
        fadeGain_ = (delayToApply > 0) ? 0.0f : 1.0f;
    }

    // Do not output audio while ANY channel is pinging/calibrating
    if (inFlight || hub.isAnyPingInFlight()) {
        fadeGain_ = 0.0f;
        std::memset(outL, 0, static_cast<size_t>(n) * sizeof(float));
        std::memset(outR, 0, static_cast<size_t>(n) * sizeof(float));
        return Steinberg::kResultOk;
    }

    // Ultra-fast block memcpy path for 0-delay tracks (zero per-sample overhead)
    if (delayToApply <= 0 && settleSamplesRemaining_ <= 0 && fadeGain_ >= 1.0f) {
        if (outL != inL) std::memcpy(outL, inL, static_cast<size_t>(n) * sizeof(float));
        if (outR != inR) std::memcpy(outR, inR, static_cast<size_t>(n) * sizeof(float));
        return Steinberg::kResultOk;
    }

    constexpr float kFadeStep = 1.0f / 64.0f;
    for (int i = 0; i < n; ++i) {
        float yL = 0.0f;
        float yR = 0.0f;
        delayLine_.processSample(inL[i], inR[i], delayToApply, yL, yR);
        if (settleSamplesRemaining_ > 0) {
            --settleSamplesRemaining_;
            outL[i] = 0.0f;
            outR[i] = 0.0f;
            fadeGain_ = 0.0f;
        } else {
            if (fadeGain_ < 1.0f) {
                fadeGain_ = std::min(1.0f, fadeGain_ + kFadeStep);
            }
            outL[i] = yL * fadeGain_;
            outR[i] = yR * fadeGain_;
        }
    }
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
    const int ch = channel_.load(std::memory_order_relaxed);
    s.writeInt32(PdcHub::instance().channel(ch).measuredLatency.load(std::memory_order_relaxed));
    return Steinberg::kResultOk;
}

Steinberg::tresult PLUGIN_API PdcFixerProcessor::setState(Steinberg::IBStream* state) {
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
    }
    if (ver >= 3) {
        Steinberg::int32 meas = -1;
        if (s.readInt32(meas) && meas >= 0) {
            const int chClamped = channel_.load(std::memory_order_relaxed);
            PdcHub::instance().channel(chClamped).measuredLatency.store(
                std::clamp<int>(meas, 0, kMaxManualLatency), std::memory_order_relaxed);
        }
    }

    registerCurrentRole();
    return Steinberg::kResultOk;
}

} // namespace PdcFixer
