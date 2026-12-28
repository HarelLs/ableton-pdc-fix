#pragma once

#include "delay_line.h"
#include "pdc_hub.h"
#include "pdc_ids.h"
#include "public.sdk/source/vst/vstaudioeffect.h"

#include <atomic>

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
    Steinberg::tresult PLUGIN_API process(Steinberg::Vst::ProcessData& data) override;
    Steinberg::tresult PLUGIN_API setState(Steinberg::IBStream* state) override;
    Steinberg::tresult PLUGIN_API getState(Steinberg::IBStream* state) override;
    Steinberg::uint32 PLUGIN_API getLatencySamples() override;

private:
    void unregisterCurrentRole();
    void registerCurrentRole();
    void notifyLatencyChanged();

    std::atomic<int> role_{0};          // 0=End, 1=Start, 2=Master
    std::atomic<int> channel_{1};       // 1..128
    std::atomic<int> mode_{0};          // 0=GridSync (Auto Closest Bar), 1=AlignTracks
    std::atomic<int> grid_{2};          // Kept for state compatibility
    std::atomic<int> manualLatency_{0}; // samples
    std::atomic<int> preLatency_{0};    // pre-Start (Instrument) LOM latency offset
    std::atomic<int> directDelay_{0};   // Exact Align Tracks delay pushed by Master Companion
    std::atomic<bool> hasDirectDelay_{false};
    std::atomic<int> reportedPdc_{0};   // latency reported to DAW via getLatencySamples()

    int registeredRole_ = -1;
    int registeredChannel_ = -1;
    int lastReportedMeasured_ = -1;
    int lastDelayApplied_ = -1;
    int settleSamplesRemaining_ = 0;
    bool wasPlaying_ = false;
    float fadeGain_ = 0.0f;
    double sampleRate_ = 48000.0;
    StereoDelayLine delayLine_{kMaxDelaySamples};
};

} // namespace PdcFixer
