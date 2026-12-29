#include "harness.h"

#include "master/pdc_master_controller.h"

#include <fstream>
#include <iterator>
#include <string>

using namespace pdc_test;

// State migration and UI-thread latency notification tests.

// The tests open no window: stands in for src/platform/pdc_view_*.
namespace PdcFixer {
Steinberg::IPlugView* createMasterView(std::shared_ptr<MasterUiController>) { return nullptr; }
} // namespace PdcFixer

namespace {

// V-2: Bypass / Delay Mode reach the Remote Script with the Control window closed, but only from a host that plays.
void runHeadlessStateTest() {
    auto& hub = PdcFixer::PdcHub::instance();
    hub.resetAll();
#ifdef _WIN32
    const char* temp = std::getenv("TEMP");
    const std::string dir = std::string(temp ? temp : ".") + "\\pdcfixer_headless_test";
    const std::string req = dir + "\\req.json";
    const char* prev = std::getenv("PDCFIXER_IPC_DIR");
    const std::string prevStr = prev ? prev : "";
    ::_putenv_s("PDCFIXER_IPC_DIR", dir.c_str());
#else
    const std::string dir = "/tmp/pdcfixer_headless_test";
    const std::string req = dir + "/req.json";
    const char* prev = std::getenv("PDCFIXER_IPC_DIR");
    const std::string prevStr = prev ? prev : "";
    ::setenv("PDCFIXER_IPC_DIR", dir.c_str(), 1);
#endif
    std::remove(req.c_str());
    auto readReq = [&]() {
        std::ifstream f(req, std::ios::binary);
        std::string s((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        return s;
    };
    {
        PdcFixer::PdcMasterController ctl;
        CHECK(ctl.initialize(nullptr) == Steinberg::kResultOk);
        CHECK(!ctl.statePending());
        const uint64_t late = ~static_cast<uint64_t>(0);
        ctl.setParamNormalized(PdcFixer::kMasterParamShowOrig, 0.0);  // display only
        ctl.setParamNormalized(PdcFixer::kMasterParamBypass, 0.0);    // no change
        CHECK(!ctl.statePending());
        ctl.setParamNormalized(PdcFixer::kMasterParamBypass, 1.0);
        ctl.setParamNormalized(PdcFixer::kMasterParamMode, 1.0);
        CHECK(ctl.statePending());
        CHECK(!ctl.pollPendingState(late) && readReq().empty());  // no audio: a scanner, or a set still loading
        hub.advanceMasterFreePos(512);
        CHECK(!ctl.pollPendingState(0) && readReq().empty());      // still settling
        CHECK(ctl.pollPendingState(late) && !ctl.statePending());
        const std::string s = readReq();
        CHECK(s.find("\"cmd\":\"scan\"") != std::string::npos && s.find("\"bypass\":1") != std::string::npos);
        CHECK(s.find("\"mode\":1") != std::string::npos && s.find("\"ts\":") != std::string::npos);
        ctl.setParamNormalized(PdcFixer::kMasterParamBypass, 0.0);
        CHECK(ctl.statePending());
        CHECK(ctl.terminate() == Steinberg::kResultOk);
        CHECK(!ctl.statePending());
    }
    std::remove(req.c_str());
#ifdef _WIN32
    ::_putenv_s("PDCFIXER_IPC_DIR", prevStr.c_str());
#else
    if (prev) ::setenv("PDCFIXER_IPC_DIR", prevStr.c_str(), 1);
    else ::unsetenv("PDCFIXER_IPC_DIR");
#endif
}

} // namespace

void runStateLatencyTests() {
    runHeadlessStateTest();
    auto& hub = PdcFixer::PdcHub::instance();
    hub.resetAll();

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

    // 23. Latency-change hysteresis (P1-2): rapid parameter bursts coalesce into ONE restartComponent call,
    //     transient bounces back to the committed latency trigger ZERO restarts, and playback enforces a
    //     1000 ms cooldown (2000 ms for +/-1 sample jitter) so Live never glitches mid-playback.
    {
        hub.resetAll();
        Steinberg::IPtr<Steinberg::Vst::HostApplication> host = Steinberg::owned(new Steinberg::Vst::HostApplication());
        auto* proc = new PdcFixer::PdcFixerProcessor();
        auto* ctrl = new PdcFixer::PdcFixerController();
        CHECK(proc->initialize(host.get()) == Steinberg::kResultOk);
        CHECK(ctrl->initialize(host.get()) == Steinberg::kResultOk);
        RecordingComponentHandler handler;
        CHECK(ctrl->setComponentHandler(&handler) == Steinberg::kResultOk);
        CHECK(proc->connect(ctrl) == Steinberg::kResultOk);
        CHECK(ctrl->connect(proc) == Steinberg::kResultOk);
        Steinberg::Vst::ProcessSetup setup{};
        setup.processMode = Steinberg::Vst::kRealtime;
        setup.symbolicSampleSize = Steinberg::Vst::kSample32;
        setup.maxSamplesPerBlock = 512;
        setup.sampleRate = 48000.0;
        CHECK(proc->setupProcessing(setup) == Steinberg::kResultOk);
        CHECK(proc->setActive(true) == Steinberg::kResultOk);

        std::vector<float> zL(128, 0.0f), zR(128, 0.0f), oL(128, 0.0f), oR(128, 0.0f);
        auto setAlign = [&](int smp, bool playing) {
            SimpleParamChanges p;
            p.add(PdcFixer::kParamPosition, 1.0);
            p.add(PdcFixer::kParamDirectDelay, static_cast<double>(smp) / PdcFixer::kMaxDelaySamples);
            runBlock(*proc, zL.data(), zR.data(), oL.data(), oR.data(), 128, &p, playing);
            PdcFixer::DelayBufferService::instance().serviceNow();
            runBlock(*proc, zL.data(), zR.data(), oL.data(), oR.data(), 128, nullptr, playing);
        };

        // First commit happens immediately
        setAlign(100, false);
        ctrl->pollLatency(1000);
        CHECK(handler.restarts == 1);

        // Burst of 3 rapid changes within 40 ms while stopped -> must coalesce into ONE restart after 80 ms settle
        setAlign(200, false);
        ctrl->pollLatency(1010);
        setAlign(300, false);
        ctrl->pollLatency(1030);
        setAlign(400, false);
        ctrl->pollLatency(1050);
        CHECK(handler.restarts == 1); // still settling
        ctrl->pollLatency(1120);
        CHECK(handler.restarts == 1); // 70 ms since last change < 80 ms settle
        ctrl->pollLatency(1135);
        CHECK(handler.restarts == 2); // settled -> exactly 1 coalesced restart!

        // Transient bounce 400 -> 0 -> 400 within settle window -> ZERO restarts
        setAlign(0, false);
        ctrl->pollLatency(1200);
        setAlign(400, false);
        ctrl->pollLatency(1220);
        ctrl->pollLatency(2000);
        CHECK(handler.restarts == 2 && !ctrl->hasPendingLatencyChange());

        // Playback cooldown: large change during playback waits 1000 ms since last commit (1135 -> 2135)
        setAlign(600, true);
        ctrl->pollLatency(1500);
        ctrl->pollLatency(2000);
        CHECK(handler.restarts == 2); // blocked by playback cooldown
        ctrl->pollLatency(2140);
        CHECK(handler.restarts == 3); // cooldown elapsed -> committed

        // +/-1 sample jitter during playback waits 2 * kPlayCooldownMs (2000 ms: 2140 -> 4140)
        setAlign(601, true);
        ctrl->pollLatency(3200);
        CHECK(handler.restarts == 3); // still held despite >1000 ms
        ctrl->pollLatency(4150);
        CHECK(handler.restarts == 4);

        CHECK(proc->disconnect(ctrl) == Steinberg::kResultOk);
        CHECK(ctrl->disconnect(proc) == Steinberg::kResultOk);
        CHECK(ctrl->terminate() == Steinberg::kResultOk);
        CHECK(proc->terminate() == Steinberg::kResultOk);
        ctrl->release();
        proc->release();
    }
}
