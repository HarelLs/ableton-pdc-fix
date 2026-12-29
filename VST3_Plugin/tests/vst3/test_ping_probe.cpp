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
        // The Start first wakes the chain (Live suspends silent effects) with 50 ms of noise nobody hears
        int wakeBlocks = 0;
        for (; wakeBlocks < 20 && !hub.channel(1).pingInFlight.load(); ++wakeBlocks) {
            runBlock(startProc, zL.data(), zR.data(), outL.data(), outR.data(), 512, nullptr);
            if (hub.channel(1).pingInFlight.load()) break;
            float peak = 0.0f;
            for (float v : outL) peak = std::max(peak, std::fabs(v));
            CHECK(peak > 0.0f && peak < 1e-4f && outL == outR);
        }
        CHECK(wakeBlocks == 5);  // 2400 smp
        CHECK(std::fabs(outL[0]) > 0.2f);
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

    // 7a. Nobody hears what a measurement leaves behind in the effects: a Chain End stays silent until its chain has
    //     rung out, after a ping of any track and after the sidechain probe. Playing the set opens it at once.
    for (int kind = 0; kind < 2; ++kind) {
        hub.resetAll();
        PdcFixer::PdcFixerProcessor e;
        setupProc(e);
        SimpleParamChanges p;
        p.add(PdcFixer::kParamRole, 0.0);
        p.add(PdcFixer::kParamChannel, 0.0);
        const int blk = 480;  // 10 ms
        std::vector<float> in(blk), oL(blk), oR(blk);
        int64_t t = 0;
        // Feeds a 40 Hz tone for that long and returns the loudest thing that came out
        auto feed = [&](double sec, double amp, double decaySec, bool playing = false, SimpleParamChanges* prm = nullptr) {
            float peak = 0.0f;
            for (int b = 0; b < static_cast<int>(sec * 100.0); ++b) {
                for (int i = 0; i < blk; ++i, ++t) {
                    const double age = (b * blk + i) / 48000.0;
                    in[static_cast<size_t>(i)] = static_cast<float>(
                        amp * std::exp(-age / decaySec) * std::sin(2.0 * 3.141592653589793 * 40.0 * static_cast<double>(t) / 48000.0));
                }
                runBlock(e, in.data(), in.data(), oL.data(), oR.data(), blk, b == 0 ? prm : nullptr, playing);
                for (float v : oL) peak = std::max(peak, std::fabs(v));
            }
            return peak;
        };
        auto measure = [&] {  // some other track is pinged, or the probe runs
            SimpleParamChanges on, off;
            on.add(PdcFixer::kParamProbeRounds, 2.0 / PdcFixer::kMaxProbeRounds);
            off.add(PdcFixer::kParamProbeRounds, 0.0);
            if (kind == 0) hub.channel(9).pingInFlight.store(true);
            CHECK(feed(0.3, 0.5, 1e9, false, kind == 1 ? &on : nullptr) == 0.0f);
            if (kind == 0) hub.channel(9).pingInFlight.store(false);
            else CHECK(feed(0.01, 0.5, 1e9, false, &off) == 0.0f);
        };
        CHECK(feed(1.0, 0.0, 1.0, false, &p) == 0.0f);
        measure();
        CHECK(feed(6.0, 0.5, 0.8) <= 1.0e-3f);     // -60 dB after 5 s: only then it opens
        CHECK(feed(1.0, 0.4, 1e9) > 0.39f);        // back to normal
        measure();                                 // someone is playing a synth while the set is stopped:
        CHECK(feed(1.0, 0.4, 1e9) < 0.41f);        // that isn't taken for a tail
        CHECK(feed(0.5, 0.4, 1e9) > 0.39f);
        CHECK(feed(3.0, 0.0, 1.0) < 0.41f);
        measure();
        CHECK(feed(9.0, 0.5, 1e9) == 0.0f);        // an effect that never stops by itself isn't kept off for good
        CHECK(feed(2.0, 0.5, 1e9) > 0.49f);
        CHECK(feed(3.0, 0.0, 1.0) < 0.51f);
        measure();
        CHECK(feed(0.5, 0.5, 1e9, true) > 0.49f);  // play
        CHECK(e.terminate() == Steinberg::kResultOk);
    }

    // 7b. Switch Delay: an effect with 500 hidden samples is switched off and on again. The track stays where the
    //     reported latency puts it, that latency never changes, and it is never held back by more than is hidden.
    {
        hub.resetAll();
        PdcFixer::PdcFixerProcessor e;
        setupProc(e);
        hub.channel(1).startCount.store(1);
        hub.channel(1).measuredLatency.store(600);
        SimpleParamChanges p;
        p.add(PdcFixer::kParamRole, 0.0);
        p.add(PdcFixer::kParamChannel, 0.0);
        p.add(PdcFixer::kParamManualLatency, 100.0 / PdcFixer::kMaxManualLatency);
        const int blk = 256, blocks = 40;
        std::vector<float> src(static_cast<size_t>(blk * blocks)), dummy(src.size());
        fillTestAudio(src, dummy, blk * blocks, 0);
        auto at = [&](int t) { return t < 0 ? 0.0f : src[static_cast<size_t>(t)]; };
        std::vector<float> in(blk), oL(blk), oR(blk);
        for (int b = 0; b < blocks; ++b) {
            const bool off = b >= 10 && b < 25;
            for (int i = 0; i < blk; ++i) in[static_cast<size_t>(i)] = at(b * blk + i - (off ? 100 : 600));
            SimpleParamChanges sw;
            if (b == 10) sw.add(PdcFixer::kParamSwitchDelay, 1.0);  // more than is hidden
            if (b == 25) sw.add(PdcFixer::kParamSwitchDelay, 0.0);
            runBlock(e, in.data(), in.data(), oL.data(), oR.data(), blk, b == 0 ? &p : (b == 10 || b == 25 ? &sw : nullptr));
            CHECK(e.getLatencySamples() == 500);
            const bool settling = (b >= 10 && b < 13) || (b >= 25 && b < 27);
            for (int i = 0; i < blk && !settling; ++i) CHECK(oL[static_cast<size_t>(i)] == at(b * blk + i - 600));
        }
        // A ping that nothing comes back from must not count as a match (the script would take it for "no latency")
        hub.channel(1).pingInFlight.store(true);
        const std::vector<float> quiet(blk, 0.0f);
        std::vector<float> q = quiet;
        for (int b = 0; b < 400 && hub.isAnyPingInFlight(); ++b) runBlock(e, q.data(), q.data(), oL.data(), oR.data(), blk, nullptr);
        CHECK(!hub.isAnyPingInFlight() && e.matchCount() == 0);
        CHECK(e.terminate() == Steinberg::kResultOk);
    }

    // 7c. A Sync Point measures what is hidden in front of it (300 of 400 samples here) in the same ping, keeps it with
    //     the set, and makes up for it at its own place while the effect is off. The Chain End then does nothing more.
    {
        hub.resetAll();
        PdcFixer::PdcFixerProcessor st, sy, en;
        setupProc(st);
        setupProc(sy);
        setupProc(en);
        const int blk = 256;
        std::vector<float> a(blk), b(blk), z(blk, 0.0f), q1(300, 0.0f), q2(100, 0.0f);
        auto lag = [](std::vector<float>& q, std::vector<float>& x) {  // a device with hidden latency
            q.insert(q.end(), x.begin(), x.end());
            std::copy(q.begin(), q.begin() + static_cast<long>(x.size()), x.begin());
            q.erase(q.begin(), q.begin() + static_cast<long>(x.size()));
        };
        auto conf = [](double role, double pos, double manual) {
            SimpleParamChanges c;
            c.add(PdcFixer::kParamRole, role);
            c.add(PdcFixer::kParamChannel, 0.0);
            c.add(PdcFixer::kParamPosition, pos);
            c.add(PdcFixer::kParamManualLatency, manual / PdcFixer::kMaxManualLatency);
            return c;
        };
        // 64 samples are reported in front of the Chain Start, 32 more between it and the Sync Point
        SimpleParamChanges cs = conf(0.5, 0.5, 64), cy = conf(0.0, 1.0, 96), ce = conf(0.0, 0.0, 96);
        ce.add(PdcFixer::kParamPreLatency, 64.0 / PdcFixer::kMaxManualLatency);
        runBlock(st, z.data(), z.data(), a.data(), b.data(), blk, &cs);
        runBlock(sy, z.data(), z.data(), a.data(), b.data(), blk, &cy);
        runBlock(en, z.data(), z.data(), a.data(), b.data(), blk, &ce);
        SimpleParamChanges trig;
        trig.add(PdcFixer::kParamPing, 1.0);
        q1.assign(332, 0.0f);
        for (int i = 0; i < 300 && (i == 0 || hub.isAnyPingInFlight()); ++i) {
            runBlock(st, z.data(), z.data(), a.data(), b.data(), blk, nullptr);
            lag(q1, a);
            std::vector<float> m(blk), n(blk);
            runBlock(sy, a.data(), a.data(), m.data(), n.data(), blk, nullptr);
            lag(q2, m);
            runBlock(en, m.data(), m.data(), a.data(), b.data(), blk, i == 0 ? &trig : nullptr);
        }
        CHECK(!hub.isAnyPingInFlight());
        CHECK(sy.syncMeasured() == 332 && sy.matchCount() == 1);
        CHECK(hub.channel(1).measuredLatency.load() == 432 && en.matchCount() == 1);
        runBlock(en, z.data(), z.data(), a.data(), b.data(), blk, nullptr);
        CHECK(en.getLatencySamples() == 400 && sy.getLatencySamples() == 0);

        VecStream saved;
        CHECK(sy.getState(&saved) == Steinberg::kResultOk);
        saved.seek(0, Steinberg::IBStream::kIBSeekSet, nullptr);
        PdcFixer::PdcFixerProcessor again;
        setupProc(again);
        CHECK(again.setState(&saved) == Steinberg::kResultOk && again.syncMeasured() == 332);
        CHECK(again.terminate() == Steinberg::kResultOk);

        // The first device (300 hidden) goes off at block 10: what leaves the Sync Point doesn't move
        const int blocks = 24;
        std::vector<float> src(static_cast<size_t>(blk * blocks)), dummy(src.size());
        fillTestAudio(src, dummy, blk * blocks, 7);
        auto at = [&](int t) { return t < 0 ? 0.0f : src[static_cast<size_t>(t)]; };
        for (int k = 0; k < blocks; ++k) {
            for (int i = 0; i < blk; ++i) a[static_cast<size_t>(i)] = at(k * blk + i - (k >= 10 ? 0 : 300));
            SimpleParamChanges off, held;
            off.add(PdcFixer::kParamSwitchDelay, 300.0 / PdcFixer::kMaxLongUnreported);
            held.add(PdcFixer::kParamHeldAhead, 300.0 / PdcFixer::kMaxLongUnreported);
            held.add(PdcFixer::kParamSwitchDelay, 1.0);  // too much: only 100 are left to make up for here
            std::vector<float> m(blk), n(blk);
            runBlock(sy, a.data(), a.data(), m.data(), n.data(), blk, k == 10 ? &off : nullptr);
            for (int i = 0; i < blk && (k < 10 || k > 12); ++i) CHECK(m[static_cast<size_t>(i)] == at(k * blk + i - 300));
            runBlock(en, m.data(), m.data(), a.data(), b.data(), blk, k == 10 ? &held : nullptr);
            for (int i = 0; i < blk && k > 13; ++i) CHECK(a[static_cast<size_t>(i)] == at(k * blk + i - 400));
            CHECK(en.getLatencySamples() == 400 && sy.getLatencySamples() == 0);
        }
        // Another chain in front: the measurement no longer counts, so nothing is held back
        SimpleParamChanges moved;
        moved.add(PdcFixer::kParamManualLatency, 80.0 / PdcFixer::kMaxManualLatency);
        std::vector<float> m(blk), n(blk);
        fillTestAudio(a, b, blk, 9);
        runBlock(sy, a.data(), a.data(), m.data(), n.data(), blk, &moved);
        CHECK(m[blk - 1] == a[blk - 1]);
        CHECK(st.terminate() == Steinberg::kResultOk);
        CHECK(sy.terminate() == Steinberg::kResultOk);
        CHECK(en.terminate() == Steinberg::kResultOk);
    }

    // 7d. P2-1: hidden latency above kMaxPingUnreported. The ping finds it however it falls between the windows, for the
    //     Sync Point in the middle too, but nothing is done about it until the user confirms that amount.
    {
        struct Chain {  // hidden latency (and a gain) in front of the Sync Point, and behind it
            std::vector<float> q1, q2;
            float gain;
            static void run(std::vector<float>& q, std::vector<float>& x) {
                q.insert(q.end(), x.begin(), x.end());
                std::copy(q.begin(), q.begin() + static_cast<long>(x.size()), x.begin());
                q.erase(q.begin(), q.begin() + static_cast<long>(x.size()));
            }
        };
        const int declared = 1500;
        auto pingLong = [&](int first, int second, int blk, float gain, int allow) {
            hub.resetAll();
            PdcFixer::PdcFixerProcessor st, sy, en;
            setupProc(st);
            setupProc(sy);
            setupProc(en);
            std::vector<float> z(static_cast<size_t>(blk), 0.0f), a(z), b(z), m(z), n(z);
            Chain c{std::vector<float>(static_cast<size_t>(first), 0.0f),
                    std::vector<float>(static_cast<size_t>(second + declared), 0.0f), gain};
            auto conf = [](double role, double pos, int manual) {
                SimpleParamChanges p;
                p.add(PdcFixer::kParamRole, role);
                p.add(PdcFixer::kParamPosition, pos);
                p.add(PdcFixer::kParamChannel, 0.0);
                p.add(PdcFixer::kParamManualLatency, static_cast<double>(manual) / PdcFixer::kMaxManualLatency);
                return p;
            };
            SimpleParamChanges cs = conf(0.5, 0.5, 0), cy = conf(0.0, 1.0, 0), ce = conf(0.0, 0.0, declared);
            if (allow > 0) ce.add(PdcFixer::kParamLongLatency, static_cast<double>(allow) / PdcFixer::kMaxLongUnreported);
            runBlock(st, z.data(), z.data(), a.data(), b.data(), blk, &cs);
            runBlock(sy, z.data(), z.data(), a.data(), b.data(), blk, &cy);
            runBlock(en, z.data(), z.data(), a.data(), b.data(), blk, &ce);
            SimpleParamChanges trig;
            trig.add(PdcFixer::kParamPing, 1.0);
            long samples = 0;
            for (int i = 0; samples < 200000 && (i == 0 || hub.isAnyPingInFlight()); ++i, samples += blk) {
                runBlock(st, z.data(), z.data(), a.data(), b.data(), blk, nullptr);
                for (float& x : a) x *= c.gain;
                Chain::run(c.q1, a);
                runBlock(sy, a.data(), a.data(), m.data(), n.data(), blk, nullptr);
                Chain::run(c.q2, m);
                runBlock(en, m.data(), m.data(), a.data(), b.data(), blk, i == 0 ? &trig : nullptr);
            }
            CHECK(!hub.isAnyPingInFlight());
            const int hidden = first + second;
            const bool reachable = hidden <= PdcFixer::kMaxLongUnreported;
            const int measured = hub.channel(1).measuredLatency.load();
            if (reachable && (measured != declared + hidden || sy.syncMeasured() != first)) {
                std::cerr << "long ping: hidden " << first << " + " << second << ", block " << blk << ", gain " << gain
                          << ": End " << measured - declared << ", Sync Point " << sy.syncMeasured() << std::endl;
            }
            CHECK(en.matchCount() == (reachable ? 1 : 0));
            if (reachable) {
                CHECK(measured == declared + hidden && sy.syncMeasured() == first && sy.matchCount() == 1);
            }
            runBlock(en, z.data(), z.data(), a.data(), b.data(), blk, nullptr);
            PdcFixer::DelayBufferService::instance().serviceNow();
            runBlock(en, z.data(), z.data(), a.data(), b.data(), blk, nullptr);
            const bool taken = reachable && (hidden <= PdcFixer::kMaxPingUnreported ||
                                             (allow > 0 && hidden <= allow + PdcFixer::kLongTolerance));
            CHECK(static_cast<int>(en.getLatencySamples()) == (taken ? hidden : 0));
            if (allow > 0) {  // saved with the set, and allowed again when it is opened
                VecStream saved;
                CHECK(en.getState(&saved) == Steinberg::kResultOk);
                saved.seek(0, Steinberg::IBStream::kIBSeekSet, nullptr);
                PdcFixer::PdcFixerProcessor again;
                CHECK(again.setState(&saved) == Steinberg::kResultOk);
                setupProc(again);
                hub.channel(1).startCount.store(1);
                runBlock(again, z.data(), z.data(), a.data(), b.data(), blk, nullptr);
                CHECK(static_cast<int>(again.getLatencySamples()) == (taken ? hidden : 0));
                CHECK(again.terminate() == Steinberg::kResultOk);
            }
            CHECK(st.terminate() == Steinberg::kResultOk);
            CHECK(sy.terminate() == Steinberg::kResultOk);
            CHECK(en.terminate() == Steinberg::kResultOk);
        };
        for (const auto& [first, second] : std::vector<std::pair<int, int>>{
                 {0, 2040}, {2040, 0}, {0, 2049}, {2100, 0}, {300, 2100}, {2300, 200}, {0, 2700}, {2561, 39}, {3000, 72},
                 {0, 3584}, {3585, 0}, {100, 5532}, {6000, 0}, {2900, 3800}, {8205, 0}, {5000, 15000}, {20000, 0},
                 {0, 32768}, {32768, 0}, {0, 36500}}) {
            for (int blk : {64, 512, 4096}) pingLong(first, second, blk, 1.0f, 0);
            pingLong(first, second, 512, 0.03f, 0);  // too quiet for the peak picker
        }
        for (int allow : {6000, 5936, 5900, 9000}) pingLong(1000, 5000, 512, 1.0f, allow);
        pingLong(0, 300, 512, 1.0f, 6000);

        // A linear-phase EQ in a large FFT mode: long ringing on both sides of the main arrival
        hub.resetAll();
        PdcFixer::PdcFixerProcessor st, en;
        setupProc(st);
        setupProc(en);
        SimpleParamChanges cs, ce, trig;
        cs.add(PdcFixer::kParamRole, 0.5);
        cs.add(PdcFixer::kParamChannel, 0.0);
        ce.add(PdcFixer::kParamRole, 0.0);
        ce.add(PdcFixer::kParamChannel, 0.0);
        trig.add(PdcFixer::kParamPing, 1.0);
        const int mid = 8192, blk = 512;
        std::vector<float> h(static_cast<size_t>(2 * mid + 1), 0.0f);
        for (int i = 0; i <= 2 * mid; ++i) {
            const float d = static_cast<float>(std::abs(i - mid));
            h[static_cast<size_t>(i)] = 0.004f * std::exp(-d / 1500.0f) * std::cos(0.12f * d);
        }
        h[static_cast<size_t>(mid)] += 0.7f;
        std::vector<float> z(blk, 0.0f), a(blk), b(blk), x;
        runBlock(st, z.data(), z.data(), a.data(), b.data(), blk, &cs);
        runBlock(en, z.data(), z.data(), a.data(), b.data(), blk, &ce);
        runBlock(en, z.data(), z.data(), a.data(), b.data(), blk, &trig);
        for (int i = 0; i < 200 && (i == 0 || hub.isAnyPingInFlight()); ++i) {
            runBlock(st, z.data(), z.data(), a.data(), b.data(), blk, nullptr);
            const size_t from = x.size();
            x.insert(x.end(), a.begin(), a.end());
            std::vector<float> y(blk, 0.0f);
            for (size_t k = 0; k < static_cast<size_t>(blk); ++k) {
                float s = 0.0f;
                for (size_t j = 0; j < h.size() && j <= from + k; ++j) s += h[j] * x[from + k - j];
                y[k] = s;
            }
            runBlock(en, y.data(), y.data(), a.data(), b.data(), blk, nullptr);
        }
        if (hub.channel(1).measuredLatency.load() != mid) std::cerr << "linear phase: " << hub.channel(1).measuredLatency.load() << std::endl;
        CHECK(hub.channel(1).measuredLatency.load() == mid && en.getLatencySamples() == 0);

        // Confirmed, then the EQ is switched off: the track is held back by all of it
        SimpleParamChanges ok;
        ok.add(PdcFixer::kParamLongLatency, static_cast<double>(mid) / PdcFixer::kMaxLongUnreported);
        runBlock(en, z.data(), z.data(), a.data(), b.data(), blk, &ok);
        PdcFixer::DelayBufferService::instance().serviceNow();
        for (int i = 0; i < 2; ++i) {
            runBlock(en, z.data(), z.data(), a.data(), b.data(), blk, nullptr);
            PdcFixer::DelayBufferService::instance().serviceNow();
        }
        CHECK(en.getLatencySamples() == static_cast<Steinberg::uint32>(mid));
        for (int i = 0; i < 100; ++i) runBlock(en, z.data(), z.data(), a.data(), b.data(), blk, nullptr);  // rung out
        const int blocks = 80, offAt = 30;
        std::vector<float> src(static_cast<size_t>(blk * blocks)), dummy(src.size());
        fillTestAudio(src, dummy, blk * blocks, 3);
        auto at = [&](int t) { return t < 0 ? 0.0f : src[static_cast<size_t>(t)]; };
        for (int k = 0; k < blocks; ++k) {
            for (int i = 0; i < blk; ++i) z[static_cast<size_t>(i)] = at(k * blk + i - (k >= offAt ? 0 : mid));
            SimpleParamChanges off;
            off.add(PdcFixer::kParamSwitchDelay, static_cast<double>(mid) / PdcFixer::kMaxLongUnreported);
            runBlock(en, z.data(), z.data(), a.data(), b.data(), blk, k == offAt ? &off : nullptr);
            CHECK(en.getLatencySamples() == static_cast<Steinberg::uint32>(mid));
            const bool settling = k >= offAt && (k - offAt) * blk < mid + blk;
            for (int i = 0; i < blk && !settling; ++i) CHECK(a[static_cast<size_t>(i)] == at(k * blk + i - mid));
        }
        CHECK(st.terminate() == Steinberg::kResultOk);
        CHECK(en.terminate() == Steinberg::kResultOk);
        hub.resetAll();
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
        for (int i = 0; i < n; ++i) CHECK(oL[i] == 0.0f && oR[i] == 0.0f);  // the chain may still ring (7a)
        for (int b = 0; b < 100; ++b) runBlock(end, zL.data(), zR.data(), oL.data(), oR.data(), n, nullptr, false);
        runBlock(end, sigL.data(), sigR.data(), oL.data(), oR.data(), n, nullptr, false);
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
            for (int b = 0; b < 100 && !hub.channel(1).pingInFlight.load(); ++b) {  // wake-up, then the ping's first block
                runBlock(startProc, zL.data(), zR.data(), oL.data(), oR.data(), blk, nullptr);
            }
            // the End's input from the impulse on: the chain's response
            for (int b = 0; b < 40 && hub.isAnyPingInFlight(); ++b) {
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
            for (int b = 0; b < 120 && (b == 0 || hub.isAnyPingInFlight()); ++b) {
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

        // Case B2: Phase Fix (P1-4). Chain Start -> dispersive chain (77 smp bulk) -> Chain End, like in Live.
        {
            hub.resetAll();
            constexpr int blk = 128;
            struct Rig {
                PdcFixer::PdcFixerProcessor start, end;
                float x1[kStages] = {}, y1[kStages] = {};
                float dl[77] = {};
                int dp = 0;
                double sweep = 0.0;     // > 0: a phaser, its all-pass frequency keeps moving
                double t = 0.0;
                std::vector<float> oL, oR;
                double lastMeasured = -1.0;
                void run(const std::vector<float>& in, SimpleParamChanges* sp, SimpleParamChanges* ep) {
                    std::vector<float> a(in), sL(blk), sR(blk);
                    runBlock(start, a.data(), a.data(), sL.data(), sR.data(), blk, sp);
                    for (int i = 0; i < blk; ++i, t += 1.0) {
                        const float c = 0.72f + static_cast<float>(sweep * std::sin(6.2831853 * 0.7 * t / 48000.0));
                        float s = sL[static_cast<size_t>(i)];
                        for (int st = 0; st < kStages; ++st) {
                            const float y = -c * s + x1[st] + c * y1[st];
                            x1[st] = s;
                            y1[st] = y;
                            s = y;
                        }
                        sR[static_cast<size_t>(i)] = dl[dp];
                        dl[dp] = s;
                        dp = (dp + 1) % 77;
                    }
                    oL.assign(blk, 0.0f);
                    oR.assign(blk, 0.0f);
                    std::vector<float> inR(sR);
                    float* ip[2] = {sR.data(), inR.data()};
                    float* op[2] = {oL.data(), oR.data()};
                    Steinberg::Vst::AudioBusBuffers ib{}, ob{};
                    ib.numChannels = ob.numChannels = 2;
                    ib.channelBuffers32 = ip;
                    ob.channelBuffers32 = op;
                    Steinberg::Vst::ProcessContext ctx{};
                    ctx.state = Steinberg::Vst::ProcessContext::kPlaying;
                    ctx.sampleRate = 48000.0;
                    RecordingChanges rec;
                    Steinberg::Vst::ProcessData pd{};
                    pd.processMode = Steinberg::Vst::kRealtime;
                    pd.symbolicSampleSize = Steinberg::Vst::kSample32;
                    pd.numSamples = blk;
                    pd.numInputs = pd.numOutputs = 1;
                    pd.inputs = &ib;
                    pd.outputs = &ob;
                    pd.inputParameterChanges = ep;
                    pd.outputParameterChanges = &rec;
                    pd.processContext = &ctx;
                    CHECK(end.process(pd) == Steinberg::kResultOk);
                    const auto sent = rec.sent(PdcFixer::kParamMeasuredLatency);
                    if (!sent.empty()) lastMeasured = sent.back() * PdcFixer::kMaxManualLatency;
                }
            };
            auto ping = [&](Rig& r) {
                const std::vector<float> z(blk, 0.0f);
                SimpleParamChanges trig;
                trig.add(PdcFixer::kParamPing, 1.0);
                r.run(z, nullptr, &trig);
                for (int b = 0; b < 200 && (b < 2 || hub.isAnyPingInFlight()); ++b) r.run(z, nullptr, nullptr);
                CHECK(!hub.channel(1).pingInFlight.load());
                for (int b = 0; b < 40; ++b) r.run(z, nullptr, nullptr);
            };
            auto setup = [&](Rig& r) {
                setupProc(r.start);
                setupProc(r.end);
                SimpleParamChanges sp, ep;
                sp.add(PdcFixer::kParamRole, 0.5);
                sp.add(PdcFixer::kParamChannel, 0.0);
                ep.add(PdcFixer::kParamRole, 0.0);
                ep.add(PdcFixer::kParamChannel, 0.0);
                r.run(std::vector<float>(blk, 0.0f), &sp, &ep);
            };
            auto phaseState = [&]() { return static_cast<PdcFixer::PhaseState>(hub.channel(1).phaseState.load()); };
            // Error energy of the listener's output against the dry signal `lag` samples earlier (relative).
            auto errorAt = [&](Rig& r, int lag) {
                std::vector<float> dry;
                double sig = 0.0, err = 0.0;
                uint32_t seed = 5;
                float lp = 0.0f, lp2 = 0.0f, hp = 0.0f;
                for (int b = 0; b < 120; ++b) {
                    std::vector<float> in(blk);
                    for (auto& v : in) {
                        seed = seed * 1664525u + 1013904223u;
                        lp += 0.6f * (0.5f * static_cast<float>(static_cast<int32_t>(seed)) / 2147483648.0f - lp);
                        lp2 += 0.6f * (lp - lp2);
                        hp += 0.0157f * (lp2 - hp);
                        v = lp2 - hp;
                    }
                    dry.insert(dry.end(), in.begin(), in.end());
                    r.run(in, nullptr, nullptr);
                    if (b < 30) continue;
                    for (int i = 0; i < blk; ++i) {
                        const double d = dry[static_cast<size_t>(b * blk + i - lag)];
                        const double e = r.oL[static_cast<size_t>(i)] - d;
                        CHECK(r.oL[static_cast<size_t>(i)] == r.oR[static_cast<size_t>(i)]);
                        sig += d * d;
                        err += e * e;
                    }
                }
                return err / sig;
            };

            VecStream saved;
            int fixedPdc = 0;
            {
                Rig r;
                setup(r);
                ping(r);
                const int bulk = hub.channel(1).measuredLatency.load();
                CHECK(phaseState() == PdcFixer::PhaseState::Available);
                CHECK(r.end.getLatencySamples() == static_cast<Steinberg::uint32>(bulk));  // offered, not applied
                CHECK(errorAt(r, bulk) > 0.5);

                SimpleParamChanges on, off;
                on.add(PdcFixer::kParamPhaseFix, 1.0);
                off.add(PdcFixer::kParamPhaseFix, 0.0);
                r.run(std::vector<float>(blk, 0.0f), nullptr, &on);
                ping(r);
                ping(r);
                CHECK(phaseState() == PdcFixer::PhaseState::Active);
                const int extra = hub.channel(1).phaseDelay.load();
                CHECK(extra > 0 && extra <= PdcFixer::PhaseFir::kMaxPre);
                fixedPdc = hub.channel(1).measuredLatency.load() + extra;
                CHECK(r.end.getLatencySamples() == static_cast<Steinberg::uint32>(fixedPdc));
                CHECK(std::lround(r.lastMeasured) == fixedPdc);  // what the Remote Script pads sidechains with
                CHECK(errorAt(r, fixedPdc) < 1e-3);

                // NULL residual = what is heard - the unfixed track on the same timeline
                hub.setLiveNullEnabled(true);
                hub.channel(1).setMixGain(1.0f);
                hub.channel(1).nullDelay.store(0);
                std::vector<float> inHist;  // End input, rebuilt with a second identical chain
                Rig shadow;                 // (never registered: only its chain is used)
                std::memcpy(shadow.x1, r.x1, sizeof(r.x1));
                std::memcpy(shadow.y1, r.y1, sizeof(r.y1));
                std::memcpy(shadow.dl, r.dl, sizeof(r.dl));
                shadow.dp = r.dp;
                double worst = 0.0;
                uint32_t seed = 11;
                for (int b = 0; b < 60; ++b) {
                    std::vector<float> in(blk);
                    for (auto& v : in) {
                        seed = seed * 1664525u + 1013904223u;
                        v = 0.3f * static_cast<float>(static_cast<int32_t>(seed)) / 2147483648.0f;
                    }
                    for (float v : in) {
                        float s = v;
                        for (int st = 0; st < kStages; ++st) {
                            const float y = -0.72f * s + shadow.x1[st] + 0.72f * shadow.y1[st];
                            shadow.x1[st] = s;
                            shadow.y1[st] = y;
                            s = y;
                        }
                        inHist.push_back(shadow.dl[shadow.dp]);
                        shadow.dl[shadow.dp] = s;
                        shadow.dp = (shadow.dp + 1) % 77;
                    }
                    const uint64_t mp = hub.masterFreePos();
                    r.run(in, nullptr, nullptr);
                    hub.clearNullIfStale();
                    for (int i = 0; i < blk; ++i) {
                        float nl = 0.0f, nr = 0.0f;
                        hub.consumeLiveNullSample(mp + static_cast<uint64_t>(i), nl, nr);
                        if (b < 20) continue;
                        const float orig = inHist[static_cast<size_t>(b * blk + i - fixedPdc)];
                        worst = std::max(worst, static_cast<double>(std::fabs(r.oL[static_cast<size_t>(i)] - nl - orig)));
                    }
                    hub.advanceMasterFreePos(blk);
                }
                CHECK(worst < 1e-5);
                hub.setLiveNullEnabled(false);

                CHECK(r.end.getState(&saved) == Steinberg::kResultOk);

                // Switching it while a steady tone plays, with and without a sidechain pad behind it: apart from the
                // cut at the switch itself nothing may step, neither when the filter's nor when the pad's audio arrives
                for (int pad : {0, 300}) {
                    double ph = 0.0;
                    float prev = 0.0f;
                    auto tone = [&](SimpleParamChanges* pc, int blocks, bool cut) {
                        float worstStep = 0.0f, peak = 0.0f;
                        for (int b = 0; b < blocks; ++b) {
                            std::vector<float> in(blk);
                            for (auto& v : in) {
                                v = 0.5f * static_cast<float>(std::sin(ph));
                                ph += 6.283185307 * 200.0 / 48000.0;
                            }
                            r.run(in, nullptr, b == 0 ? pc : nullptr);
                            for (int i = 0; i < blk; ++i) {
                                const float x = r.oL[static_cast<size_t>(i)];
                                if (!(cut && b == 0 && i == 0)) worstStep = std::max(worstStep, std::fabs(x - prev));
                                if (b > blocks / 2) peak = std::max(peak, std::fabs(x));
                                prev = x;
                            }
                        }
                        CHECK(worstStep < 0.03f);  // the tone itself moves 0.013 per sample
                        CHECK(peak > 0.45f);
                    };
                    SimpleParamChanges setPad;
                    setPad.add(PdcFixer::kParamDirectDelay, static_cast<double>(pad) / PdcFixer::kMaxDelaySamples);
                    r.run(std::vector<float>(blk, 0.0f), nullptr, &setPad);
                    PdcFixer::DelayBufferService::instance().serviceNow();
                    for (int b = 0; b < 40; ++b) r.run(std::vector<float>(blk, 0.0f), nullptr, nullptr);
                    prev = 0.0f;
                    tone(nullptr, 60, false);
                    tone(&off, 60, true);
                    CHECK(phaseState() == PdcFixer::PhaseState::Available);
                    tone(&on, 60, true);
                    CHECK(phaseState() == PdcFixer::PhaseState::Active);
                    CHECK(r.end.getLatencySamples() == static_cast<Steinberg::uint32>(fixedPdc + pad));
                }
                SimpleParamChanges noPad;
                noPad.add(PdcFixer::kParamDirectDelay, 0.0);
                r.run(std::vector<float>(blk, 0.0f), nullptr, &noPad);

                // Stereo: left and right never mix, and the width (side against mid) stays what it was
                for (bool leftOnly : {true, false}) {
                    double mid[2] = {}, side[2] = {};
                    uint32_t sd = 21;
                    std::vector<float> L(blk), R(blk), oL(blk), oR(blk);
                    for (int b = 0; b < 400; ++b) {
                        for (int i = 0; i < blk; ++i) {
                            sd = sd * 1664525u + 1013904223u;
                            const float a = 0.2f * static_cast<float>(static_cast<int32_t>(sd)) / 2147483648.0f;
                            sd = sd * 1664525u + 1013904223u;
                            const float w = 0.2f * static_cast<float>(static_cast<int32_t>(sd)) / 2147483648.0f;
                            L[static_cast<size_t>(i)] = a + w;
                            R[static_cast<size_t>(i)] = leftOnly ? 0.0f : 0.4f * a - w;
                        }
                        runBlock(r.end, L.data(), R.data(), oL.data(), oR.data(), blk, nullptr);
                        if (b < 20) continue;
                        for (int i = 0; i < blk; ++i) {
                            const size_t ui = static_cast<size_t>(i);
                            if (leftOnly) CHECK(oR[ui] == 0.0f);
                            mid[0] += (L[ui] + R[ui]) * (L[ui] + R[ui]);
                            side[0] += (L[ui] - R[ui]) * (L[ui] - R[ui]);
                            mid[1] += (oL[ui] + oR[ui]) * (oL[ui] + oR[ui]);
                            side[1] += (oL[ui] - oR[ui]) * (oL[ui] - oR[ui]);
                        }
                    }
                    CHECK(mid[1] > 0.0 && std::fabs(10.0 * std::log10((side[1] / mid[1]) / (side[0] / mid[0]))) < 0.1);
                }

                r.run(std::vector<float>(blk, 0.0f), nullptr, &off);
                r.run(std::vector<float>(blk, 0.0f), nullptr, nullptr);
                CHECK(phaseState() == PdcFixer::PhaseState::Available);
                CHECK(r.end.getLatencySamples() == static_cast<Steinberg::uint32>(bulk));
                CHECK(r.start.terminate() == Steinberg::kResultOk && r.end.terminate() == Steinberg::kResultOk);
            }
            // A reopened set plays aligned without a new ping
            hub.resetAll();
            {
                Rig r;
                setup(r);
                saved.rewind();
                CHECK(r.end.setState(&saved) == Steinberg::kResultOk);
                r.run(std::vector<float>(blk, 0.0f), nullptr, nullptr);
                r.run(std::vector<float>(blk, 0.0f), nullptr, nullptr);
                CHECK(phaseState() == PdcFixer::PhaseState::Active);
                CHECK(r.end.getLatencySamples() == static_cast<Steinberg::uint32>(fixedPdc));
                CHECK(errorAt(r, fixedPdc) < 1e-3);
                // the chain's reported latency changed since: the filter no longer fits
                SimpleParamChanges lat;
                lat.add(PdcFixer::kParamManualLatency, 30.0 / PdcFixer::kMaxManualLatency);
                r.run(std::vector<float>(blk, 0.0f), nullptr, &lat);
                CHECK(phaseState() != PdcFixer::PhaseState::Active && r.end.getLatencySamples() == 0);
                CHECK(r.start.terminate() == Steinberg::kResultOk && r.end.terminate() == Steinberg::kResultOk);
            }
            // A phaser never measures the same twice: refused, bulk latency still fixed
            hub.resetAll();
            {
                Rig r;
                r.sweep = 0.2;
                setup(r);
                SimpleParamChanges on;
                on.add(PdcFixer::kParamPhaseFix, 1.0);
                r.run(std::vector<float>(blk, 0.0f), nullptr, &on);
                ping(r);
                ping(r);
                CHECK(phaseState() == PdcFixer::PhaseState::Moving);
                CHECK(r.end.getLatencySamples() == static_cast<Steinberg::uint32>(hub.channel(1).measuredLatency.load()));
                CHECK(r.start.terminate() == Steinberg::kResultOk && r.end.terminate() == Steinberg::kResultOk);
            }
        }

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
            for (int blkIdx = 0; blkIdx < 300 && (blkIdx == 0 || hub.isAnyPingInFlight()); ++blkIdx) {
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
            CHECK(eProc.matchCount() == 1);
            CHECK(eProc.getLatencySamples() == static_cast<Steinberg::uint32>(unrep));
            CHECK(sProc.terminate() == Steinberg::kResultOk);
            CHECK(eProc.terminate() == Steinberg::kResultOk);
        }
    }
}
