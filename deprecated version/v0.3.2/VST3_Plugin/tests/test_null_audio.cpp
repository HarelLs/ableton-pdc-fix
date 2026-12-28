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
#include <memory>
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

// Records what the processor sends back to the host (outputParameterChanges)
class RecordingQueue final : public Steinberg::Vst::IParamValueQueue {
public:
    explicit RecordingQueue(Steinberg::Vst::ParamID id) : id_(id) {}
    Steinberg::tresult PLUGIN_API queryInterface(const Steinberg::TUID, void**) override {
        return Steinberg::kNoInterface;
    }
    Steinberg::uint32 PLUGIN_API addRef() override { return 1; }
    Steinberg::uint32 PLUGIN_API release() override { return 1; }
    Steinberg::Vst::ParamID PLUGIN_API getParameterId() override { return id_; }
    Steinberg::int32 PLUGIN_API getPointCount() override { return static_cast<Steinberg::int32>(points.size()); }
    Steinberg::tresult PLUGIN_API getPoint(Steinberg::int32 index, Steinberg::int32& sampleOffset,
                                           Steinberg::Vst::ParamValue& value) override {
        if (index < 0 || index >= getPointCount()) return Steinberg::kInvalidArgument;
        sampleOffset = 0;
        value = points[static_cast<size_t>(index)];
        return Steinberg::kResultOk;
    }
    Steinberg::tresult PLUGIN_API addPoint(Steinberg::int32, Steinberg::Vst::ParamValue value,
                                           Steinberg::int32& index) override {
        index = getPointCount();
        points.push_back(value);
        return Steinberg::kResultOk;
    }
    std::vector<Steinberg::Vst::ParamValue> points;

private:
    Steinberg::Vst::ParamID id_;
};

class RecordingChanges final : public Steinberg::Vst::IParameterChanges {
public:
    Steinberg::tresult PLUGIN_API queryInterface(const Steinberg::TUID, void**) override {
        return Steinberg::kNoInterface;
    }
    Steinberg::uint32 PLUGIN_API addRef() override { return 1; }
    Steinberg::uint32 PLUGIN_API release() override { return 1; }
    Steinberg::int32 PLUGIN_API getParameterCount() override { return static_cast<Steinberg::int32>(queues.size()); }
    Steinberg::Vst::IParamValueQueue* PLUGIN_API getParameterData(Steinberg::int32 index) override {
        if (index < 0 || index >= getParameterCount()) return nullptr;
        return queues[static_cast<size_t>(index)].get();
    }
    Steinberg::Vst::IParamValueQueue* PLUGIN_API addParameterData(const Steinberg::Vst::ParamID& id,
                                                                  Steinberg::int32& index) override {
        index = getParameterCount();
        queues.push_back(std::make_unique<RecordingQueue>(id));
        return queues.back().get();
    }
    // Every value sent for `id`, in order
    std::vector<Steinberg::Vst::ParamValue> sent(Steinberg::Vst::ParamID id) const {
        std::vector<Steinberg::Vst::ParamValue> out;
        for (const auto& q : queues) {
            if (q->getParameterId() == id) out.insert(out.end(), q->points.begin(), q->points.end());
        }
        return out;
    }
    std::vector<std::unique_ptr<RecordingQueue>> queues;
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
        // the End keeps listening until declared + kMaxPingUnreported (480 + 2048) for a stronger arrival
        CHECK(hub.channel(1).pingInFlight.load());
        runBlock(endProc, silL.data(), silR.data(), outL.data(), outR.data(), 512, nullptr);
        runBlock(endProc, silL.data(), silR.data(), outL.data(), outR.data(), 512, nullptr);
        CHECK(!hub.channel(1).pingInFlight.load());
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

        // Collapse CHANNELS (button at x=60..128, y=7..22) -> width shrinks 528 -> 288
        CHECK(ui.onMouseDown(90.0f, 14.0f));
        CHECK(!ui.model().showTracks);
        CHECK(ui.currentWidth() == 288 && lastW == 288);
        CHECK(!ui.onMouseWheel(-1.0f)); // no invisible scroll while Channels collapsed

        // Expand DIFF (button at x=131..179, y=7..22) while CHANNELS stays collapsed -> 288 + 208 = 496
        CHECK(ui.onMouseDown(155.0f, 14.0f));
        CHECK(ui.model().showDiff == 1 && ui.currentWidth() == 496);

