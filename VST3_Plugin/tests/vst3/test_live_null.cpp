#include "harness.h"

using namespace pdc_test;

// Live NULL bus tests.

namespace {

// V-3: a second PDCFixer Control is a plain wire while the first runs, and takes over when that one is gone.
void runTwoControlsTest() {
    auto& hub = PdcFixer::PdcHub::instance();
    hub.resetAll();
    constexpr int blk = 256;
    auto make = [&]() {
        auto p = std::make_unique<PdcFixer::PdcMasterProcessor>();
        CHECK(p->initialize(nullptr) == Steinberg::kResultOk);
        Steinberg::Vst::ProcessSetup ps{};
        ps.processMode = Steinberg::Vst::kRealtime;
        ps.symbolicSampleSize = Steinberg::Vst::kSample32;
        ps.maxSamplesPerBlock = blk;
        ps.sampleRate = 48000.0;
        CHECK(p->setupProcessing(ps) == Steinberg::kResultOk);
        CHECK(p->setActive(true) == Steinberg::kResultOk);
        return p;
    };
    auto run = [&](PdcFixer::PdcMasterProcessor& p, std::vector<float>& in, std::vector<float>& out) {
        out.assign(blk, -9.0f);
        std::vector<float> r(blk, -9.0f);
        float* ip[2] = {in.data(), in.data()};
        float* op[2] = {out.data(), r.data()};
        Steinberg::Vst::AudioBusBuffers ib{}, ob{};
        ib.numChannels = ob.numChannels = 2;
        ib.channelBuffers32 = ip;
        ob.channelBuffers32 = op;
        Steinberg::Vst::ProcessData pd{};
        pd.processMode = Steinberg::Vst::kRealtime;
        pd.symbolicSampleSize = Steinberg::Vst::kSample32;
        pd.numSamples = blk;
        pd.numInputs = pd.numOutputs = 1;
        pd.inputs = &ib;
        pd.outputs = &ob;
        CHECK(p.process(pd) == Steinberg::kResultOk);
        CHECK(std::memcmp(out.data(), r.data(), blk * sizeof(float)) == 0);
    };
    auto a = make();
    auto b = make();
    std::vector<float> in(blk, 0.25f), out;
    hub.setLiveNullEnabled(true);
    uint64_t pos = hub.masterFreePos();
    for (int k = 0; k < 400; ++k) {  // > 2 s: a waiting Control must not lose patience while the owner runs
        for (int i = 0; i < blk; ++i) hub.addLiveNullSample(pos + static_cast<uint64_t>(i), 0.5f, 0.5f);
        run(*a, in, out);
        CHECK(k == 0 || out[blk - 1] == 0.5f);  // the owner plays the whole residual
        std::vector<float> chain = out, wire;
        run(*b, chain, wire);
        CHECK(std::memcmp(chain.data(), wire.data(), blk * sizeof(float)) == 0);
        CHECK(hub.masterFreePos() == pos + blk);  // advanced once per callback, not twice
        pos += blk;
    }
    // The owner's device is switched off without a word: the other one takes over within half a second
    int blocks = 0;
    while (hub.masterFreePos() == pos && blocks < 200) {
        run(*b, in, out);
        ++blocks;
    }
    CHECK(blocks > 10 && blocks * blk <= 24000 + 3 * blk);
    // Deactivated properly: at once
    CHECK(b->setActive(false) == Steinberg::kResultOk);
    pos = hub.masterFreePos();
    run(*a, in, out);
    CHECK(hub.masterFreePos() == pos + blk);
    // Removed: at once as well
    a.reset();
    CHECK(b->setActive(true) == Steinberg::kResultOk);
    pos = hub.masterFreePos();
    run(*b, in, out);
    CHECK(hub.masterFreePos() == pos + blk);
    hub.setLiveNullEnabled(false);
    b.reset();
    hub.resetAll();
}

// V-3: a window copied across a reset (sample-rate change) is dropped, never shown half and half.
void runRingResetTest() {
    auto ring = std::make_unique<PdcFixer::MasterSpectrumRing>();
    std::vector<float> ones(512, 1.0f);
    ring->pushStereoBlock(ones.data(), ones.data(), 512, 48000.0);
    std::vector<float> f(4096), o(4096);
    double sr = 0.0;
    uint64_t wp = PdcFixer::MasterSpectrumRing::kForceRefresh;
    CHECK(ring->copyWindow(f.data(), o.data(), 512, sr, wp) && f[0] == 1.0f && wp == 512);
    CHECK(!ring->copyWindow(f.data(), o.data(), 512, sr, wp));  // nothing new
    ring->reset();
    CHECK(!ring->copyWindow(f.data(), o.data(), 512, sr, wp) && wp == 512);
    ring->pushStereoBlock(ones.data(), ones.data(), 256, 96000.0);
    CHECK(ring->copyWindow(f.data(), o.data(), 512, sr, wp) && sr == 96000.0);
    CHECK(f[255] == 0.0f && f[256] == 1.0f);  // silence, then only audio at the new rate
}

} // namespace

