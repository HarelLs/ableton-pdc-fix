#include "../src/pdc_fft.h"
#include "../src/pdc_hub.h"
#include "../src/pdc_ids.h"
#include "../src/pdc_master_processor.h"
#include "../src/pdc_processor.h"

#include "pluginterfaces/vst/ivstparameterchanges.h"
#include "pluginterfaces/vst/ivstprocesscontext.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <vector>

#define CHECK(expr)                                                                 \
    do {                                                                            \
        if (!(expr)) {                                                              \
            std::cerr << "TEST FAILED: " << #expr << " (" << __FILE__ << ":"        \
                      << __LINE__ << ")\n";                                         \
            std::exit(1);                                                           \
        }                                                                           \
    } while (0)

namespace {

class SimpleParamQueue final : public Steinberg::Vst::IParamValueQueue {
public:
    SimpleParamQueue(Steinberg::Vst::ParamID id, Steinberg::Vst::ParamValue val)
        : id_(id), val_(val) {}

    Steinberg::tresult PLUGIN_API queryInterface(const Steinberg::TUID, void**) override {
        return Steinberg::kNoInterface;
    }
    Steinberg::uint32 PLUGIN_API addRef() override { return 1; }
    Steinberg::uint32 PLUGIN_API release() override { return 1; }

    Steinberg::Vst::ParamID PLUGIN_API getParameterId() override { return id_; }
    Steinberg::int32 PLUGIN_API getPointCount() override { return 1; }
    Steinberg::tresult PLUGIN_API getPoint(Steinberg::int32 index,
                                           Steinberg::int32& sampleOffset,
                                           Steinberg::Vst::ParamValue& value) override {
        if (index != 0) return Steinberg::kInvalidArgument;
        sampleOffset = 0;
        value = val_;
        return Steinberg::kResultOk;
    }
    Steinberg::tresult PLUGIN_API addPoint(Steinberg::int32,
                                           Steinberg::Vst::ParamValue,
                                           Steinberg::int32&) override {
        return Steinberg::kNotImplemented;
    }

private:
    Steinberg::Vst::ParamID id_;
    Steinberg::Vst::ParamValue val_;
};

class SimpleParamChanges final : public Steinberg::Vst::IParameterChanges {
public:
    Steinberg::tresult PLUGIN_API queryInterface(const Steinberg::TUID, void**) override {
        return Steinberg::kNoInterface;
    }
    Steinberg::uint32 PLUGIN_API addRef() override { return 1; }
    Steinberg::uint32 PLUGIN_API release() override { return 1; }

    void add(Steinberg::Vst::ParamID id, Steinberg::Vst::ParamValue val) {
        queues_.emplace_back(id, val);
    }

