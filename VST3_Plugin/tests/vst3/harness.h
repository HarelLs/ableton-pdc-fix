#pragma once

// Shared helpers for the VST3 host-level tests (hand-rolled host: param queues, block runner, signals).
#include "master/pdc_fft.h"
#include "core/pdc_hub.h"
#include "core/pdc_ids.h"
#include "master/pdc_master_processor.h"
#include "master/pdc_master_ui.h"
#include "listener/pdc_processor.h"
#include "listener/pdc_controller.h"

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


namespace pdc_test {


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

inline void runBlock(PdcFixer::PdcFixerProcessor& proc, float* inL, float* inR, float* outL, float* outR,
              int n, SimpleParamChanges* params, bool playing);

// Runs `total` samples through `proc` in `block`-sized chunks; params are applied on the first block.
inline void runSignal(PdcFixer::PdcFixerProcessor& proc, const std::vector<float>& inL, const std::vector<float>& inR,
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

inline void fillTestAudio(std::vector<float>& L, std::vector<float>& R, int n, int sampleOffset) {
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

inline void runBlock(PdcFixer::PdcFixerProcessor& proc,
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

inline void assertExactNull(const std::vector<float>& a, const std::vector<float>& b, const char* label) {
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

inline void setupProc(PdcFixer::PdcFixerProcessor& proc, double sampleRate = 48000.0) {
    CHECK(proc.initialize(nullptr) == Steinberg::kResultOk);
    Steinberg::Vst::ProcessSetup setup{};
    setup.processMode = Steinberg::Vst::kRealtime;
    setup.symbolicSampleSize = Steinberg::Vst::kSample32;
    setup.maxSamplesPerBlock = 2048;
    setup.sampleRate = sampleRate;
    CHECK(proc.setupProcessing(setup) == Steinberg::kResultOk);
    CHECK(proc.setActive(true) == Steinberg::kResultOk);
}


} // namespace pdc_test

void runListenerAudioTests();
void runPingProbeTests();
void runStateLatencyTests();
void runMasterUiTests();
void runLiveNullTests();
void runNullOracleTests();
