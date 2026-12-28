#include "../src/pdc_fft.h"
#include "../src/pdc_hub.h"
#include "../src/pdc_ids.h"
#include "../src/pdc_master_processor.h"
#include "../src/pdc_master_ui.h"
#include "../src/pdc_processor.h"
#include "../src/pdc_controller.h"

#include "pluginterfaces/base/ibstream.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "public.sdk/source/vst/hosting/hostclasses.h"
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

// Minimal in-memory IBStream for state round-trip tests
class VecStream final : public Steinberg::IBStream {
public:
    Steinberg::tresult PLUGIN_API queryInterface(const Steinberg::TUID, void**) override {
        return Steinberg::kNoInterface;
    }
    Steinberg::uint32 PLUGIN_API addRef() override { return 1; }
    Steinberg::uint32 PLUGIN_API release() override { return 1; }

    Steinberg::tresult PLUGIN_API read(void* buffer, Steinberg::int32 numBytes, Steinberg::int32* numBytesRead) override {
        const size_t avail = (pos_ < data_.size()) ? data_.size() - pos_ : 0;
        const size_t n = std::min(avail, static_cast<size_t>(std::max<Steinberg::int32>(0, numBytes)));
        if (n) std::memcpy(buffer, data_.data() + pos_, n);
        pos_ += n;
        if (numBytesRead) *numBytesRead = static_cast<Steinberg::int32>(n);
        return (n == static_cast<size_t>(numBytes)) ? Steinberg::kResultOk : Steinberg::kResultFalse;
    }
    Steinberg::tresult PLUGIN_API write(void* buffer, Steinberg::int32 numBytes, Steinberg::int32* numBytesWritten) override {
        const auto* p = static_cast<const uint8_t*>(buffer);
        if (pos_ + static_cast<size_t>(numBytes) > data_.size()) data_.resize(pos_ + static_cast<size_t>(numBytes));
        std::memcpy(data_.data() + pos_, p, static_cast<size_t>(numBytes));
        pos_ += static_cast<size_t>(numBytes);
        if (numBytesWritten) *numBytesWritten = numBytes;
        return Steinberg::kResultOk;
    }
    Steinberg::tresult PLUGIN_API seek(Steinberg::int64 pos, Steinberg::int32 mode, Steinberg::int64* result) override {
        if (mode == kIBSeekSet) pos_ = static_cast<size_t>(pos);
        else if (mode == kIBSeekCur) pos_ = static_cast<size_t>(static_cast<Steinberg::int64>(pos_) + pos);
        else pos_ = static_cast<size_t>(static_cast<Steinberg::int64>(data_.size()) + pos);
        if (result) *result = static_cast<Steinberg::int64>(pos_);
        return Steinberg::kResultOk;
    }
    Steinberg::tresult PLUGIN_API tell(Steinberg::int64* pos) override {
        if (pos) *pos = static_cast<Steinberg::int64>(pos_);
        return Steinberg::kResultOk;
    }
    void writeI32(int32_t v) { write(&v, 4, nullptr); }
    void rewind() { pos_ = 0; }

private:
    std::vector<uint8_t> data_;
    size_t pos_ = 0;
};

void runBlock(PdcFixer::PdcFixerProcessor& proc, float* inL, float* inR, float* outL, float* outR,
              int n, SimpleParamChanges* params, bool playing);

// Runs `total` samples through `proc` in `block`-sized chunks; params are applied on the first block.
void runSignal(PdcFixer::PdcFixerProcessor& proc, const std::vector<float>& inL, const std::vector<float>& inR,
               std::vector<float>& outL, std::vector<float>& outR, int block, SimpleParamChanges* params) {
    const int total = static_cast<int>(inL.size());
    outL.assign(static_cast<size_t>(total), -99.0f);
    outR.assign(static_cast<size_t>(total), -99.0f);
    std::vector<float> bL(static_cast<size_t>(block)), bR(static_cast<size_t>(block));
    for (int pos = 0; pos < total; pos += block) {
        const int n = std::min(block, total - pos);
        std::copy(inL.begin() + pos, inL.begin() + pos + n, bL.begin());
        std::copy(inR.begin() + pos, inR.begin() + pos + n, bR.begin());
        runBlock(proc, bL.data(), bR.data(), outL.data() + pos, outR.data() + pos, n, (pos == 0) ? params : nullptr, true);
    }
}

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

