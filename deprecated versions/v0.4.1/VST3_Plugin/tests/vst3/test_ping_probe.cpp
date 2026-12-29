#include "harness.h"

using namespace pdc_test;

// Ping measurement and sidechain probe tests.

void runPingProbeTests() {
    auto& hub = PdcFixer::PdcHub::instance();
    hub.resetAll();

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
        // the End keeps listening for a stronger arrival until a whole probe at the largest plausible latency
        // (declared + kMaxPingUnreported + kProbeLen) has come in
        CHECK(hub.channel(1).pingInFlight.load());
        for (int b = 0; b < 4; ++b) {
            runBlock(endProc, silL.data(), silR.data(), outL.data(), outR.data(), 512, nullptr);
        }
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

    // 14a. Channels are numbered by track position: a track that moves keeps its own ping result and never
    //      inherits the one stored by the track that had the number before.
    {
        hub.resetAll();
        PdcFixer::PdcFixerProcessor a, b;
        setupProc(a);
        setupProc(b);
        std::vector<float> zL(256, 0.0f), zR(256, 0.0f), oL(256, 0.0f), oR(256, 0.0f);
        auto run = [&](PdcFixer::PdcFixerProcessor& p, SimpleParamChanges* c) {
            runBlock(p, zL.data(), zR.data(), oL.data(), oR.data(), 256, c);
        };
        auto chan = [](int ch) {
            SimpleParamChanges c;
            c.add(PdcFixer::kParamChannel, static_cast<double>(ch - 1) / (PdcFixer::kMaxChannels - 1));
            return c;
        };
        // a's set was saved with a 300-sample ping result on channel 1
        hub.channel(1).startCount.store(1);
        hub.channel(2).startCount.store(1);
        hub.channel(1).measuredLatency.store(300);
        VecStream saved;
        CHECK(a.getState(&saved) == Steinberg::kResultOk);
        saved.seek(0, Steinberg::IBStream::kIBSeekSet, nullptr);
        hub.channel(1).measuredLatency.store(-1);
        CHECK(a.setState(&saved) == Steinberg::kResultOk);
        auto two = chan(2);
        run(b, &two);
        run(a, nullptr);
        CHECK(a.getLatencySamples() == 300);
        CHECK(b.getLatencySamples() == 0);
        // the two tracks swap places
        auto aTo2 = chan(2);
        auto bTo1 = chan(1);
        run(a, &aTo2);
        run(b, &bTo1);
        run(a, nullptr);
        CHECK(a.getLatencySamples() == 300);
        CHECK(b.getLatencySamples() == 0);
        CHECK(a.terminate() == Steinberg::kResultOk);
        CHECK(b.terminate() == Steinberg::kResultOk);
        hub.resetAll();
    }

    // 14b. A ping whose End stops running is given up after 15 s instead of muting every track for good
    {
        hub.resetAll();
        PdcFixer::PdcFixerProcessor other;
        setupProc(other);
        hub.channel(5).pingRequested.store(true);
        std::vector<float> inL(4800, 0.5f), inR(4800, 0.5f), oL(4800, 0.0f), oR(4800, 0.0f);
        for (int b = 0; b < 160; ++b) {
            runBlock(other, inL.data(), inR.data(), oL.data(), oR.data(), 4800, nullptr);
        }
        CHECK(!hub.isAnyPingInFlight());
        CHECK(oL[4799] == 0.5f);
        CHECK(other.terminate() == Steinberg::kResultOk);
        hub.resetAll();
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

    // 22. End-to-end MLS GCC-PHAT ping (P1-4): Chain Start transmits the 512-sample MLS burst across arbitrary
    //     block sizes; Chain End locks onto exact sample latency through a quiet (-24 dB) saturated chain AND
    //     fails closed (keeping LOM latency, pingConfidence < 50) on a frequency-dependent all-pass chain.
    {
        auto runMlsChain = [&](int manualLat, int blk, auto&& chainFn, int& outMeas, int& outConf, int& outDisp,
                               Steinberg::uint32& outPdc) {
            hub.resetAll();
            PdcFixer::PdcFixerProcessor startProc;
            PdcFixer::PdcFixerProcessor endProc;
            setupProc(startProc);
            setupProc(endProc);
            SimpleParamChanges sParams, eParams;
            sParams.add(PdcFixer::kParamRole, 0.5);
            sParams.add(PdcFixer::kParamChannel, 0.0);
            eParams.add(PdcFixer::kParamRole, 0.0);
            eParams.add(PdcFixer::kParamChannel, 0.0);
            eParams.add(PdcFixer::kParamManualLatency, static_cast<double>(manualLat) / PdcFixer::kMaxManualLatency);
            std::vector<float> zL(blk, 0.0f), zR(blk, 0.0f), sL(blk), sR(blk), cL(blk), cR(blk), oL(blk), oR(blk);
            runBlock(startProc, zL.data(), zR.data(), oL.data(), oR.data(), blk, &sParams);
            runBlock(endProc, zL.data(), zR.data(), oL.data(), oR.data(), blk, &eParams);
            SimpleParamChanges trig;
            trig.add(PdcFixer::kParamPing, 1.0);
            runBlock(endProc, zL.data(), zR.data(), oL.data(), oR.data(), blk, &trig);
            for (int b = 0; b < 80 && (b == 0 || hub.channel(1).pingInFlight.load()); ++b) {
                runBlock(startProc, zL.data(), zR.data(), sL.data(), sR.data(), blk, nullptr);
                chainFn(sL, sR, cL, cR);
                runBlock(endProc, cL.data(), cR.data(), oL.data(), oR.data(), blk, nullptr);
            }
            CHECK(!hub.channel(1).pingInFlight.load());
            // One more block so End updates reportedPdc_
            runBlock(endProc, zL.data(), zR.data(), oL.data(), oR.data(), blk, nullptr);
            outMeas = hub.channel(1).measuredLatency.load();
            outConf = hub.channel(1).pingConfidence.load();
            outDisp = hub.channel(1).pingDispersion.load();
            outPdc = endProc.getLatencySamples();
            CHECK(startProc.terminate() == Steinberg::kResultOk);
            CHECK(endProc.terminate() == Steinberg::kResultOk);
        };

        // Case A: 64-sample blocks (MLS spans 8 blocks!), -24 dB quiet saturated chain with 88 smp hidden latency
        std::vector<float> dlyBuf(88, 0.0f);
        size_t dlyPos = 0;
        int meas = -1, conf = -1, disp = 0;
        Steinberg::uint32 pdc = 0;
        runMlsChain(0, 64, [&](const std::vector<float>& inL, const std::vector<float>& inR,
                               std::vector<float>& outL, std::vector<float>& outR) {
            for (size_t i = 0; i < inL.size(); ++i) {
                const float y = dlyBuf[dlyPos];
                dlyBuf[dlyPos] = 0.06f * std::tanh(4.0f * inL[i]); // peak ~0.045 < 0.05 PingPick threshold!
                dlyPos = (dlyPos + 1) % dlyBuf.size();
                outL[i] = outR[i] = y;
                (void)inR;
            }
        }, meas, conf, disp, pdc);
        CHECK(meas == 88 && conf >= 80 && disp <= 1 && pdc == 88);

        // Case B: Frequency-dependent 16-stage all-pass chain + 77 smp bulk delay -> marks VAR (conf < 50,
        //         disp >= 3, varBandMask != 0) while STILL compensating the bulk unreported latency!
        constexpr int kStages = 16;
        float x1[kStages] = {}, y1[kStages] = {};
        std::vector<float> bulkBuf(77, 0.0f);
        size_t bulkPos = 0;
        runMlsChain(0, 128, [&](const std::vector<float>& inL, const std::vector<float>&,
                                std::vector<float>& outL, std::vector<float>& outR) {
            for (size_t i = 0; i < inL.size(); ++i) {
                float s = bulkBuf[bulkPos];
                bulkBuf[bulkPos] = inL[i];
                bulkPos = (bulkPos + 1) % bulkBuf.size();
                for (int st = 0; st < kStages; ++st) {
                    const float y = -0.72f * s + x1[st] + 0.72f * y1[st];
                    x1[st] = s;
                    y1[st] = y;
                    s = y;
                }
                outL[i] = outR[i] = s;
            }
        }, meas, conf, disp, pdc);
        CHECK(conf >= 0 && conf < 50 && disp >= 3 && (hub.channel(1).pingVarBands.load() & 0x3) != 0);
        CHECK(meas >= 77 && meas <= 90 && pdc == static_cast<Steinberg::uint32>(meas));

        // Case C: High sample rates (192 kHz & 384 kHz) with > 96,000 samples of declared latency (110,000 smp)
        // must NOT hit the old 96,000-sample ping timeout!
        for (double sr : {44100.0, 96000.0, 192000.0, 384000.0}) {
            hub.resetAll();
            PdcFixer::PdcFixerProcessor sProc, eProc;
            setupProc(sProc, sr);
            setupProc(eProc, sr);
            const int decl = (sr >= 192000.0) ? 110000 : 1000;
            const int unrep = 65;
            const int totalLat = decl + unrep;
            SimpleParamChanges sp, ep;
            sp.add(PdcFixer::kParamRole, 0.5);
            sp.add(PdcFixer::kParamChannel, 0.0);
            ep.add(PdcFixer::kParamRole, 0.0);
            ep.add(PdcFixer::kParamChannel, 0.0);
            ep.add(PdcFixer::kParamManualLatency, static_cast<double>(decl) / PdcFixer::kMaxManualLatency);
            const int b = 512;
            std::vector<float> zL(b, 0.0f), zR(b, 0.0f), sL(b), sR(b), oL(b), oR(b);
            std::vector<float> ringL(static_cast<size_t>(totalLat), 0.0f);
            size_t rp = 0;
            auto runAtSr = [&](PdcFixer::PdcFixerProcessor& fx, const float* iL, const float* iR,
                               float* outL, float* outR, SimpleParamChanges* pc) {
                Steinberg::Vst::AudioBusBuffers inBus{}, outBus{};
                float* inCh[2] = {const_cast<float*>(iL), const_cast<float*>(iR)};
                float* outCh[2] = {outL, outR};
                inBus.numChannels = outBus.numChannels = 2;
                inBus.channelBuffers32 = inCh;
                outBus.channelBuffers32 = outCh;
                Steinberg::Vst::ProcessContext ctx{};
                ctx.sampleRate = sr;
                Steinberg::Vst::ProcessData pd{};
                pd.processMode = Steinberg::Vst::kRealtime;
                pd.symbolicSampleSize = Steinberg::Vst::kSample32;
                pd.numSamples = b;
                pd.numInputs = pd.numOutputs = 1;
                pd.inputs = &inBus;
                pd.outputs = &outBus;
                pd.inputParameterChanges = pc;
                pd.processContext = &ctx;
                CHECK(fx.process(pd) == Steinberg::kResultOk);
            };
            runAtSr(sProc, zL.data(), zR.data(), oL.data(), oR.data(), &sp);
            runAtSr(eProc, zL.data(), zR.data(), oL.data(), oR.data(), &ep);
            SimpleParamChanges trig;
            trig.add(PdcFixer::kParamPing, 1.0);
            runAtSr(eProc, zL.data(), zR.data(), oL.data(), oR.data(), &trig);
            std::vector<float> cL(b), cR(b);
            for (int blkIdx = 0; blkIdx < 300 && (blkIdx == 0 || hub.channel(1).pingInFlight.load()); ++blkIdx) {
                runAtSr(sProc, zL.data(), zR.data(), sL.data(), sR.data(), nullptr);
                for (int i = 0; i < b; ++i) {
                    const float y = ringL[rp];
                    ringL[rp] = sL[static_cast<size_t>(i)];
                    rp = (rp + 1) % ringL.size();
                    cL[static_cast<size_t>(i)] = cR[static_cast<size_t>(i)] = y;
                }
                runAtSr(eProc, cL.data(), cR.data(), oL.data(), oR.data(), nullptr);
            }
            CHECK(!hub.channel(1).pingInFlight.load());
            runAtSr(eProc, zL.data(), zR.data(), oL.data(), oR.data(), nullptr);
            CHECK(hub.channel(1).measuredLatency.load() == totalLat);
            CHECK(eProc.getLatencySamples() == static_cast<Steinberg::uint32>(unrep));
            CHECK(sProc.terminate() == Steinberg::kResultOk);
            CHECK(eProc.terminate() == Steinberg::kResultOk);
        }
    }
}
