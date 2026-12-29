#pragma once

#include "core/delay_line.h"
#include "core/pdc_hub.h"
#include "core/pdc_ids.h"
#include "core/phase_align.h"
#include "core/switch_delay.h"
#include "core/ping_correlator.h"
#include "core/sidechain_probe.h"
#include "core/long_ping.h"
#include "core/ping_pick.h"
#include "core/tail_gate.h"
#include "public.sdk/source/vst/vstaudioeffect.h"

#include <atomic>
#include <memory>
#include <vector>

namespace PdcFixer {

class PdcFixerProcessor : public Steinberg::Vst::AudioEffect {
public:
    PdcFixerProcessor();
    ~PdcFixerProcessor() override;

    static Steinberg::FUnknown* createInstance(void*) {
        return static_cast<Steinberg::Vst::IAudioProcessor*>(new PdcFixerProcessor());
    }

    Steinberg::tresult PLUGIN_API initialize(Steinberg::FUnknown* context) override;
    Steinberg::tresult PLUGIN_API terminate() override;
    Steinberg::tresult PLUGIN_API setupProcessing(Steinberg::Vst::ProcessSetup& newSetup) override;
    Steinberg::tresult PLUGIN_API setActive(Steinberg::TBool state) override;
    Steinberg::tresult PLUGIN_API setProcessing(Steinberg::TBool state) override;
    Steinberg::tresult PLUGIN_API process(Steinberg::Vst::ProcessData& data) override;
    Steinberg::tresult PLUGIN_API setState(Steinberg::IBStream* state) override;
    Steinberg::tresult PLUGIN_API getState(Steinberg::IBStream* state) override;
    Steinberg::uint32 PLUGIN_API getLatencySamples() override;
    Steinberg::tresult PLUGIN_API connect(Steinberg::Vst::IConnectionPoint* other) override;

    // Test hook: true once process() reported a latency change the controller has not consumed yet.
    bool latencyChangePending() const { return mailbox_ && mailbox_->dirty.load(std::memory_order_acquire); }
    int syncMeasured() const { return syncMeasured_.load(std::memory_order_relaxed); }
    int matchCount() const { return matchCount_; }  // for tests: pings that found a match

private:
    void unregisterCurrentRole();
    void registerCurrentRole();
    void notifyLatencyChanged(int newLatency, bool isPlaying);
    void processDelayed(const float* inL, const float* inR, float* outL, float* outR, int n, int delay);

    std::atomic<int> role_{0};          // 0=End, 1=Start, 2=Master (true A/B bypass)
    std::atomic<int> channel_{1};       // 1..128
    std::atomic<int> mode_{0};          // 0=no bar wrap, 1=plug-in-side closest-bar wrap (legacy / Sync Points)
    std::atomic<int> grid_{2};          // Kept for state compatibility
    std::atomic<int> manualLatency_{0}; // samples: LOM latency of the devices before this listener
    std::atomic<int> preLatency_{0};    // End: pre-Start LOM latency; Sync Point: upstream offset for bar wrap
    std::atomic<int> directDelay_{0};   // exact Align Delay (samples) computed by the Remote Script
    std::atomic<bool> hasDirectDelay_{false};
    std::atomic<int> position_{0};      // Position (ChainEnd / ChainStart / SyncPoint)
    std::atomic<int> reportedPdc_{0};   // latency reported to DAW via getLatencySamples()
    std::atomic<int> probeRounds_{0};   // sidechain probe: rounds requested by the Remote Script (0 = idle)
    std::atomic<int> probeCode_{0};     // Chain End: bit r = send a burst in round r
    std::atomic<int> listenerId_{0};    // stable ID assigned by the Remote Script (persisted)
    std::atomic<int> probeKey_{0};      // Sync Point: Listener ID of its key track's Chain End (persisted)
    std::atomic<int> phaseFix_{0};      // Chain End: align every frequency of a VAR track (persisted)
    std::atomic<int> switchDelay_{0};   // hidden latency missing while an effect is off (samples)
    std::atomic<int> longLatency_{0};   // Chain End: hidden latency above the normal limit the user allowed (persisted)
    std::atomic<int> heldAhead_{0};     // Chain End: what the Sync Points in front already make up for

    // This Chain End's own copy of its last ping (see ChannelSlot::measOwner)
    const uint32_t serial_;
    std::atomic<int> ownMeasured_{-1};
    std::atomic<int> ownManualAtPing_{-1};
    std::atomic<int> ownPreAtPing_{-1};
    void readMeasurement(const ChannelSlot& slot, int& measured, int& manualAt, int& preAt) const;