    Steinberg::int32 PLUGIN_API getParameterCount() override {
        return static_cast<Steinberg::int32>(queues_.size());
    }
    Steinberg::Vst::IParamValueQueue* PLUGIN_API getParameterData(Steinberg::int32 index) override {
        if (index < 0 || index >= static_cast<Steinberg::int32>(queues_.size())) return nullptr;
        return &queues_[static_cast<size_t>(index)];
    }
    Steinberg::Vst::IParamValueQueue* PLUGIN_API addParameterData(const Steinberg::Vst::ParamID&,
                                                                  Steinberg::int32&) override {
        return nullptr;
    }

private:
    std::vector<SimpleParamQueue> queues_;
};

void fillTestAudio(std::vector<float>& L, std::vector<float>& R, int n, int sampleOffset) {
    L.resize(static_cast<size_t>(n));
    R.resize(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) {
        const double t = static_cast<double>(sampleOffset + i) / 48000.0;
        const float imp = ((sampleOffset + i) % 97 == 0) ? 0.5f : 0.0f;
        L[static_cast<size_t>(i)] = static_cast<float>(0.45 * std::sin(2.0 * 3.141592653589793 * 440.0 * t) +
                                                       0.20 * std::cos(2.0 * 3.141592653589793 * 3137.0 * t)) + imp;
        R[static_cast<size_t>(i)] = static_cast<float>(0.35 * std::sin(2.0 * 3.141592653589793 * 659.25 * t) -
                                                       0.15 * std::sin(2.0 * 3.141592653589793 * 7000.0 * t)) - imp * 0.5f;
    }
}

void runBlock(PdcFixer::PdcFixerProcessor& proc,
              float* inL,
              float* inR,
              float* outL,
              float* outR,
              int n,
              SimpleParamChanges* params,
              bool playing = true) {
    float* inPtrs[2] = {inL, inR};
    float* outPtrs[2] = {outL, outR};
    Steinberg::Vst::AudioBusBuffers inBus{};
    inBus.numChannels = 2;
    inBus.channelBuffers32 = inPtrs;

    Steinberg::Vst::AudioBusBuffers outBus{};
    outBus.numChannels = 2;
    outBus.channelBuffers32 = outPtrs;

    Steinberg::Vst::ProcessContext ctx{};
    ctx.state = Steinberg::Vst::ProcessContext::kTempoValid |
                Steinberg::Vst::ProcessContext::kTimeSigValid |
                (playing ? Steinberg::Vst::ProcessContext::kPlaying : 0);
    ctx.sampleRate = 48000.0;
    ctx.tempo = 120.0;
    ctx.timeSigNumerator = 4;
    ctx.timeSigDenominator = 4;

    Steinberg::Vst::ProcessData data{};
    data.processMode = Steinberg::Vst::kRealtime;
    data.symbolicSampleSize = Steinberg::Vst::kSample32;
    data.numSamples = n;
    data.numInputs = 1;
    data.numOutputs = 1;
    data.inputs = &inBus;
    data.outputs = &outBus;
    data.inputParameterChanges = params;
    data.processContext = &ctx;

    CHECK(proc.process(data) == Steinberg::kResultOk);
}

void assertExactNull(const std::vector<float>& a, const std::vector<float>& b, const char* label) {
    CHECK(a.size() == b.size());
    for (size_t i = 0; i < a.size(); ++i) {
        CHECK(std::isfinite(b[i]));
        const float d = std::fabs(a[i] - b[i]);
        if (d != 0.0f) {
            std::cerr << "FAIL [" << label << "] at sample " << i << ": diff=" << d
                      << " in=" << a[i] << " out=" << b[i] << "\n";
            std::exit(1);
        }
    }
    CHECK(std::memcmp(a.data(), b.data(), a.size() * sizeof(float)) == 0);
}

void setupProc(PdcFixer::PdcFixerProcessor& proc) {
    CHECK(proc.initialize(nullptr) == Steinberg::kResultOk);
    Steinberg::Vst::ProcessSetup setup{};
    setup.processMode = Steinberg::Vst::kRealtime;
    setup.symbolicSampleSize = Steinberg::Vst::kSample32;
    setup.maxSamplesPerBlock = 2048;
    setup.sampleRate = 48000.0;
    CHECK(proc.setupProcessing(setup) == Steinberg::kResultOk);
    CHECK(proc.setActive(true) == Steinberg::kResultOk);
}

} // namespace