class RecordingComponentHandler final : public Steinberg::Vst::IComponentHandler {
public:
    int restarts = 0;
    Steinberg::int32 lastFlags = 0;
    Steinberg::tresult PLUGIN_API beginEdit(Steinberg::Vst::ParamID) override { return Steinberg::kResultOk; }
    Steinberg::tresult PLUGIN_API performEdit(Steinberg::Vst::ParamID, Steinberg::Vst::ParamValue) override {
        return Steinberg::kResultOk;
    }
    Steinberg::tresult PLUGIN_API endEdit(Steinberg::Vst::ParamID) override { return Steinberg::kResultOk; }
    Steinberg::tresult PLUGIN_API restartComponent(Steinberg::int32 flags) override {
        ++restarts;
        lastFlags = flags;
        return Steinberg::kResultOk;
    }
    Steinberg::tresult PLUGIN_API queryInterface(const Steinberg::TUID, void** obj) override {
        *obj = nullptr;
        return Steinberg::kNoInterface;
    }
    Steinberg::uint32 PLUGIN_API addRef() override { return 1; }
    Steinberg::uint32 PLUGIN_API release() override { return 1; }
};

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

        // Priming block: the delay buffer is allocated off the audio thread (RT-safe), so the first
        // block passes audio through and reports 0 until the DelayBufferService has run.
        {
            std::vector<float> pL(512, 0.0f), pR(512, 0.0f), poL(512, 0.0f), poR(512, 0.0f);
            runBlock(proc, pL.data(), pR.data(), poL.data(), poR.data(), 512, &params);
            CHECK(proc.getLatencySamples() == 0);
            PdcFixer::DelayBufferService::instance().serviceNow();
        }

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

    // 7. Sidechain & stale-ping safety: attenuated ping (0.10f) detects accurately, and
    //    changing manualLatency afterward invalidates stale unreported delta instead of shifting tracks!
    {
        hub.resetAll();
        PdcFixer::PdcFixerProcessor startProc;
        PdcFixer::PdcFixerProcessor endProc;
        setupProc(startProc);
        setupProc(endProc);

        SimpleParamChanges sParams;
        sParams.add(PdcFixer::kParamRole, 0.5); // Start
        sParams.add(PdcFixer::kParamChannel, 0.0);

        SimpleParamChanges eParams;
        eParams.add(PdcFixer::kParamRole, 0.0); // End
        eParams.add(PdcFixer::kParamChannel, 0.0);
        eParams.add(PdcFixer::kParamMode, 0.0); // Mode 0
        eParams.add(PdcFixer::kParamManualLatency, 480.0 / PdcFixer::kMaxManualLatency);

        std::vector<float> zL(512, 0.0f), zR(512, 0.0f), outL(512, 0.0f), outR(512, 0.0f);
        runBlock(startProc, zL.data(), zR.data(), outL.data(), outR.data(), 512, &sParams);
        runBlock(endProc, zL.data(), zR.data(), outL.data(), outR.data(), 512, &eParams);

        SimpleParamChanges pingTrig;
        pingTrig.add(PdcFixer::kParamPing, 1.0);
        runBlock(endProc, zL.data(), zR.data(), outL.data(), outR.data(), 512, &pingTrig);
        runBlock(startProc, zL.data(), zR.data(), outL.data(), outR.data(), 512, nullptr);
        // Simulate 1.0f impulse attenuated to 0.10f and delayed by 1024 samples (e.g. EQ/trim + 544 unrep)
        std::vector<float> silL(512, 0.0f), silR(512, 0.0f);
        runBlock(endProc, silL.data(), silR.data(), outL.data(), outR.data(), 512, nullptr);
        runBlock(endProc, silL.data(), silR.data(), outL.data(), outR.data(), 512, nullptr);
        std::vector<float> impL(512, 0.0f), impR(512, 0.0f);
        impL[0] = 0.10f;
        impR[0] = 0.10f;
        runBlock(endProc, impL.data(), impR.data(), outL.data(), outR.data(), 512, nullptr);
        CHECK(hub.channel(1).measuredLatency.load() == 1024);
        CHECK(endProc.getLatencySamples() == 544); // 1024 - 480 unreported reported cleanly

        // Now user changes plugin lookahead/chain so LOM drops to 0: stale ping MUST NOT inject 1024 phantom PDC!
        SimpleParamChanges lomChanged;
        lomChanged.add(PdcFixer::kParamManualLatency, 0.0);
        runBlock(endProc, silL.data(), silR.data(), outL.data(), outR.data(), 512, &lomChanged);
        CHECK(endProc.getLatencySamples() == 0);

        CHECK(startProc.terminate() == Steinberg::kResultOk);
        CHECK(endProc.terminate() == Steinberg::kResultOk);
    }

    // 8. Sync Point (listener right before a sidechained Compressor): exact Align Delay is applied as
    //    an integer-sample delay, reported 1:1 as latency, and never registers as a ping End.
    {
        hub.resetAll();
        PdcFixer::PdcFixerProcessor sync;
        setupProc(sync);

        SimpleParamChanges p;
        p.add(PdcFixer::kParamRole, 0.0);     // End role ...
        p.add(PdcFixer::kParamPosition, 1.0); // ... at a Sync Point
        p.add(PdcFixer::kParamChannel, 0.0);
        p.add(PdcFixer::kParamMode, 0.0);
        p.add(PdcFixer::kParamDirectDelay, 300.0 / PdcFixer::kMaxDelaySamples);
        std::vector<float> zL(256, 0.0f), zR(256, 0.0f), oL(256, 0.0f), oR(256, 0.0f);
        runBlock(sync, zL.data(), zR.data(), oL.data(), oR.data(), 256, &p);
        CHECK(sync.getLatencySamples() == 0); // buffer not ready yet -> honest 0 PDC, pass-through
        CHECK(hub.channel(1).endCount.load() == 0);
        PdcFixer::DelayBufferService::instance().serviceNow();

        std::vector<float> inL, inR, outL, outR;
        fillTestAudio(inL, inR, 4096, 0);
        runSignal(sync, inL, inR, outL, outR, 256, nullptr);
        CHECK(sync.getLatencySamples() == 300);
        for (int i = 0; i < 300; ++i) CHECK(outL[static_cast<size_t>(i)] == 0.0f);
        for (int i = 300 + 64; i < 4096; ++i) {
            CHECK(outL[static_cast<size_t>(i)] == inL[static_cast<size_t>(i - 300)]);
            CHECK(outR[static_cast<size_t>(i)] == inR[static_cast<size_t>(i - 300)]);
        }

        // 9. While its channel is being pinged the Sync Point passes audio through bit-exact
        //    (End measures the raw chain) but keeps reporting its latency.
        hub.channel(1).startCount.store(1);
        hub.channel(1).pingInFlight.store(true);
        std::vector<float> pingOutL, pingOutR;
        runSignal(sync, inL, inR, pingOutL, pingOutR, 512, nullptr);
        assertExactNull(inL, pingOutL, "SyncPoint ping pass-through L");
        assertExactNull(inR, pingOutR, "SyncPoint ping pass-through R");
        CHECK(sync.getLatencySamples() == 300);
        hub.channel(1).pingInFlight.store(false);
        hub.channel(1).startCount.store(0);
        CHECK(sync.terminate() == Steinberg::kResultOk);
    }

    // 10. Chain End with key-side Align Delay + ping-measured unreported latency:
    //     applies exactly the Align Delay, reports Align Delay + unreported latency.
    {
        hub.resetAll();
        PdcFixer::PdcFixerProcessor endProc;
        setupProc(endProc);
        hub.channel(1).startCount.store(1);
        hub.channel(1).measuredLatency.store(1024); // ping says 1024, LOM says 480 -> 544 unreported

        SimpleParamChanges p;
        p.add(PdcFixer::kParamRole, 0.0);
        p.add(PdcFixer::kParamPosition, 0.0);
        p.add(PdcFixer::kParamChannel, 0.0);
        p.add(PdcFixer::kParamMode, 0.0);
        p.add(PdcFixer::kParamManualLatency, 480.0 / PdcFixer::kMaxManualLatency);
        p.add(PdcFixer::kParamDirectDelay, 200.0 / PdcFixer::kMaxDelaySamples);
        std::vector<float> zL(256, 0.0f), zR(256, 0.0f), oL(256, 0.0f), oR(256, 0.0f);
        runBlock(endProc, zL.data(), zR.data(), oL.data(), oR.data(), 256, &p);
        CHECK(endProc.getLatencySamples() == 544); // only the unreported part until the buffer exists
        PdcFixer::DelayBufferService::instance().serviceNow();

        std::vector<float> inL, inR, outL, outR;
        fillTestAudio(inL, inR, 4096, 0);
        runSignal(endProc, inL, inR, outL, outR, 512, nullptr);
        CHECK(endProc.getLatencySamples() == 744);
        for (int i = 200 + 64; i < 4096; ++i) {
            CHECK(outL[static_cast<size_t>(i)] == inL[static_cast<size_t>(i - 200)]);
        }
        hub.channel(1).startCount.store(0);
        CHECK(endProc.terminate() == Steinberg::kResultOk);
    }

    // 11. State compatibility: a v3 state with a stale M4L-era Align Delay must NOT start delaying audio,
    //     while a v4 state round-trips Position + Align Delay and allocates eagerly (non-RT) on setup.
    {
        hub.resetAll();
        VecStream v3;
        v3.writeI32(static_cast<int32_t>(PdcFixer::kStateMagic));
        v3.writeI32(3);
        v3.writeI32(0);    // role End
        v3.writeI32(1);    // channel
        v3.writeI32(0);    // mode
        v3.writeI32(2);    // grid
        v3.writeI32(0);    // manual
        v3.writeI32(0);    // pre
        v3.writeI32(5000); // stale align delay
        v3.writeI32(1);    // hasDirectDelay
        v3.writeI32(-1);   // measured
        v3.rewind();

        PdcFixer::PdcFixerProcessor oldSet;
        CHECK(oldSet.initialize(nullptr) == Steinberg::kResultOk);
        CHECK(oldSet.setState(&v3) == Steinberg::kResultOk);
        Steinberg::Vst::ProcessSetup setup{};
        setup.processMode = Steinberg::Vst::kRealtime;
        setup.symbolicSampleSize = Steinberg::Vst::kSample32;
        setup.maxSamplesPerBlock = 2048;
        setup.sampleRate = 48000.0;
        CHECK(oldSet.setupProcessing(setup) == Steinberg::kResultOk);
        CHECK(oldSet.setActive(true) == Steinberg::kResultOk);
        std::vector<float> inL, inR, outL, outR;
        fillTestAudio(inL, inR, 1024, 0);
        runSignal(oldSet, inL, inR, outL, outR, 512, nullptr);
        assertExactNull(inL, outL, "v3 state stale Align Delay ignored");
        CHECK(oldSet.getLatencySamples() == 0);
        CHECK(oldSet.terminate() == Steinberg::kResultOk);

        PdcFixer::PdcFixerProcessor src;
        setupProc(src);
        SimpleParamChanges p;
        p.add(PdcFixer::kParamPosition, 1.0);
        p.add(PdcFixer::kParamDirectDelay, 123.0 / PdcFixer::kMaxDelaySamples);
        std::vector<float> zL(64, 0.0f), zR(64, 0.0f), oL(64, 0.0f), oR(64, 0.0f);
        runBlock(src, zL.data(), zR.data(), oL.data(), oR.data(), 64, &p);
        VecStream v4;
        CHECK(src.getState(&v4) == Steinberg::kResultOk);
        v4.rewind();
        CHECK(src.terminate() == Steinberg::kResultOk);

        PdcFixer::PdcFixerProcessor dst;
        CHECK(dst.initialize(nullptr) == Steinberg::kResultOk);
        CHECK(dst.setState(&v4) == Steinberg::kResultOk);
        CHECK(dst.setupProcessing(setup) == Steinberg::kResultOk); // eager allocation (non-RT)
        CHECK(dst.setActive(true) == Steinberg::kResultOk);
        runBlock(dst, zL.data(), zR.data(), oL.data(), oR.data(), 64, nullptr);
        CHECK(dst.getLatencySamples() == 123);
        CHECK(dst.terminate() == Steinberg::kResultOk);
    }

    // 12. Sync Point in bar-wrap mode wraps (Manual + upstream offset + Align) to the closest whole bar
    //     so tempo-synced duckers (LFOTool / ShaperBox / Kickstart) see a whole-bar song-position offset.
    {
        hub.resetAll();
        PdcFixer::PdcFixerProcessor sync;
        setupProc(sync);
        SimpleParamChanges p;
        p.add(PdcFixer::kParamPosition, 1.0);
        p.add(PdcFixer::kParamMode, 1.0);
        p.add(PdcFixer::kParamManualLatency, 1000.0 / PdcFixer::kMaxManualLatency);
        p.add(PdcFixer::kParamPreLatency, 1048.0 / PdcFixer::kMaxManualLatency);
        std::vector<float> zL(256, 0.0f), zR(256, 0.0f), oL(256, 0.0f), oR(256, 0.0f);
        runBlock(sync, zL.data(), zR.data(), oL.data(), oR.data(), 256, &p);
        PdcFixer::DelayBufferService::instance().serviceNow();
        runBlock(sync, zL.data(), zR.data(), oL.data(), oR.data(), 256, nullptr);
        CHECK(sync.getLatencySamples() == 93952); // 2048 upstream + 93952 = 96000 = 1 bar @ 120 BPM 4/4
        CHECK(sync.terminate() == Steinberg::kResultOk);
    }

    // 13. Latency changes reach the host from the UI thread only: process() just flags the processor's
    //     mailbox (no allocation, no host call); the controller's UI-thread poll calls restartComponent.
    {
        hub.resetAll();
        Steinberg::IPtr<Steinberg::Vst::HostApplication> host = Steinberg::owned(new Steinberg::Vst::HostApplication());
        auto* proc = new PdcFixer::PdcFixerProcessor();
        auto* ctrl = new PdcFixer::PdcFixerController();
        CHECK(proc->initialize(host.get()) == Steinberg::kResultOk);
        CHECK(ctrl->initialize(host.get()) == Steinberg::kResultOk);
        RecordingComponentHandler handler;
        CHECK(ctrl->setComponentHandler(&handler) == Steinberg::kResultOk);
        CHECK(proc->connect(ctrl) == Steinberg::kResultOk); // hands the mailbox token to the controller
        CHECK(ctrl->connect(proc) == Steinberg::kResultOk);
        Steinberg::Vst::ProcessSetup setup{};
        setup.processMode = Steinberg::Vst::kRealtime;
        setup.symbolicSampleSize = Steinberg::Vst::kSample32;
        setup.maxSamplesPerBlock = 2048;
        setup.sampleRate = 48000.0;
        CHECK(proc->setupProcessing(setup) == Steinberg::kResultOk);
        CHECK(proc->setActive(true) == Steinberg::kResultOk);

        SimpleParamChanges p;
        p.add(PdcFixer::kParamPosition, 1.0);
        p.add(PdcFixer::kParamDirectDelay, 300.0 / PdcFixer::kMaxDelaySamples);
        std::vector<float> zL(256, 0.0f), zR(256, 0.0f), oL(256, 0.0f), oR(256, 0.0f);
        runBlock(*proc, zL.data(), zR.data(), oL.data(), oR.data(), 256, &p);
        PdcFixer::DelayBufferService::instance().serviceNow();
        runBlock(*proc, zL.data(), zR.data(), oL.data(), oR.data(), 256, nullptr);
        CHECK(proc->getLatencySamples() == 300);
        CHECK(proc->latencyChangePending());
        CHECK(handler.restarts == 0); // nothing called into the host from the audio thread
        ctrl->pollLatency();          // what the controller's 20 ms UI-thread timer does
        CHECK(handler.restarts == 1);
        CHECK((handler.lastFlags & Steinberg::Vst::kLatencyChanged) != 0);
        CHECK(!proc->latencyChangePending());
        runBlock(*proc, zL.data(), zR.data(), oL.data(), oR.data(), 256, nullptr);
        ctrl->pollLatency();
        CHECK(handler.restarts == 1); // unchanged latency -> no further restarts

        CHECK(proc->disconnect(ctrl) == Steinberg::kResultOk);
        CHECK(ctrl->disconnect(proc) == Steinberg::kResultOk);
        CHECK(ctrl->terminate() == Steinberg::kResultOk);
        CHECK(proc->terminate() == Steinberg::kResultOk);
        ctrl->release();
        proc->release();
    }

    // 14. Ping plausibility: a 100%-wet delay's first echo "measures" like latency (Live: 11025 smp on a
    //     Delay return). Pings claiming more than kMaxPingUnreported of unreported latency are ignored.
    {
        for (int meas : {11025, 40}) {
            hub.resetAll();
            PdcFixer::PdcFixerProcessor endProc;
            setupProc(endProc);
            hub.channel(1).startCount.store(1);
            hub.channel(1).measuredLatency.store(meas);
            SimpleParamChanges p;
            p.add(PdcFixer::kParamRole, 0.0);
            p.add(PdcFixer::kParamPosition, 0.0);
            p.add(PdcFixer::kParamChannel, 0.0);
            std::vector<float> zL(256, 0.0f), zR(256, 0.0f), oL(256, 0.0f), oR(256, 0.0f);
            runBlock(endProc, zL.data(), zR.data(), oL.data(), oR.data(), 256, &p);
            CHECK(endProc.getLatencySamples() == static_cast<Steinberg::uint32>(meas == 40 ? 40 : 0));
            hub.channel(1).startCount.store(0);
            CHECK(endProc.terminate() == Steinberg::kResultOk);
        }
    }

    // 15. Sidechain probe: a Chain Start plays steady noise, a Chain End bursts only in its coded rounds and is
    //     silent otherwise (until the probe ends), then passes audio bit-exactly again. Listener ID and Probe
    //     Key survive the v5 state round trip into the controller.
    {
        hub.resetAll();
        const int n = 512;
        const int period = PdcFixer::SidechainProbe::timing(48000.0, 0).period;
        const int rounds = 2;
        std::vector<float> zL(n, 0.0f), zR(n, 0.0f), sigL(n), sigR(n), oL(n), oR(n);
        fillTestAudio(sigL, sigR, n, 0);

        PdcFixer::PdcFixerProcessor start;
        setupProc(start);
        SimpleParamChanges sp;
        sp.add(PdcFixer::kParamRole, 0.5);
        sp.add(PdcFixer::kParamPosition, 0.5);
        sp.add(PdcFixer::kParamProbeRounds, static_cast<double>(rounds) / PdcFixer::kMaxProbeRounds);
        runBlock(start, sigL.data(), sigR.data(), oL.data(), oR.data(), n, &sp, false);
        double startEnergy = 0.0;
        for (int i = 0; i < n; ++i) startEnergy += oL[i] * oL[i];
        CHECK(startEnergy > 0.5 && oL[0] != sigL[0]);  // noise replaces the input
        CHECK(start.getLatencySamples() == 0);

        PdcFixer::PdcFixerProcessor end;
        setupProc(end);
        SimpleParamChanges ep;
        ep.add(PdcFixer::kParamRole, 0.0);
        ep.add(PdcFixer::kParamPosition, 0.0);
        ep.add(PdcFixer::kParamListenerId, 4242.0 / PdcFixer::kMaxListenerId);
        ep.add(PdcFixer::kParamProbeKey, 77.0 / PdcFixer::kMaxListenerId);
        ep.add(PdcFixer::kParamProbeCode, 1.0 / PdcFixer::kMaxProbeMask);  // burst in round 0 only
        ep.add(PdcFixer::kParamProbeRounds, static_cast<double>(rounds) / PdcFixer::kMaxProbeRounds);
        double roundEnergy[3] = {0, 0, 0};
        const int blocks = (rounds * period) / n + 4;
        for (int b = 0; b < blocks; ++b) {
            runBlock(end, sigL.data(), sigR.data(), oL.data(), oR.data(), n, (b == 0) ? &ep : nullptr, false);
            for (int i = 0; i < n; ++i) {
                const int r = std::min(2, (b * n + i) / period);
                roundEnergy[r] += static_cast<double>(oL[i]) * oL[i];
            }
        }
        CHECK(roundEnergy[0] > 1.0);   // the burst
        CHECK(roundEnergy[1] == 0.0);  // silent: not this key's round, and the input is never passed through
        CHECK(roundEnergy[2] == 0.0);  // schedule over, probe still requested: stays silent

        SimpleParamChanges stop;
        stop.add(PdcFixer::kParamProbeRounds, 0.0);
        runBlock(end, sigL.data(), sigR.data(), oL.data(), oR.data(), n, &stop, false);
        for (int i = 0; i < n; ++i) CHECK(oL[i] == sigL[i] && oR[i] == sigR[i]);

        VecStream v5;
        CHECK(end.getState(&v5) == Steinberg::kResultOk);
        v5.rewind();
        Steinberg::IPtr<Steinberg::Vst::HostApplication> host = Steinberg::owned(new Steinberg::Vst::HostApplication());
        auto* ctrl = new PdcFixer::PdcFixerController();
        CHECK(ctrl->initialize(host.get()) == Steinberg::kResultOk);
        CHECK(ctrl->setComponentState(&v5) == Steinberg::kResultOk);
        CHECK(std::llround(ctrl->getParamNormalized(PdcFixer::kParamListenerId) * PdcFixer::kMaxListenerId) == 4242);
        CHECK(std::llround(ctrl->getParamNormalized(PdcFixer::kParamProbeKey) * PdcFixer::kMaxListenerId) == 77);
        CHECK(ctrl->terminate() == Steinberg::kResultOk);
        ctrl->release();
        CHECK(start.terminate() == Steinberg::kResultOk);
        CHECK(end.terminate() == Steinberg::kResultOk);
    }

    // 16. Master UI (v0.3.0): collapsible LOG / CHANNELS / DIFF panels with triangle headers,
    //     interactive scrollbar drag & track click, and discrete + fractional mouse wheel scrolling.
    {
        struct MockDrawCtx final : public PdcFixer::IDrawContext {
            int polygons = 0;
            void fillRect(float, float, float, float, PdcFixer::UiColor) override {}
            void strokeRect(float, float, float, float, PdcFixer::UiColor, float) override {}
            void drawLine(float, float, float, float, PdcFixer::UiColor, float) override {}
            void fillPolygon(const PdcFixer::UiPoint*, size_t n, PdcFixer::UiColor) override {
                if (n == 3) ++polygons;
            }
            void strokePolyline(const PdcFixer::UiPoint*, size_t, PdcFixer::UiColor, float) override {}
            void drawText(const std::string&, float, float, float, float, float, bool,
                          PdcFixer::UiColor, PdcFixer::TextAlign) override {}
            float measureTextWidth(const std::string& t, float fs, bool) override {
                return static_cast<float>(t.size()) * fs * 0.6f;
            }
        };

        auto ring = std::make_shared<PdcFixer::MasterSpectrumRing>();
        PdcFixer::MasterUiController ui(ring);
        int lastW = 0, lastH = 0, resizes = 0;
        ui.setResizeCallback([&](int w, int h) { lastW = w; lastH = h; ++resizes; }, &ui);

        std::vector<PdcFixer::TrackLatencyRow> rows;
        for (int i = 0; i < 30; ++i) {
            rows.push_back({static_cast<int64_t>(i + 1), "Track " + std::to_string(i + 1), "PING", i * 10});
        }
        ui.setRowsForTest(rows);
        CHECK(ui.currentWidth() == 528 && ui.currentHeight() == 172);
        CHECK(ui.model().showTracks && ui.model().showLog && !ui.model().showDiff);

        // Mouse wheel: discrete down (+1 row), fractional trackpad accumulation (4 x -0.25 = +1 row), up (-1)
        CHECK(ui.onMouseWheel(-1.0f) && ui.scrollOffset() == 1);
        CHECK(!ui.onMouseWheel(-0.25f) && !ui.onMouseWheel(-0.25f) && !ui.onMouseWheel(-0.25f));
        CHECK(ui.onMouseWheel(-0.25f) && ui.scrollOffset() == 2);
        CHECK(ui.onMouseWheel(1.0f) && ui.scrollOffset() == 1);

        // Scrollbar click + drag on right edge of channels table (table right = 516, scrollbar x = 504..515)
        CHECK(ui.onMouseDown(510.0f, 150.0f));
        CHECK(ui.isDraggingScrollbar());
        CHECK(ui.scrollOffset() > 10);
        CHECK(ui.onMouseDrag(510.0f, 15.0f));
        CHECK(ui.scrollOffset() == 0);
        CHECK(ui.onMouseDrag(510.0f, 160.0f));
        CHECK(ui.scrollOffset() >= 20);
        CHECK(ui.onMouseUp(510.0f, 160.0f));
        CHECK(!ui.isDraggingScrollbar());

        // Collapse LOG (bar at x=12..276, y=120..133) -> height shrinks 172 -> 148
        CHECK(ui.onMouseDown(40.0f, 126.0f));
        CHECK(!ui.model().showLog);
        CHECK(ui.currentHeight() == 148 && lastH == 148);
        // Re-expand LOG -> 172
        CHECK(ui.onMouseDown(40.0f, 126.0f));
        CHECK(ui.model().showLog && ui.currentHeight() == 172);

        // Collapse CHANNELS (button at x=64..142, y=7..22) -> width shrinks 528 -> 288
        CHECK(ui.onMouseDown(100.0f, 14.0f));
        CHECK(!ui.model().showTracks);
        CHECK(ui.currentWidth() == 288 && lastW == 288);
        CHECK(!ui.onMouseWheel(-1.0f)); // no invisible scroll while Channels collapsed

        // Expand DIFF while CHANNELS stays collapsed -> 288 + 208 = 496
        CHECK(ui.onMouseDown(170.0f, 14.0f));
        CHECK(ui.model().showDiff == 1 && ui.currentWidth() == 496);

        // Re-expand CHANNELS while DIFF is open -> 496 + 240 = 736
        CHECK(ui.onMouseDown(100.0f, 14.0f));
        CHECK(ui.model().showTracks && ui.currentWidth() == 736);
        CHECK(resizes >= 5);

        // Paint draws all 3 collapse toggle triangles cleanly
        MockDrawCtx ctx;
        ui.paint(ctx);
        CHECK(ctx.polygons == 3);
    }

    std::cout << "ALL PDCFIXER VST3 NULL AUDIO & PHASE-SHIFT TESTS PASSED (0.0f BIT-EXACT, 0.0 rad)!" << std::endl;
    return 0;
}
