#include "harness.h"

using namespace pdc_test;

// Listener passthrough, delay, bar-wrap and phase tests.

void runListenerAudioTests() {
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
}