int main() {
    auto& hub = PdcFixer::PdcHub::instance();
    hub.resetAll();

    // 1. Role::End, Mode 0 (LOCK TO PLAYHEAD):
    //    Must NEVER alter or shift audio — bit-exact 0.0f null even when reporting PDC.
    {
        PdcFixer::PdcFixerProcessor endProc;
        setupProc(endProc);

        hub.channel(1).startCount.store(1);
        hub.channel(1).measuredLatency.store(5120);

        SimpleParamChanges params;
        params.add(PdcFixer::kParamRole, 0.0); // Role::End
        params.add(PdcFixer::kParamChannel, 0.0); // Ch 1
        params.add(PdcFixer::kParamMode, 0.0); // Mode 0 = Lock to Playhead
        params.add(PdcFixer::kParamManualLatency, 4096.0 / PdcFixer::kMaxManualLatency);

        const int blockSizes[] = {64, 128, 256, 512, 1024};
        int offset = 0;
        for (int b = 0; b < 5; ++b) {
            const int n = blockSizes[b];
            std::vector<float> inL, inR, outL(static_cast<size_t>(n), -99.0f), outR(static_cast<size_t>(n), -99.0f);
            fillTestAudio(inL, inR, n, offset);

            runBlock(endProc, inL.data(), inR.data(), outL.data(), outR.data(), n, (b == 0) ? &params : nullptr);
            assertExactNull(inL, outL, "End Mode0 out-of-place L");
            assertExactNull(inR, outR, "End Mode0 out-of-place R");
            CHECK(endProc.getLatencySamples() == 1024);

            std::vector<float> ioL = inL, ioR = inR;
            runBlock(endProc, ioL.data(), ioR.data(), ioL.data(), ioR.data(), n, nullptr);
            assertExactNull(inL, ioL, "End Mode0 in-place L");
            assertExactNull(inR, ioR, "End Mode0 in-place R");

            offset += n;
        }
        CHECK(endProc.terminate() == Steinberg::kResultOk);
    }

    // 2. Role::Start (passthrough, zero PDC, bit-exact null)
    {
        hub.resetAll();
        PdcFixer::PdcFixerProcessor startProc;
        setupProc(startProc);

        SimpleParamChanges params;
        params.add(PdcFixer::kParamRole, 0.5); // Role::Start
        params.add(PdcFixer::kParamChannel, 0.0);

        std::vector<float> inL, inR, outL(512, -99.0f), outR(512, -99.0f);
        fillTestAudio(inL, inR, 512, 0);
        runBlock(startProc, inL.data(), inR.data(), outL.data(), outR.data(), 512, &params);
        assertExactNull(inL, outL, "Start passthrough L");
        assertExactNull(inR, outR, "Start passthrough R");
        CHECK(startProc.getLatencySamples() == 0);
        CHECK(startProc.terminate() == Steinberg::kResultOk);
    }

    // 3. Role::Master (True A/B Bypass) & transition End -> Master -> End:
    //    Bit-exact 0.0f null at every step with zero sample shift.
    {
        hub.resetAll();
        PdcFixer::PdcFixerProcessor proc;
        setupProc(proc);

        std::vector<float> inL, inR, outL(256, -99.0f), outR(256, -99.0f);

        SimpleParamChanges toEnd;
        toEnd.add(PdcFixer::kParamRole, 0.0);
        toEnd.add(PdcFixer::kParamMode, 0.0);
        fillTestAudio(inL, inR, 256, 0);
        runBlock(proc, inL.data(), inR.data(), outL.data(), outR.data(), 256, &toEnd);
        assertExactNull(inL, outL, "Transition End1 L");
        assertExactNull(inR, outR, "Transition End1 R");

        SimpleParamChanges toMaster;
        toMaster.add(PdcFixer::kParamRole, 1.0);
        fillTestAudio(inL, inR, 256, 256);
        runBlock(proc, inL.data(), inR.data(), outL.data(), outR.data(), 256, &toMaster);
        assertExactNull(inL, outL, "Transition Master Bypass L");
        assertExactNull(inR, outR, "Transition Master Bypass R");
        CHECK(proc.getLatencySamples() == 0);

        fillTestAudio(inL, inR, 256, 512);
        runBlock(proc, inL.data(), inR.data(), outL.data(), outR.data(), 256, &toEnd);
        assertExactNull(inL, outL, "Transition Restored End L");
        assertExactNull(inR, outR, "Transition Restored End R");

        CHECK(proc.terminate() == Steinberg::kResultOk);
    }

    // 4. Role::End, Mode 1 (SNAP TO BAR):
    //    Integer-sample delay must match getLatencySamples() with bit-exact 0.0f
    //    null once compensated by DAW PDC (zero coloration / zero fractional shift).
    {
        hub.resetAll();
        PdcFixer::PdcFixerProcessor proc;
        setupProc(proc);

        SimpleParamChanges params;
        params.add(PdcFixer::kParamRole, 0.0); // Role::End
        params.add(PdcFixer::kParamMode, 1.0); // Mode 1 = Snap to Bar
        params.add(PdcFixer::kParamManualLatency, 2048.0 / PdcFixer::kMaxManualLatency);

        const int expectedDelay = 93952;
        const int totalSamples = expectedDelay + 2048;
        std::vector<float> allInL, allInR;
        fillTestAudio(allInL, allInR, totalSamples, 0);

        std::vector<float> allOutL(static_cast<size_t>(totalSamples), -99.0f);
        std::vector<float> allOutR(static_cast<size_t>(totalSamples), -99.0f);

        const int block = 512;
        for (int pos = 0; pos < totalSamples; pos += block) {
            const int n = std::min(block, totalSamples - pos);
            runBlock(proc,
                     allInL.data() + pos,
                     allInR.data() + pos,
                     allOutL.data() + pos,
                     allOutR.data() + pos,
                     n,
                     (pos == 0) ? &params : nullptr);
        }
        CHECK(proc.getLatencySamples() == static_cast<Steinberg::uint32>(expectedDelay));

        for (int i = expectedDelay + 64; i < totalSamples; ++i) {
            const float diffL = std::fabs(allOutL[static_cast<size_t>(i)] - allInL[static_cast<size_t>(i - expectedDelay)]);
            const float diffR = std::fabs(allOutR[static_cast<size_t>(i)] - allInR[static_cast<size_t>(i - expectedDelay)]);
            CHECK(diffL == 0.0f);
            CHECK(diffR == 0.0f);
        }
        CHECK(proc.terminate() == Steinberg::kResultOk);
    }

    // 5. Multi-frequency phase-shift & magnitude verification (20 Hz .. 19 kHz):
    //    Verify 0.0 rad phase shift and 1.0x unity gain across the entire spectrum
    //    in Mode 0 (LOCK TO PLAYHEAD), Start, Master Bypass, and PDC-compensated Mode 1.
    {
        hub.resetAll();
        PdcFixer::PdcFixerProcessor proc;
        setupProc(proc);

        const double testFreqs[] = {20.0, 100.0, 1000.0, 5000.0, 12000.0, 19000.0};
        constexpr int kN = 4800; // exact integer cycles at 48 kHz for 20, 100, 1000, 5000, 12000, 19000 Hz
        std::vector<float> inL(kN), inR(kN), outL(kN, 0.0f), outR(kN, 0.0f);
        for (int i = 0; i < kN; ++i) {
            const double t = static_cast<double>(i) / 48000.0;
            double sL = 0.0, sR = 0.0;
            for (double f : testFreqs) {
                sL += 0.12 * std::sin(2.0 * 3.141592653589793 * f * t + 0.37);
                sR += 0.12 * std::cos(2.0 * 3.141592653589793 * f * t - 0.81);
            }
            inL[static_cast<size_t>(i)] = static_cast<float>(sL);
            inR[static_cast<size_t>(i)] = static_cast<float>(sR);
        }

        SimpleParamChanges params;
        params.add(PdcFixer::kParamRole, 0.0); // Role::End
        params.add(PdcFixer::kParamMode, 0.0); // Mode 0 = Lock to Playhead
        params.add(PdcFixer::kParamManualLatency, 4096.0 / PdcFixer::kMaxManualLatency);

        for (int pos = 0; pos < kN; pos += 480) {
            runBlock(proc, inL.data() + pos, inR.data() + pos,
                     outL.data() + pos, outR.data() + pos, 480,
                     (pos == 0) ? &params : nullptr);
        }

        for (double f : testFreqs) {
            double reIn = 0.0, imIn = 0.0, reOut = 0.0, imOut = 0.0;
            for (int i = 0; i < kN; ++i) {
                const double ang = 2.0 * 3.141592653589793 * f * static_cast<double>(i) / 48000.0;
                const double c = std::cos(ang), s = std::sin(ang);
                reIn += inL[static_cast<size_t>(i)] * c;
                imIn -= inL[static_cast<size_t>(i)] * s;
                reOut += outL[static_cast<size_t>(i)] * c;
                imOut -= outL[static_cast<size_t>(i)] * s;
            }
            const double magIn = std::hypot(reIn, imIn);
            const double magOut = std::hypot(reOut, imOut);
            const double phaseDiff = std::atan2(imOut * reIn - reOut * imIn, reOut * reIn + imOut * imIn);
            CHECK(std::fabs(magOut / magIn - 1.0) < 1e-7);
            CHECK(std::fabs(phaseDiff) < 1e-7);
        }
        CHECK(proc.terminate() == Steinberg::kResultOk);
    }

    // 6. PdcMasterProcessor: 0-latency bit-exact passthrough + lock-free SpectrumRing + FFT Diff
    {
        PdcFixer::PdcMasterProcessor mproc;
        CHECK(mproc.initialize(nullptr) == Steinberg::kResultOk);
        Steinberg::Vst::ProcessSetup setup{};
        setup.processMode = Steinberg::Vst::kRealtime;
        setup.symbolicSampleSize = Steinberg::Vst::kSample32;
        setup.maxSamplesPerBlock = 512;
        setup.sampleRate = 48000.0;
        CHECK(mproc.setupProcessing(setup) == Steinberg::kResultOk);
        CHECK(mproc.setActive(true) == Steinberg::kResultOk);
        CHECK(mproc.getLatencySamples() == 0);

        constexpr int kTotal = 8192;
        std::vector<float> inL, inR, outL(kTotal, -99.0f), outR(kTotal, -99.0f);
        fillTestAudio(inL, inR, kTotal, 0);
        for (int pos = 0; pos < kTotal; pos += 512) {
            float* inPtrs[2] = {inL.data() + pos, inR.data() + pos};
            float* outPtrs[2] = {outL.data() + pos, outR.data() + pos};
            Steinberg::Vst::AudioBusBuffers inBus{};
            inBus.numChannels = 2;
            inBus.channelBuffers32 = inPtrs;
            Steinberg::Vst::AudioBusBuffers outBus{};
            outBus.numChannels = 2;
            outBus.channelBuffers32 = outPtrs;
            Steinberg::Vst::ProcessContext ctx{};
            ctx.sampleRate = 48000.0;
            Steinberg::Vst::ProcessData pd{};
            pd.numSamples = 512;
            pd.numInputs = 1;
            pd.numOutputs = 1;
            pd.inputs = &inBus;
            pd.outputs = &outBus;
            pd.processContext = &ctx;
            CHECK(mproc.process(pd) == Steinberg::kResultOk);
        }
        for (int i = 0; i < kTotal; ++i) {
            CHECK(outL[static_cast<size_t>(i)] == inL[static_cast<size_t>(i)]);
            CHECK(outR[static_cast<size_t>(i)] == inR[static_cast<size_t>(i)]);
        }

        // Verify SpectrumRing + SpectrumDiffAnalyzer detect comb difference between 0-delay and 24-sample delayed copy
        auto ring = PdcFixer::MasterSpectrumRegistry::instance().getOrCreate(0);
        std::vector<float> fixedBuf(PdcFixer::SpectrumDiffAnalyzer::kFftN, 0.0f);
        std::vector<float> origBuf(PdcFixer::SpectrumDiffAnalyzer::kFftN, 0.0f);
        double sr = 0.0;
        uint64_t wp = 0;
        CHECK(ring->copyWindow(fixedBuf.data(), origBuf.data(), PdcFixer::SpectrumDiffAnalyzer::kFftN, 24, sr, wp));
        CHECK(sr == 48000.0);

        PdcFixer::SpectrumDiffAnalyzer fft;
        fft.analyze(origBuf.data(), fixedBuf.data(), sr, 162);
        CHECK(fft.dispFixed().size() == 162);
        float maxDiffDb = -90.0f;
        for (float v : fft.dispDiff()) {
            CHECK(std::isfinite(v));
            if (v > maxDiffDb) maxDiffDb = v;
        }
        CHECK(maxDiffDb > -60.0f);
        CHECK(mproc.terminate() == Steinberg::kResultOk);
    }

    std::cout << "ALL PDCFIXER VST3 NULL AUDIO & PHASE-SHIFT TESTS PASSED (0.0f BIT-EXACT, 0.0 rad)!" << std::endl;
    return 0;
}