    // Sync Point: samples from the Chain Start to here in the last ping, and the Manual Latency it was measured at
    // (persisted), so hidden latency in front of a sidechain or tempo-synced device counts there
    std::atomic<int> syncMeasured_{-1};
    std::atomic<int> syncManualAt_{-1};
    bool syncDone_ = false;             // audio thread: this ping is measured
    void measureAtSync(const ChannelSlot& slot, const float* inL, const float* inR, int n, double sr);
    void publishResult(Steinberg::Vst::ProcessData& data, int latency);
    // Holds the audio back by up to 'most' samples while an effect in front is off; srcL / srcR get the result
    void holdBack(const float* inL, const float* inR, int n, int most, bool restart, const float*& srcL, const float*& srcR);

    int64_t pingWaitSamples_ = 0;       // how long some ping has been pending

    std::atomic_flag regBusy_ = ATOMIC_FLAG_INIT;  // setState (UI thread) vs process (audio thread)
    void unregisterRoleLocked();
    int registeredRole_ = -1;
    int registeredChannel_ = -1;
    int lastReportedMeasured_ = -1;
    int lastDelayApplied_ = -1;
    bool wasPlaying_ = false;
    float fadeGain_ = 1.0f;
    double sampleRate_ = 48000.0;
    StereoDelayLine delayLine_;
    // Preallocated (setupProcessing, non-RT) circular input history for same-pass live nulling
    // of unreported latency: Chain End emits (in(t) - in(t - unreportedLat)) * mixGain into PdcHub.
    // Interleaved. A track with an allowed Long Latency uses longHist_, which the background service allocates.
    static constexpr uint32_t kUnrepHistSize = 4096; // power of 2 > kMaxPingUnreported (2048)
    std::vector<float> unrepHist_;
    StereoDelayLine longHist_;
    StereoDelayLine longSwitch_;        // the same for switchLine_
    const float* histInUse_ = nullptr;
    uint32_t unrepWp_ = 0;
    uint32_t unrepFilled_ = 0;          // contiguous history samples (a gap would read stale audio)
    uint64_t procBlock_ = 0;            // audio blocks processed (detects history gaps from any early return)
    uint64_t lastHistBlock_ = 0;        // procBlock_ of the last block that wrote the history
    bool hasLastContTime_ = false;      // P0-5: detects host-skipped blocks via continousTimeSamples
    int64_t expectedNextContTime_ = 0;
    uint64_t lastMasterPos_ = 0;        // Master's masterFreePos at this track's previous block
    int lastNullDelay_ = -1;            // nullDelay used for the residuals already on the null timeline
    std::array<int, ChannelSlot::kMaxSendRoutes> lastSendDelays_{{-1, -1, -1, -1}};
    bool versionPublished_ = false;     // audio thread: Listener Version sent to the host
    PingPick pingPick_;                 // audio thread only: fallback impulse picker (ping_pick.h)
    static constexpr double kPingWakeSec = 0.05;
    static constexpr float kPingWakeAmp = 3e-5f;
    int pingWake_ = 0;                // audio thread only: samples of wake-up noise sent before the requested ping
    uint32_t wakeSeed_ = 1;
    PingCorrelator::ProbeEmitter probeEmitter_; // audio thread only: O(1) MLS burst transmitter for Chain Start
    LongPing longPing_;                 // audio thread only: a ping that found nothing within the normal limit goes on
    bool longDone_ = false;             // ... and is over, but Sync Points in front may still need a moment
    int longDoneAt_ = 0;
    PingCorrelator::Result longResult_{};
    std::unique_ptr<PingCorrelator> pingCorr_;  // preallocated in initialize() (non-RT): zero-alloc GCC-PHAT
    // Phase alignment (phase_align.h). phaseFir_ is the audio thread's copy of what phaseStore_ holds.
    void updatePhaseFir(const PingCorrelator::Result& corr, double sr);
    void clearPhaseFir();
    PhaseFirStore phaseStore_;
    uint32_t phaseGen_ = 0;
    PhaseFir phaseFir_;
    PhaseFir lastDesign_;               // the previous ping's filter: two pings must agree (see PhaseState::Moving)
    PhaseFir newDesign_;
    bool phasePublishPending_ = false;
    PhaseState phaseFail_ = PhaseState::None;
    PhaseConvolver phaseConv_;
    static_assert(SwitchDelay::kSize > kMaxPingUnreported);
    static_assert(StereoDelayLine::kCapacity > static_cast<size_t>(kMaxLongUnreported) + PhaseFir::kMaxTaps);
    SwitchDelay switchLine_;
    uint64_t lastSwitchBlock_ = 0;
    int matchCount_ = 0;
    int lastPublishedMatch_ = -1;
    bool phaseWasOn_ = false;
    uint64_t lastPhaseBlock_ = 0;       // procBlock_ of the last block the convolver ran in
    int pingArmAt_ = -1;                // elapsed sample the current ping armed at, -1 = not armed
    SidechainProbe probe_;              // audio thread only
    TailGate tailGate_;                 // audio thread only: silent until what a measurement left behind has rung out
    int probeRoundsSeen_ = 0;
    int lastPublishedProbe_ = -1;
    std::shared_ptr<LatencyMailbox> mailbox_;
    int64_t mailboxToken_ = 0;
};

} // namespace PdcFixer
