#pragma once

#include "core/pdc_ids.h"
#include "master/pdc_master_spectrum.h"
#include "public.sdk/source/vst/vstaudioeffect.h"

#include <array>
#include <atomic>
#include <memory>

namespace PdcFixer {

class PdcMasterProcessor : public Steinberg::Vst::AudioEffect {
public:
    PdcMasterProcessor();
    ~PdcMasterProcessor() override;

    static Steinberg::FUnknown* createInstance(void*) {
        return static_cast<Steinberg::Vst::IAudioProcessor*>(new PdcMasterProcessor());
    }

    Steinberg::tresult PLUGIN_API initialize(Steinberg::FUnknown* context) override;
    Steinberg::tresult PLUGIN_API setupProcessing(Steinberg::Vst::ProcessSetup& newSetup) override;
    Steinberg::tresult PLUGIN_API setActive(Steinberg::TBool state) override;
    Steinberg::tresult PLUGIN_API process(Steinberg::Vst::ProcessData& data) override;
    Steinberg::tresult PLUGIN_API setState(Steinberg::IBStream* state) override;
    Steinberg::tresult PLUGIN_API getState(Steinberg::IBStream* state) override;
    Steinberg::uint32 PLUGIN_API getLatencySamples() override { return 0; }

private:
    static constexpr int kBlockHistLen = 16;
    std::shared_ptr<MasterSpectrumRing> ring_;
    const uint32_t serial_;           // identity for PdcHub::ownsMaster()
    uint64_t seenMasterPos_ = 0;      // audio thread, while another Control owns the null timeline
    int64_t masterIdle_ = 0;
    double sampleRate_ = 48000.0;
    std::array<int, kBlockHistLen> recentBlocks_{};
    int recentBlockPos_ = 0;
    int recentBlockCount_ = 0;
    float nullFade_ = 0.0f;
    float lastNullL_ = 0.0f;  // last null sample, faded out (not dropped) when NULL turns off
    float lastNullR_ = 0.0f;
    std::atomic<int> mode_{0};
    std::atomic<int> includeStart_{1};
    std::atomic<int> bypass_{0};
    std::atomic<int> showDiff_{0};
    std::atomic<int> showOrig_{1};
    std::atomic<int> showFixed_{1};
    std::atomic<int> showDiffTrace_{1};
    std::atomic<int> meterMode_{0}; // 0=RMS, 1=True Peak, 2=LUFS
};

} // namespace PdcFixer