void runLiveNullTests() {
    runTwoControlsTest();
    runRingResetTest();
    auto& hub = PdcFixer::PdcHub::instance();
    hub.resetAll();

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
        hub.channel(1).setMixGain(1.0f);
        SimpleParamChanges p1;
        p1.add(PdcFixer::kParamRole, 0.0);
        p1.add(PdcFixer::kParamPosition, 0.0);
        p1.add(PdcFixer::kParamChannel, 0.0); // ch 1

        // Track 2 (ch 2): 77 samples of unreported latency (e.g., drum percussion chain), mixGain = 0.5
        PdcFixer::PdcFixerProcessor tr2;
        setupProc(tr2);
        hub.channel(2).startCount.store(1);
        hub.channel(2).measuredLatency.store(77);
        hub.channel(2).setMixGain(0.5f);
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

        // Track 2's effect is switched off: its 77 hidden samples are gone and Switch Delay makes up for them.
        // Without the fix the track would now be on time, so there is nothing to null.
        {
            SimpleParamChanges off;
            off.add(PdcFixer::kParamSwitchDelay, 77.0 / PdcFixer::kMaxLongUnreported);
            // In the last two blocks a Sync Point in front holds the 77 samples back instead
            SimpleParamChanges ahead;
            ahead.add(PdcFixer::kParamSwitchDelay, 0.0);
            ahead.add(PdcFixer::kParamHeldAhead, 77.0 / PdcFixer::kMaxLongUnreported);
            for (int b = 0; b < 4; ++b) {
                const int64_t at = (1 + b % 2) * blk;
                runProcAt(tr1, s1L.data() + at, s1R.data() + at, o1L.data(), o1R.data(), at, nullptr);
                runProcAt(tr2, s2L.data() + at, s2R.data() + at, o2L.data(), o2R.data(), at,
                          b == 0 ? &off : (b == 2 ? &ahead : nullptr));
                CHECK(tr2.getLatencySamples() == 77);
                for (int i = 0; i < blk; ++i) {
                    mInL[i] = o1L[i] + 0.5f * o2L[i];
                    mInR[i] = o1R[i] + 0.5f * o2R[i];
                }
                runProcAt(mp, mInL.data(), mInR.data(), mOutL.data(), mOutR.data(), at, nullptr);
                for (int i = 0; i < blk && b % 2 == 1; ++i) CHECK(mOutL[i] == 0.0f && mOutR[i] == 0.0f);
            }
        }

        // Muting Track 2 (mixGain = 0) while Track 1 keeps playing -> exact 0.0f silence (free-running synth cancelled!)
        hub.channel(2).setMixGain(0.0f);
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
        hub.channel(2).setMixGain(0.5f);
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
            sl.setMixGain(trk[k].gain);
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

    // 21. Rack-chain Chain End (Grid = 0.25 / kGridRackEnd): reports measured hidden latency + Align Delay to the host
    //     so Live aligns parallel chains inside Instrument / Drum Racks, but never writes to the NULL timeline or
    //     liveNullStats (even with mixGain = 1.0 and across state save/restore).
    {
        hub.resetAll();
        const int blk = 256;
        PdcFixer::PdcFixerProcessor rackEnd;
        setupProc(rackEnd);
        auto& sl = hub.channel(4);
        sl.startCount.store(1);
        sl.measuredLatency.store(120);
        sl.manualAtPing.store(20);
        sl.preAtPing.store(20);
        sl.setMixGain(1.0f);
        sl.nullDelay.store(0);

        SimpleParamChanges init;
        init.add(PdcFixer::kParamRole, 0.0);
        init.add(PdcFixer::kParamPosition, 0.0);
        init.add(PdcFixer::kParamChannel, 3.0 / (PdcFixer::kMaxChannels - 1));  // ch 4
        init.add(PdcFixer::kParamGrid, 0.25);                                    // kGridRackEnd = 1
        init.add(PdcFixer::kParamManualLatency, 20.0 / PdcFixer::kMaxManualLatency);
        init.add(PdcFixer::kParamPreLatency, 20.0 / PdcFixer::kMaxManualLatency);

        PdcFixer::PdcMasterProcessor mp;
        CHECK(mp.initialize(nullptr) == Steinberg::kResultOk);
        Steinberg::Vst::ProcessSetup ps{};
        ps.processMode = Steinberg::Vst::kRealtime;
        ps.symbolicSampleSize = Steinberg::Vst::kSample32;
        ps.maxSamplesPerBlock = blk;
        ps.sampleRate = 48000.0;
        CHECK(mp.setupProcessing(ps) == Steinberg::kResultOk);
        CHECK(mp.setActive(true) == Steinberg::kResultOk);

        std::vector<float> sL(blk * 6), sR(blk * 6), oL(blk), oR(blk), zL(blk, 0.0f), zR(blk, 0.0f), mL(blk), mR(blk);
        fillTestAudio(sL, sR, blk * 6, 4242);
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

        runBlock(rackEnd, sL.data(), sR.data(), oL.data(), oR.data(), blk, &init);
        master();
        CHECK(rackEnd.getLatencySamples() == 120u);  // 120 measured + 20 pre - 20 manual = 120 unreported
        CHECK(sl.inRack.load());
        int maxU = -1;
        CHECK(hub.liveNullStats(maxU) == 0 && maxU == 0);

        hub.setLiveNullEnabled(true);
        for (int b = 1; b < 4; ++b) {
            runBlock(rackEnd, sL.data() + b * blk, sR.data() + b * blk, oL.data(), oR.data(), blk, nullptr);
            master();
            for (int i = 0; i < blk; ++i) CHECK(mL[i] == 0.0f && mR[i] == 0.0f);
        }

        VecStream saved;
        CHECK(rackEnd.getState(&saved) == Steinberg::kResultOk);
        CHECK(rackEnd.terminate() == Steinberg::kResultOk);

        // Reloaded from state (window closed, mixGain still 1.0): Grid = kGridRackEnd stays restored and silent on NULL
        PdcFixer::PdcFixerProcessor restored;
        setupProc(restored);
        saved.rewind();
        CHECK(restored.setState(&saved) == Steinberg::kResultOk);
        sl.startCount.store(1);
        for (int b = 4; b < 6; ++b) {
            runBlock(restored, sL.data() + b * blk, sR.data() + b * blk, oL.data(), oR.data(), blk, nullptr);
            master();
            for (int i = 0; i < blk; ++i) CHECK(mL[i] == 0.0f && mR[i] == 0.0f);
        }
        CHECK(restored.getLatencySamples() == 120u);
        CHECK(sl.inRack.load());

        hub.setLiveNullEnabled(false);
        sl.startCount.store(0);
        CHECK(restored.terminate() == Steinberg::kResultOk);
        CHECK(mp.terminate() == Steinberg::kResultOk);
    }
}