        // Re-expand CHANNELS while DIFF is open -> 496 + 240 = 736
        CHECK(ui.onMouseDown(90.0f, 14.0f));
        CHECK(ui.model().showTracks && ui.currentWidth() == 736);
        CHECK(resizes >= 5);

        // Proportional UI scaling: resize 2.0x larger -> uiScale() == 2.0, scaled clicks hit exact widgets,
        // and collapsing DIFF preserves the 2.0x zoom factor!
        ui.setViewSize(736 * 2, 172 * 2);
        CHECK(std::fabs(ui.uiScale() - 2.0f) < 0.01f);
        CHECK(ui.onMouseDown(155.0f * 2.0f, 14.0f * 2.0f)); // click DIFF at 2x coords
        CHECK(ui.model().showDiff == 0);
        CHECK(ui.currentWidth() == 528 * 2 && std::fabs(ui.uiScale() - 2.0f) < 0.01f);

        // Paint draws all 3 collapse toggle triangles cleanly
        MockDrawCtx ctx;
        ui.paint(ctx);
        CHECK(ctx.polygons == 3);
    }

    // 17. Same-pass zero-bypass Live Null Monitor (PdcHub live null bus):
    //     Track 1 (ch 1, unreportedLat = 0, free-running LFO/synth) + Track 2 (ch 2, unreportedLat = 77 smp,
    //     mixGain = 0.5) + Master Control running in the SAME single pass with NO bypass and NO loop capture.
    //     Verify Track 1 contributes exact 0.0f while Master outputs exact 0.5 * (t2[i] - t2[i - 77]),
    //     muting Track 2 (mixGain = 0) yields 0.0f, and disabling NULL restores bit-exact passthrough.
    {
        hub.resetAll();
        const int blk = 512;

        // Track 1 (ch 1): free-running synth, 0 unreported latency
        PdcFixer::PdcFixerProcessor tr1;
        setupProc(tr1);
        hub.channel(1).startCount.store(1);
        hub.channel(1).measuredLatency.store(0);
        hub.channel(1).mixGain.store(1.0f);
        SimpleParamChanges p1;
        p1.add(PdcFixer::kParamRole, 0.0);
        p1.add(PdcFixer::kParamPosition, 0.0);
        p1.add(PdcFixer::kParamChannel, 0.0); // ch 1

        // Track 2 (ch 2): 77 samples of unreported latency (e.g., drum percussion chain), mixGain = 0.5
        PdcFixer::PdcFixerProcessor tr2;
        setupProc(tr2);
        hub.channel(2).startCount.store(1);
        hub.channel(2).measuredLatency.store(77);
        hub.channel(2).mixGain.store(0.5f);
        SimpleParamChanges p2;
        p2.add(PdcFixer::kParamRole, 0.0);
        p2.add(PdcFixer::kParamPosition, 0.0);
        p2.add(PdcFixer::kParamChannel, 1.0 / static_cast<double>(PdcFixer::kMaxChannels - 1)); // ch 2

        // Master Control
        PdcFixer::PdcMasterProcessor mp;
        CHECK(mp.initialize(nullptr) == Steinberg::kResultOk);
        Steinberg::Vst::ProcessSetup ps{};
        ps.processMode = Steinberg::Vst::kRealtime;
        ps.symbolicSampleSize = Steinberg::Vst::kSample32;
        ps.maxSamplesPerBlock = blk;
        ps.sampleRate = 48000.0;
        CHECK(mp.setupProcessing(ps) == Steinberg::kResultOk);
        CHECK(mp.setActive(true) == Steinberg::kResultOk);

        const int total = blk * 4;
        std::vector<float> s1L(total), s1R(total), s2L(total), s2R(total);
        fillTestAudio(s1L, s1R, total, 0);
        fillTestAudio(s2L, s2R, total, 1337); // independent waveform for track 2
        std::vector<float> o1L(blk), o1R(blk), o2L(blk), o2R(blk), mInL(blk), mInR(blk), mOutL(blk), mOutR(blk);

        auto runProcAt = [&](Steinberg::Vst::AudioEffect& fx, const float* inL, const float* inR,
                             float* outL, float* outR, int64_t projSample, SimpleParamChanges* pc) {
            Steinberg::Vst::AudioBusBuffers inBus{}, outBus{};
            float* inCh[2] = {const_cast<float*>(inL), const_cast<float*>(inR)};
            float* outCh[2] = {outL, outR};
            inBus.numChannels = 2;
            inBus.channelBuffers32 = inCh;
            outBus.numChannels = 2;
            outBus.channelBuffers32 = outCh;
            Steinberg::Vst::ProcessContext ctx{};
            ctx.state = Steinberg::Vst::ProcessContext::kPlaying;
            ctx.sampleRate = 48000.0;
            ctx.projectTimeSamples = projSample;
            Steinberg::Vst::ProcessData pd{};
            pd.processMode = Steinberg::Vst::kRealtime;
            pd.symbolicSampleSize = Steinberg::Vst::kSample32;
            pd.numSamples = blk;
            pd.numInputs = 1;
            pd.numOutputs = 1;
            pd.inputs = &inBus;
            pd.outputs = &outBus;
            pd.inputParameterChanges = pc;
            pd.processContext = &ctx;
            CHECK(fx.process(pd) == Steinberg::kResultOk);
        };

        // Block 0 (NULL OFF): warms Track 2's 4096-sample history while Master passes bit-exact
        runProcAt(tr1, s1L.data(), s1R.data(), o1L.data(), o1R.data(), 0, &p1);
        runProcAt(tr2, s2L.data(), s2R.data(), o2L.data(), o2R.data(), 0, &p2);
        for (int i = 0; i < blk; ++i) {
            mInL[i] = o1L[i] + 0.5f * o2L[i];
            mInR[i] = o1R[i] + 0.5f * o2R[i];
        }
        runProcAt(mp, mInL.data(), mInR.data(), mOutL.data(), mOutR.data(), 0, nullptr);
        CHECK(mOutL[0] == mInL[0] && mOutR[blk - 1] == mInR[blk - 1]);

        // Engage LIVE NULL (no bypass, no replay): Block 1 fades in (64 smp) and outputs exact 0.5*(s2[t]-s2[t-77])
        hub.setLiveNullEnabled(true);
        int maxU = 0;
        CHECK(hub.liveNullStats(maxU) == 1 && maxU == 77);
        runProcAt(tr1, s1L.data() + blk, s1R.data() + blk, o1L.data(), o1R.data(), blk, nullptr);
        runProcAt(tr2, s2L.data() + blk, s2R.data() + blk, o2L.data(), o2R.data(), blk, nullptr);
        for (int i = 0; i < blk; ++i) {
            mInL[i] = o1L[i] + 0.5f * o2L[i];
            mInR[i] = o1R[i] + 0.5f * o2R[i];
        }
        runProcAt(mp, mInL.data(), mInR.data(), mOutL.data(), mOutR.data(), blk, nullptr);
        for (int i = 64; i < blk; ++i) {
            const float expL = 0.5f * (s2L[blk + i] - s2L[blk + i - 77]);
            const float expR = 0.5f * (s2R[blk + i] - s2R[blk + i - 77]);
            CHECK(std::fabs(mOutL[i] - expL) < 1e-5f && std::fabs(mOutR[i] - expR) < 1e-5f);
        }
        CHECK(hub.liveNullRmsDb() > -40.0f);

        // Muting Track 2 (mixGain = 0) while Track 1 keeps playing -> exact 0.0f silence (free-running synth cancelled!)
        hub.channel(2).mixGain.store(0.0f);
        runProcAt(tr1, s1L.data() + 2 * blk, s1R.data() + 2 * blk, o1L.data(), o1R.data(), 2 * blk, nullptr);
        runProcAt(tr2, s2L.data() + 2 * blk, s2R.data() + 2 * blk, o2L.data(), o2R.data(), 2 * blk, nullptr);
        runProcAt(mp, o1L.data(), o1R.data(), mOutL.data(), mOutR.data(), 2 * blk, nullptr);
        for (int i = 0; i < blk; ++i) {
            CHECK(mOutL[i] == 0.0f && mOutR[i] == 0.0f);
        }

        // Disable NULL: fades smoothly back to bit-exact passthrough
        hub.setLiveNullEnabled(false);
        runProcAt(mp, mInL.data(), mInR.data(), mOutL.data(), mOutR.data(), 3 * blk, nullptr);
        for (int i = 64; i < blk; ++i) {
            CHECK(mOutL[i] == mInL[i] && mOutR[i] == mInR[i]);
        }

        CHECK(tr1.terminate() == Steinberg::kResultOk);
        CHECK(tr2.terminate() == Steinberg::kResultOk);
        CHECK(mp.terminate() == Steinberg::kResultOk);
    }

    // 18. Ping pick: linear-phase pre-ringing (Pro-Q 4 linear phase in a 9478 smp chain armed the old detector at
    //     7508 smp, 1970 early) must not stop the ping; a dry hit beats a slightly louder echo; a strong
    //     pre-ping tail before the declared latency is skipped.
    {
        struct Case { int manual; std::vector<std::pair<int, float>> ev; int expect; const char* label; };
        const std::vector<Case> cases = {
            {9478, {{7508, 0.40f}, {8200, -0.45f}, {9555, 1.0f}, {9556, -0.55f}, {10900, 0.3f}}, 9555, "pre-ring"},
            {1000, {{1000, 0.6f}, {1400, 0.7f}}, 1000, "dry + echo"},
            {3000, {{10, 0.5f}, {3000, 1.0f}}, 3000, "pre-ping tail"},
            {3000, {{10, 0.9f}, {3000, 1.0f}}, 3000, "loud pre-ping tail"},
            {3000, {{2000, 1.0f}, {2001, 0.3f}}, 2000, "over-reported latency"},
            {0, {{0, 1.0f}}, 0, "zero latency"},
        };
        for (const auto& c : cases) {
            hub.resetAll();
            PdcFixer::PdcFixerProcessor startProc;
            PdcFixer::PdcFixerProcessor endProc;
            setupProc(startProc);
            setupProc(endProc);
            SimpleParamChanges sParams;
            sParams.add(PdcFixer::kParamRole, 0.5);
            sParams.add(PdcFixer::kParamChannel, 0.0);
            SimpleParamChanges eParams;
            eParams.add(PdcFixer::kParamRole, 0.0);
            eParams.add(PdcFixer::kParamChannel, 0.0);
            eParams.add(PdcFixer::kParamManualLatency, static_cast<double>(c.manual) / PdcFixer::kMaxManualLatency);
            const int blk = 512;
            std::vector<float> zL(blk, 0.0f), zR(blk, 0.0f), oL(blk, 0.0f), oR(blk, 0.0f);
            runBlock(startProc, zL.data(), zR.data(), oL.data(), oR.data(), blk, &sParams);
            runBlock(endProc, zL.data(), zR.data(), oL.data(), oR.data(), blk, &eParams);
            SimpleParamChanges pingTrig;
            pingTrig.add(PdcFixer::kParamPing, 1.0);
            runBlock(endProc, zL.data(), zR.data(), oL.data(), oR.data(), blk, &pingTrig);
            runBlock(startProc, zL.data(), zR.data(), oL.data(), oR.data(), blk, nullptr);
            // the End's input from the impulse on: the chain's response
            for (int b = 0; b < 40 && hub.channel(1).pingInFlight.load(); ++b) {
                std::vector<float> L(blk, 0.0f), R(blk, 0.0f);
                for (const auto& e : c.ev) {
                    if (e.first >= b * blk && e.first < (b + 1) * blk) L[e.first - b * blk] = R[e.first - b * blk] = e.second;
                }
                runBlock(endProc, L.data(), R.data(), oL.data(), oR.data(), blk, nullptr);
            }
            if (hub.channel(1).measuredLatency.load() != c.expect) {
                std::cerr << "ping pick " << c.label << ": " << hub.channel(1).measuredLatency.load() << std::endl;
            }
            CHECK(!hub.channel(1).pingInFlight.load());
            CHECK(hub.channel(1).measuredLatency.load() == c.expect);
            CHECK(startProc.terminate() == Steinberg::kResultOk);
            CHECK(endProc.terminate() == Steinberg::kResultOk);
        }
    }

    // 19. Live null bus safety: NaN / huge residuals never blast the Master; with Master Control not running,
    //     tracks don't pile residuals up for its next block; after a history gap (bypass, ping, probe) a track
    //     waits until it has unreportedLat fresh samples instead of differencing against pre-gap audio.
    {
        hub.resetAll();
        float qL = 1.0f, qR = 0.0f;
        hub.addLiveNullSample(5, std::nanf(""), 1e30f);
        hub.consumeLiveNullSample(5, qL, qR);
        CHECK(qL == 0.0f && qR == PdcFixer::PdcHub::kNullMaxAbs);

        const int blk = 512;
        PdcFixer::PdcFixerProcessor tr;
        setupProc(tr);
        hub.channel(2).startCount.store(1);
        hub.channel(2).measuredLatency.store(77);
        hub.channel(2).mixGain.store(0.5f);
        SimpleParamChanges pEnd;
        pEnd.add(PdcFixer::kParamRole, 0.0);
        pEnd.add(PdcFixer::kParamPosition, 0.0);
        pEnd.add(PdcFixer::kParamChannel, 1.0 / static_cast<double>(PdcFixer::kMaxChannels - 1));  // ch 2
        PdcFixer::PdcMasterProcessor mp;
        CHECK(mp.initialize(nullptr) == Steinberg::kResultOk);
        Steinberg::Vst::ProcessSetup ps{};
        ps.processMode = Steinberg::Vst::kRealtime;
        ps.symbolicSampleSize = Steinberg::Vst::kSample32;
        ps.maxSamplesPerBlock = blk;
        ps.sampleRate = 48000.0;
        CHECK(mp.setupProcessing(ps) == Steinberg::kResultOk);
        CHECK(mp.setActive(true) == Steinberg::kResultOk);

        const int blocks = 16;
        std::vector<float> sL(blk * blocks), sR(blk * blocks);
        fillTestAudio(sL, sR, blk * blocks, 4242);
        std::vector<float> oL(blk), oR(blk), zL(blk, 0.0f), zR(blk, 0.0f), mL(blk), mR(blk);
        int b = 0;
        auto track = [&](SimpleParamChanges* pc) {
            runBlock(tr, sL.data() + b * blk, sR.data() + b * blk, oL.data(), oR.data(), blk, pc);
            ++b;
        };
        auto master = [&]() {
            Steinberg::Vst::AudioBusBuffers inBus{}, outBus{};
            float* inCh[2] = {zL.data(), zR.data()};
            float* outCh[2] = {mL.data(), mR.data()};
            inBus.numChannels = outBus.numChannels = 2;
            inBus.channelBuffers32 = inCh;
            outBus.channelBuffers32 = outCh;
            Steinberg::Vst::ProcessData pd{};
            pd.processMode = Steinberg::Vst::kRealtime;
            pd.symbolicSampleSize = Steinberg::Vst::kSample32;
            pd.numSamples = blk;
            pd.numInputs = pd.numOutputs = 1;
            pd.inputs = &inBus;
            pd.outputs = &outBus;
            CHECK(mp.process(pd) == Steinberg::kResultOk);
        };

        hub.setLiveNullEnabled(true);
        track(&pEnd);
        for (int k = 0; k < 8; ++k) track(nullptr);  // Master Control not running: nothing may pile up
        master();
        for (int i = 0; i < blk; ++i) CHECK(mL[i] == 0.0f && mR[i] == 0.0f);

        track(nullptr);  // Master ran: the track writes again
        master();
        bool any = false;
        for (int i = 64; i < blk; ++i) {
            const int t = (b - 1) * blk + i;
            CHECK(std::fabs(mL[i] - 0.5f * (sL[t] - sL[t - 77])) < 1e-5f);
            any = any || mL[i] != 0.0f;
        }
        CHECK(any);

        SimpleParamChanges pBypass;
        pBypass.add(PdcFixer::kParamRole, 1.0);  // A/B bypass for one block: a gap in the track's history
        track(&pBypass);
        master();
        SimpleParamChanges pBack;
        pBack.add(PdcFixer::kParamRole, 0.0);
        track(&pBack);
        master();
        for (int i = 0; i < 77; ++i) CHECK(mL[i] == 0.0f && mR[i] == 0.0f);  // no pre-gap audio
        const int t0 = (b - 1) * blk;
        for (int i = 77; i < blk; ++i) CHECK(std::fabs(mL[i] - 0.5f * (sL[t0 + i] - sL[t0 + i - 77])) < 1e-5f);

        hub.setLiveNullEnabled(false);
        hub.channel(2).startCount.store(0);
        CHECK(tr.terminate() == Steinberg::kResultOk);
        CHECK(mp.terminate() == Steinberg::kResultOk);
    }

    // 20. Live null timeline: residuals of tracks with different PDC meet at the Master like the mix does.
    //     Track A (ch 1, 77 smp unreported, gain 0.5) reaches the Master 300 smp after Track B (ch 2, 50 smp
    //     unreported, gain 1): Master must output 0.5 * resA(T - 300) + resB(T). When A's delay changes, the
    //     residuals already ahead with the old delay are dropped (one silent block), never mixed misaligned.
    {
        hub.resetAll();
        const int blk = 512;
        const int blocks = 8;
        struct Trk { int ch; int unrep; float gain; int delay; std::vector<float> L, R; };
        std::vector<Trk> trk = {{1, 77, 0.5f, 300, {}, {}}, {2, 50, 1.0f, 0, {}, {}}};
        std::vector<std::unique_ptr<PdcFixer::PdcFixerProcessor>> procs;
        std::vector<SimpleParamChanges> setup(trk.size());
        for (size_t k = 0; k < trk.size(); ++k) {
            trk[k].L.resize(blk * blocks);
            trk[k].R.resize(blk * blocks);
            fillTestAudio(trk[k].L, trk[k].R, blk * blocks, 777 * static_cast<int>(k + 1));
            procs.emplace_back(new PdcFixer::PdcFixerProcessor());
            setupProc(*procs.back());
            auto& sl = hub.channel(trk[k].ch);
            sl.startCount.store(1);
            sl.measuredLatency.store(trk[k].unrep);
            sl.mixGain.store(trk[k].gain);
            sl.nullDelay.store(trk[k].delay);
            setup[k].add(PdcFixer::kParamRole, 0.0);
            setup[k].add(PdcFixer::kParamPosition, 0.0);
            setup[k].add(PdcFixer::kParamChannel, static_cast<double>(trk[k].ch - 1) / (PdcFixer::kMaxChannels - 1));
        }
        PdcFixer::PdcMasterProcessor mp;
        CHECK(mp.initialize(nullptr) == Steinberg::kResultOk);
        Steinberg::Vst::ProcessSetup ps{};
        ps.processMode = Steinberg::Vst::kRealtime;
        ps.symbolicSampleSize = Steinberg::Vst::kSample32;
        ps.maxSamplesPerBlock = blk;
        ps.sampleRate = 48000.0;
        CHECK(mp.setupProcessing(ps) == Steinberg::kResultOk);
        CHECK(mp.setActive(true) == Steinberg::kResultOk);
        std::vector<float> oL(blk), oR(blk), zL(blk, 0.0f), zR(blk, 0.0f), mL(blk), mR(blk);
        auto master = [&]() {
            Steinberg::Vst::AudioBusBuffers inBus{}, outBus{};
            float* inCh[2] = {zL.data(), zR.data()};
            float* outCh[2] = {mL.data(), mR.data()};
            inBus.numChannels = outBus.numChannels = 2;
            inBus.channelBuffers32 = inCh;
            outBus.channelBuffers32 = outCh;
            Steinberg::Vst::ProcessData pd{};
            pd.processMode = Steinberg::Vst::kRealtime;
            pd.symbolicSampleSize = Steinberg::Vst::kSample32;
            pd.numSamples = blk;
            pd.numInputs = pd.numOutputs = 1;
            pd.inputs = &inBus;
            pd.outputs = &outBus;
            CHECK(mp.process(pd) == Steinberg::kResultOk);
        };
        auto pass = [&](int b) {  // one audio callback: every track, then the Master
            for (size_t k = 0; k < trk.size(); ++k) {
                runBlock(*procs[k], trk[k].L.data() + b * blk, trk[k].R.data() + b * blk, oL.data(), oR.data(), blk,
                         b == 0 ? &setup[k] : nullptr);
            }
            master();
        };
        // residual of track k at its time t (emitted from `from` on with delay d), as seen at Master time T
        auto expect = [&](int T, const std::vector<int>& from, const std::vector<int>& d) {
            float v = 0.0f;
            for (size_t k = 0; k < trk.size(); ++k) {
                const int t = T - d[k];
                if (t >= from[k] && t - trk[k].unrep >= 0) v += trk[k].gain * (trk[k].L[t] - trk[k].L[t - trk[k].unrep]);
            }
            return v;
        };

        pass(0);  // NULL off: histories warm up, Master's timeline starts
        hub.setLiveNullEnabled(true);
        double energy = 0.0;
        for (int b = 1; b < 5; ++b) {
            pass(b);
            for (int i = (b == 1 ? 64 : 0); i < blk; ++i) {  // first 64 samples: NULL fade-in
                const float e = expect(b * blk + i, {blk, blk}, {300, 0});
                CHECK(std::fabs(mL[i] - e) < 1e-5f);
                energy += static_cast<double>(e) * e;
            }
        }
        CHECK(energy > 1e-3);

        hub.channel(1).nullDelay.store(100);  // A's latency picture changed (e.g. after PING ALL)
        pass(5);
        for (int i = 0; i < blk; ++i) CHECK(mL[i] == 0.0f && mR[i] == 0.0f);  // old-delay residuals dropped
        pass(6);
        for (int i = 0; i < blk; ++i) {
            // B keeps writing from block 6 on (block 5's writes were cleared); A restarts with the new delay
            CHECK(std::fabs(mL[i] - expect(6 * blk + i, {6 * blk, 6 * blk}, {100, 0})) < 1e-5f);
        }

        hub.setLiveNullEnabled(false);
        for (auto& pr : procs) CHECK(pr->terminate() == Steinberg::kResultOk);
        for (const auto& t : trk) hub.channel(t.ch).startCount.store(0);
        CHECK(mp.terminate() == Steinberg::kResultOk);
    }

    // 21. Version check (v0.3.2): every listener reports its running build in "Listener Version" whatever
    //     value Live restored, and the Control's footer shows its own version next to the credits, in orange
    //     with what doesn't match when the Remote Script or a track's listeners are on another version.
    {
        static_assert(PdcFixer::versionCodeFrom("0.3.1") == 301, "version code");
        static_assert(PdcFixer::versionCodeFrom("12.34.56") == 123456, "version code");
        const double vNorm = static_cast<double>(PdcFixer::kVersionCode) / PdcFixer::kMaxVersionCode;

        // Processor: published on the first process() call (even with no audio), once, and again after a write
        PdcFixer::PdcFixerProcessor proc;
        setupProc(proc);
        auto flush = [&](SimpleParamChanges* in, RecordingChanges& out) {
            Steinberg::Vst::ProcessData data{};
            data.processMode = Steinberg::Vst::kRealtime;
            data.symbolicSampleSize = Steinberg::Vst::kSample32;
            data.inputParameterChanges = in;
            data.outputParameterChanges = &out;
            CHECK(proc.process(data) == Steinberg::kResultOk);
        };
        RecordingChanges o1, o2, o3;
        flush(nullptr, o1);
        CHECK(o1.sent(PdcFixer::kParamListenerVersion).size() == 1);
        CHECK(std::llround(o1.sent(PdcFixer::kParamListenerVersion)[0] * PdcFixer::kMaxVersionCode) ==
              PdcFixer::kVersionCode);
        flush(nullptr, o2);
        CHECK(o2.sent(PdcFixer::kParamListenerVersion).empty());
        SimpleParamChanges stale;  // Live restoring the value an older build saved
        stale.add(PdcFixer::kParamListenerVersion, 301.0 / PdcFixer::kMaxVersionCode);
        flush(&stale, o3);
        CHECK(o3.sent(PdcFixer::kParamListenerVersion).size() == 1 &&
              o3.sent(PdcFixer::kParamListenerVersion)[0] == vNorm);

        // Controller: defaults to the build's code and re-asserts it when Live restores the component state
        VecStream st;
        CHECK(proc.getState(&st) == Steinberg::kResultOk);
        st.rewind();
        Steinberg::IPtr<Steinberg::Vst::HostApplication> host = Steinberg::owned(new Steinberg::Vst::HostApplication());
        auto* ctrl = new PdcFixer::PdcFixerController();
        CHECK(ctrl->initialize(host.get()) == Steinberg::kResultOk);
        CHECK(std::llround(ctrl->getParamNormalized(PdcFixer::kParamListenerVersion) * PdcFixer::kMaxVersionCode) ==
              PdcFixer::kVersionCode);
        ctrl->setParamNormalized(PdcFixer::kParamListenerVersion, 301.0 / PdcFixer::kMaxVersionCode);
        CHECK(ctrl->setComponentState(&st) == Steinberg::kResultOk);
        CHECK(ctrl->getParamNormalized(PdcFixer::kParamListenerVersion) == vNorm);
        CHECK(ctrl->terminate() == Steinberg::kResultOk);
        ctrl->release();
        CHECK(proc.terminate() == Steinberg::kResultOk);

        // Control footer
        struct TextCtx final : public PdcFixer::IDrawContext {
            struct Item { std::string text; PdcFixer::UiColor col; };
            std::vector<Item> texts;
            void fillRect(float, float, float, float, PdcFixer::UiColor) override {}
            void strokeRect(float, float, float, float, PdcFixer::UiColor, float) override {}
            void drawLine(float, float, float, float, PdcFixer::UiColor, float) override {}
            void fillPolygon(const PdcFixer::UiPoint*, size_t, PdcFixer::UiColor) override {}
            void strokePolyline(const PdcFixer::UiPoint*, size_t, PdcFixer::UiColor, float) override {}
            void drawText(const std::string& t, float, float, float, float, float, bool, PdcFixer::UiColor c,
                          PdcFixer::TextAlign) override {
                texts.push_back({t, c});
            }
            float measureTextWidth(const std::string& t, float fs, bool) override {
                return static_cast<float>(t.size()) * fs * 0.6f;
            }
            const Item* find(const std::string& prefix) const {
                for (const auto& it : texts) {
                    if (it.text.compare(0, prefix.size(), prefix) == 0) return &it;
                }
                return nullptr;
            }
            int count(const std::string& t) const {
                return static_cast<int>(std::count_if(texts.begin(), texts.end(),
                                                      [&](const Item& it) { return it.text == t; }));
            }
        };
        auto sameCol = [](PdcFixer::UiColor a, PdcFixer::UiColor b) {
            return a.r == b.r && a.g == b.g && a.b == b.b && a.a == b.a;
        };
        const std::string own = std::string("v") + PDCFIXER_VERSION_STR;
        auto ring = std::make_shared<PdcFixer::MasterSpectrumRing>();
        PdcFixer::MasterUiController ui(ring);
        std::vector<PdcFixer::TrackLatencyRow> rows(3);
        for (int i = 0; i < 3; ++i) {
            rows[static_cast<size_t>(i)].trackId = i + 1;
            rows[static_cast<size_t>(i)].name = "T" + std::to_string(i + 1);
            rows[static_cast<size_t>(i)].type = "PING";
            rows[static_cast<size_t>(i)].listenerVersion = PdcFixer::kVersionCode;
        }
        rows[2].type = "NONE";
        rows[2].listenerVersion = -1;  // no listener: nothing to compare
        ui.setRowsForTest(rows);
        ui.setScriptVersionForTest(PDCFIXER_VERSION_STR);
        {
            TextCtx c;
            ui.paint(c);
            const auto* credit = c.find("fixed by HL");
            const auto* ver = c.find(own);
            CHECK(credit && ver && ver->text == own && sameCol(ver->col, credit->col));
            CHECK(c.find("HL-Plugins") != nullptr && c.count("OLD") == 0 && c.count("PING") == 2);
        }
        rows[1].listenerVersion = 0;  // a listener saved before v0.3.2
        ui.setRowsForTest(rows);
        {
            TextCtx c;
            ui.paint(c);
            const auto* credit = c.find("fixed by HL");
            const auto* ver = c.find(own);
            CHECK(credit && ver && ver->text == own + " - 1 track with old listeners" && !sameCol(ver->col, credit->col));
            CHECK(c.count("OLD") == 1 && c.count("PING") == 1);
        }
        ui.setScriptVersionForTest("0.0.1");  // Remote Script from another install: reported first
        {
            TextCtx c;
            ui.paint(c);
            const auto* ver = c.find(own);
            CHECK(ver && ver->text == own + " - Remote Script v0.0.1: run the installer");
        }
    }

    std::cout << "ALL PDCFIXER VST3 NULL AUDIO & PHASE-SHIFT TESTS PASSED (0.0f BIT-EXACT, 0.0 rad)!" << std::endl;
    return 0;
}
