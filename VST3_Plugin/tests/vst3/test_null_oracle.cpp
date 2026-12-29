#include "harness.h"

#include "master/pdc_master_spectrum.h"
#include "master/pdc_remote_client.h"

#include <cstdlib>
#include <fstream>

using namespace pdc_test;

// Independent oracle for the live NULL monitor and the DIFF analyzer.
//
// A tiny host is simulated sample by sample, with no code shared with the plug-in's null logic:
//   dry source -> chain (non-linear + filtered, so it is not just a delay) -> delay of declared + unreported latency
//   -> PDCFixer Listener (Chain End) -> Live's PDC delay -> fader gain -> Master mix -> PDCFixer Control
// With y_k(t) the chain output without its latency, Live compensates
//   FIXED  (unreported latency reported to Live): y_k(T - Lmax)          Lmax = max_k(declared + unreported)
//   BYPASS (only declared latency compensated):   y_k(T - Lmax - U_k)    (track k ends up U_k late)
// so the NULL monitor must play  r(T) = sum_k g_k * (y_k(T - Lmax) - y_k(T - Lmax - U_k))  and the DIFF analyzer's
// ORIG trace must equal the BYPASS mix  FIXED - r.  Everything is checked sample-exact against that oracle for
// random callback sizes (including 1-sample blocks), mixed latencies, gains, mute, stereo and NULL / DIFF toggling.

namespace {

struct TrackSpec {
    int ch;
    int declared;    // latency Live knows about (LOM)
    int unreported;  // latency the plug-ins hide: what PING ALL measures
    float gain;      // diagonal fader gain (used when gLL < 0)
    float gLL = -1.0f;
    float gLR = 0.0f;
    float gRL = 0.0f;
    float gRR = -1.0f;
    void matrix(float& ll, float& lr, float& rl, float& rr) const {
        if (gLL < 0.0f) {
            ll = gain; lr = 0.0f; rl = 0.0f; rr = gain;
        } else {
            ll = gLL; lr = gLR; rl = gRL; rr = gRR;
        }
    }
};

struct Lcg {
    uint32_t s;
    float next() {  // [-1, 1)
        s = s * 1664525u + 1013904223u;
        return static_cast<float>(static_cast<int32_t>(s)) * (1.0f / 2147483648.0f);
    }
    uint32_t nextU(uint32_t n) {
        s = s * 1664525u + 1013904223u;
        return (s >> 8) % n;
    }
};

// Time-invariant, non-linear chain: one-pole low-pass summed with the input, then tanh.
void renderChain(const std::vector<float>& in, std::vector<float>& y, uint32_t seedSalt) {
    y.assign(in.size(), 0.0f);
    float lp = 0.0f;
    const float a = 0.05f + 0.02f * static_cast<float>(seedSalt % 7);
    for (size_t i = 0; i < in.size(); ++i) {
        lp += a * (in[i] - lp);
        y[i] = 0.7f * std::tanh(1.4f * (in[i] + 0.8f * lp));
    }
}

inline float at(const std::vector<float>& v, long t) {
    return (t >= 0 && t < static_cast<long>(v.size())) ? v[static_cast<size_t>(t)] : 0.0f;
}

struct Schedule {
    long sample;
    bool nullOn;
    bool analysisOn;
};

struct Result {
    std::vector<float> mixInL, mixInR, outL, outR;  // Master input / output over the whole run
    std::vector<float> rL, rR;                      // oracle residual
    std::vector<float> bypassL, bypassR;            // oracle BYPASS mix
    std::vector<float> fixedL, fixedR;              // oracle FIXED mix
    std::vector<std::vector<float>> trackOutL;      // listener outputs (must equal their inputs bit-exactly)
    std::vector<std::vector<float>> trackInL;
};

// Runs one scenario. `blocks` is the callback-size pattern (cycled). Returns after checking everything.
void runScenario(const char* label, const std::vector<TrackSpec>& specs, const std::vector<int>& blocks, long total,
                 const std::vector<Schedule>& schedule, bool checkRing) {
    auto& hub = PdcFixer::PdcHub::instance();
    hub.resetAll();
    const size_t nTr = specs.size();
    int lmax = 0;
    for (const auto& t : specs) lmax = std::max(lmax, t.declared + t.unreported);
    int maxU = 0, cmax = 0;
    for (const auto& t : specs) {
        maxU = std::max(maxU, t.unreported);
        cmax = std::max(cmax, lmax - (t.declared + t.unreported));
    }

    // 1. dry sources, chains, latency delays (the signal each listener sees at its input)
    std::vector<std::vector<float>> inL(nTr), inR(nTr), yL(nTr), yR(nTr), sL(nTr), sR(nTr), lisL(nTr), lisR(nTr);
    for (size_t k = 0; k < nTr; ++k) {
        Lcg rng{static_cast<uint32_t>(12345 + 977 * k)};
        inL[k].resize(static_cast<size_t>(total));
        inR[k].resize(static_cast<size_t>(total));
        for (long i = 0; i < total; ++i) {
            const double ph = static_cast<double>(i) / 48000.0;
            const float imp = (i % (211 + 13 * static_cast<long>(k)) == 0) ? 0.9f : 0.0f;
            inL[k][static_cast<size_t>(i)] = 0.35f * rng.next() + 0.3f * static_cast<float>(std::sin(6.2831853 * (110.0 + 55.0 * k) * ph)) + imp;
            inR[k][static_cast<size_t>(i)] = 0.30f * rng.next() + 0.3f * static_cast<float>(std::cos(6.2831853 * (170.0 + 31.0 * k) * ph)) - 0.5f * imp;
        }
        renderChain(inL[k], yL[k], static_cast<uint32_t>(k));
        renderChain(inR[k], yR[k], static_cast<uint32_t>(k + 3));
        const long lat = specs[k].declared + specs[k].unreported;
        sL[k].resize(static_cast<size_t>(total));
        sR[k].resize(static_cast<size_t>(total));
        for (long i = 0; i < total; ++i) {
            sL[k][static_cast<size_t>(i)] = at(yL[k], i - lat);
            sR[k][static_cast<size_t>(i)] = at(yR[k], i - lat);
        }
        lisL[k].assign(static_cast<size_t>(total), 0.0f);
        lisR[k].assign(static_cast<size_t>(total), 0.0f);
    }

    // 2. oracle mixes
    Result res;
    res.rL.assign(static_cast<size_t>(total), 0.0f);
    res.rR = res.rL;
    res.bypassL = res.rL;
    res.bypassR = res.rL;
    res.fixedL = res.rL;
    res.fixedR = res.rL;
    for (long T = 0; T < total; ++T) {
        double rl = 0, rr = 0, bl = 0, br = 0, fl = 0, fr = 0;
        for (size_t k = 0; k < nTr; ++k) {
            float gLL, gLR, gRL, gRR;
            specs[k].matrix(gLL, gLR, gRL, gRR);
            const long f = T - lmax;
            const long b = T - lmax - specs[k].unreported;
            const float fL = at(yL[k], f), fR = at(yR[k], f);
            const float bL = at(yL[k], b), bR = at(yR[k], b);
            fl += gLL * fL + gLR * fR;
            fr += gRL * fL + gRR * fR;
            bl += gLL * bL + gLR * bR;
            br += gRL * bL + gRR * bR;
            rl += gLL * (fL - bL) + gLR * (fR - bR);
            rr += gRL * (fL - bL) + gRR * (fR - bR);
        }
        const size_t i = static_cast<size_t>(T);
        res.rL[i] = static_cast<float>(rl);
        res.rR[i] = static_cast<float>(rr);
        res.bypassL[i] = static_cast<float>(bl);
        res.bypassR[i] = static_cast<float>(br);
        res.fixedL[i] = static_cast<float>(fl);
        res.fixedR[i] = static_cast<float>(fr);
    }

    // 3. plug-ins
    std::vector<std::unique_ptr<PdcFixer::PdcFixerProcessor>> procs;
    std::vector<SimpleParamChanges> setup(nTr);
    for (size_t k = 0; k < nTr; ++k) {
        procs.emplace_back(new PdcFixer::PdcFixerProcessor());
        setupProc(*procs.back());
        auto& sl = hub.channel(specs[k].ch);
        sl.startCount.store(1);
        sl.measuredLatency.store(specs[k].declared + specs[k].unreported);  // what PING ALL measured
        float gLL, gLR, gRL, gRR;
        specs[k].matrix(gLL, gLR, gRL, gRR);
        sl.setMixMatrix(gLL, gLR, gRL, gRR);
        sl.nullDelay.store(lmax - (specs[k].declared + specs[k].unreported));  // Remote Script: latest - this End's input
        setup[k].add(PdcFixer::kParamRole, 0.0);
        setup[k].add(PdcFixer::kParamPosition, 0.0);
        setup[k].add(PdcFixer::kParamChannel, static_cast<double>(specs[k].ch - 1) / (PdcFixer::kMaxChannels - 1));
        setup[k].add(PdcFixer::kParamManualLatency,
                     static_cast<double>(specs[k].declared) / static_cast<double>(PdcFixer::kMaxManualLatency));
        if (specs[k].unreported > PdcFixer::kMaxPingUnreported) {
            // More than a ping may claim by itself: the user confirmed it (LONG). The background thread then gets
            // the longer buffer; here it is done at once.
            setup[k].add(PdcFixer::kParamLongLatency,
                         static_cast<double>(specs[k].unreported) / PdcFixer::kMaxLongUnreported);
            float z = 0.0f, a = 0.0f, b = 0.0f;
            runBlock(*procs[k], &z, &z, &a, &b, 1, &setup[k], false);
            PdcFixer::DelayBufferService::instance().serviceNow();
        }
    }
    PdcFixer::PdcMasterProcessor mp;
    CHECK(mp.initialize(nullptr) == Steinberg::kResultOk);
    Steinberg::Vst::ProcessSetup ps{};
    ps.processMode = Steinberg::Vst::kRealtime;
    ps.symbolicSampleSize = Steinberg::Vst::kSample32;
    ps.maxSamplesPerBlock = 32768;
    ps.sampleRate = 48000.0;
    CHECK(mp.setupProcessing(ps) == Steinberg::kResultOk);
    CHECK(mp.setActive(true) == Steinberg::kResultOk);
    auto ring = PdcFixer::MasterSpectrumRegistry::instance().getOrCreate(0);
    ring->reset();

    res.mixInL.assign(static_cast<size_t>(total), 0.0f);
    res.mixInR = res.mixInL;
    res.outL = res.mixInL;
    res.outR = res.mixInL;

    // 4. run the callbacks
    long pos = 0;
    size_t bi = 0;
    size_t schedIdx = 0;
    long analysisOnSince = -1;
    bool nullOn = false, analysisOn = false;
    std::vector<float> oL, oR, mL, mR, moL, moR;
    bool firstBlock = true;
    std::vector<std::pair<long, long>> skip;  // callbacks longer than kMaxNullBlock: no residual until recovered
    while (pos < total) {
        while (schedIdx < schedule.size() && schedule[schedIdx].sample <= pos) {
            const auto& ev = schedule[schedIdx++];
            if (ev.nullOn != nullOn) {
                nullOn = ev.nullOn;
                hub.setLiveNullEnabled(nullOn);
            }
            if (ev.analysisOn != analysisOn) {
                analysisOn = ev.analysisOn;
                hub.setNullAnalysisEnabled(analysisOn);
                analysisOnSince = analysisOn ? pos : -1;
            }
        }
        // next event bounds the block so toggles land exactly on a callback boundary
        int n = blocks[bi++ % blocks.size()];
        n = static_cast<int>(std::min<long>(n, total - pos));
        if (schedIdx < schedule.size()) n = static_cast<int>(std::min<long>(n, schedule[schedIdx].sample - pos));
        oL.assign(static_cast<size_t>(n), 0.0f);
        oR = oL;
        mL = oL;
        mR = oL;
        moL = oL;
        moR = oL;
        for (size_t k = 0; k < nTr; ++k) {
            std::vector<float> aL(sL[k].begin() + pos, sL[k].begin() + pos + n);
            std::vector<float> aR(sR[k].begin() + pos, sR[k].begin() + pos + n);
            runBlock(*procs[k], aL.data(), aR.data(), oL.data(), oR.data(), n, firstBlock ? &setup[k] : nullptr, true);
            for (int i = 0; i < n; ++i) {
                lisL[k][static_cast<size_t>(pos + i)] = oL[static_cast<size_t>(i)];
                lisR[k][static_cast<size_t>(pos + i)] = oR[static_cast<size_t>(i)];
            }
        }
        // Live's PDC delay + fader, then the Master mix
        for (int i = 0; i < n; ++i) {
            const long T = pos + i;
            double l = 0, r = 0;
            for (size_t k = 0; k < nTr; ++k) {
                const long c = lmax - (specs[k].declared + specs[k].unreported);
                float gLL, gLR, gRL, gRR;
                specs[k].matrix(gLL, gLR, gRL, gRR);
                const float xL = at(lisL[k], T - c), xR = at(lisR[k], T - c);
                l += gLL * xL + gLR * xR;
                r += gRL * xL + gRR * xR;
            }
            mL[static_cast<size_t>(i)] = static_cast<float>(l);
            mR[static_cast<size_t>(i)] = static_cast<float>(r);
        }
        {
            Steinberg::Vst::AudioBusBuffers inBus{}, outBus{};
            float* inCh[2] = {mL.data(), mR.data()};
            float* outCh[2] = {moL.data(), moR.data()};
            inBus.numChannels = outBus.numChannels = 2;
            inBus.channelBuffers32 = inCh;
            outBus.channelBuffers32 = outCh;
            Steinberg::Vst::ProcessContext ctx{};
            ctx.state = Steinberg::Vst::ProcessContext::kPlaying;
            ctx.sampleRate = 48000.0;
            Steinberg::Vst::ProcessData pd{};
            pd.processMode = Steinberg::Vst::kRealtime;
            pd.symbolicSampleSize = Steinberg::Vst::kSample32;
            pd.numSamples = n;
            pd.numInputs = pd.numOutputs = 1;
            pd.inputs = &inBus;
            pd.outputs = &outBus;
            pd.processContext = &ctx;
            CHECK(mp.process(pd) == Steinberg::kResultOk);
        }
        for (int i = 0; i < n; ++i) {
            const size_t t = static_cast<size_t>(pos + i);
            res.mixInL[t] = mL[static_cast<size_t>(i)];
            res.mixInR[t] = mR[static_cast<size_t>(i)];
            res.outL[t] = moL[static_cast<size_t>(i)];
            res.outR[t] = moR[static_cast<size_t>(i)];
        }
        firstBlock = false;
        if (n > PdcFixer::PdcHub::kMaxNullBlock) skip.emplace_back(pos, pos + n + cmax + 4096);
        pos += n;
    }

    // 5. checks
    // 5a. the simulated host really builds the FIXED mix (the listener is transparent, Live's PDC is modelled right)
    for (long T = 0; T < total; ++T) {
        const size_t i = static_cast<size_t>(T);
        if (std::fabs(res.mixInL[i] - res.fixedL[i]) > 1e-5f || std::fabs(res.mixInR[i] - res.fixedR[i]) > 1e-5f) {
            std::cerr << "[" << label << "] host model mismatch at " << T << "\n";
            std::exit(1);
        }
    }
    // 5b. every listener reports exactly its unreported latency to Live (declared latency is the plug-ins' own)
    for (size_t k = 0; k < nTr; ++k) {
        CHECK(static_cast<int>(procs[k]->getLatencySamples()) == specs[k].unreported);
        for (long T = 0; T < total; ++T) {  // bit-exact passthrough
            const size_t i = static_cast<size_t>(T);
            if (lisL[k][i] != sL[k][i] || lisR[k][i] != sR[k][i]) {
                std::cerr << "[" << label << "] listener " << k << " altered audio at " << T << "\n";
                std::exit(1);
            }
        }
    }
    // 5c. Master output vs oracle
    const long warm = cmax + 64 + 8;  // residuals are written up to C_k ahead; 64 smp NULL fade
    const long startup = blocks[0];   // the very first callback never writes: Master has not run yet
    double energy = 0.0;
    long compared = 0, exactPass = 0;
    float worst = 0.0f;
    for (long T = 0; T < total; ++T) {
        // state at T from the schedule: NULL on/off, and since when the null bus has been wanted without a break
        bool on = false, bus = false, analysis = false;
        long onSince = -1, offSince = 0, busSince = -1;
        for (const auto& ev : schedule) {
            if (ev.sample > T) break;
            if (ev.nullOn && !on) { on = true; onSince = ev.sample; }
            if (!ev.nullOn && on) { on = false; offSince = ev.sample; }
            analysis = ev.analysisOn;
            const bool wanted = on || analysis;
            if (wanted && !bus) busSince = ev.sample;
            bus = wanted;
        }
        const size_t i = static_cast<size_t>(T);
        bool skipped = false;
        for (const auto& r : skip) skipped = skipped || (T >= r.first && T < r.second);
        if (on && !skipped && busSince >= 0 && T >= onSince + 64 && T >= busSince + warm + (busSince == 0 ? startup : 0)) {
            const float eL = res.rL[i], eR = res.rR[i];
            const float d = std::max(std::fabs(res.outL[i] - eL), std::fabs(res.outR[i] - eR));
            worst = std::max(worst, d);
            if (d > 2e-6f) {
                std::cerr << "[" << label << "] NULL mismatch at " << T << ": got " << res.outL[i] << "/" << res.outR[i]
                          << " expected " << eL << "/" << eR << "\n";
                std::exit(1);
            }
            energy += static_cast<double>(eL) * eL;
            ++compared;
        } else if (!on && T >= offSince + 64) {
            if (res.outL[i] != res.mixInL[i] || res.outR[i] != res.mixInR[i]) {
                std::cerr << "[" << label << "] NULL off but output is not bit-exact passthrough at " << T << "\n";
                std::exit(1);
            }
            ++exactPass;
        }
    }
    CHECK(compared > 0 || !schedule.front().nullOn);
    std::cout << "  [" << label << "] " << compared << " NULL samples within " << worst << " of oracle (rms residual "
              << std::sqrt(energy / std::max<long>(1, compared)) << "), " << exactPass << " bit-exact passthrough samples\n";

    // 5d. DIFF analyzer ring: FIXED == mix, ORIG == BYPASS mix, DIFF == NULL residual
    if (checkRing) {
        CHECK(analysisOnSince >= 0);
        const int win = PdcFixer::SpectrumDiffAnalyzer::kFftN;
        CHECK(total - analysisOnSince >= win + cmax + 8 + blocks[0]);
        std::vector<float> fixedBuf(static_cast<size_t>(win)), origBuf(static_cast<size_t>(win));
        double sr = 0.0;
        uint64_t wp = 0;
        CHECK(ring->copyWindow(fixedBuf.data(), origBuf.data(), win, sr, wp));
        float worstRing = 0.0f;
        for (int i = 0; i < win; ++i) {
            const size_t t = static_cast<size_t>(total - win + i);
            const float mix = 0.5f * (res.mixInL[t] + res.mixInR[t]);
            const float byp = 0.5f * (res.bypassL[t] + res.bypassR[t]);
            worstRing = std::max(worstRing, std::max(std::fabs(fixedBuf[static_cast<size_t>(i)] - mix),
                                                     std::fabs(origBuf[static_cast<size_t>(i)] - byp)));
        }
        // The old analyzer built ORIG by delaying the whole mix by the largest latency. Show that it is not the BYPASS mix.
        float legacyDev = 0.0f;
        for (int i = 0; i < win; ++i) {
            const long t = total - win + i;
            const float legacy = 0.5f * (at(res.mixInL, t - lmax) + at(res.mixInR, t - lmax));
            const float byp = 0.5f * (res.bypassL[static_cast<size_t>(t)] + res.bypassR[static_cast<size_t>(t)]);
            legacyDev = std::max(legacyDev, std::fabs(legacy - byp));
        }
        std::cout << "  [" << label << "] DIFF ring: worst FIXED/ORIG deviation " << worstRing
                  << " (the old delayed-mix ORIG would be off by " << legacyDev << ")\n";
        if (nTr > 1 && maxU > 0) CHECK(legacyDev > 0.05f);
        CHECK(worstRing < 2e-6f);
    }

    hub.setLiveNullEnabled(false);
    hub.setNullAnalysisEnabled(false);
    for (auto& p : procs) CHECK(p->terminate() == Steinberg::kResultOk);
    CHECK(mp.terminate() == Steinberg::kResultOk);
    for (const auto& t : specs) hub.channel(t.ch).startCount.store(0);
}

}  // namespace

void runNullOracleTests() {
    std::cout << "NULL / DIFF oracle (simulated host):\n";
    const std::vector<TrackSpec> mixed = {
        {1, 0, 77, 0.5f},       // synth chain, 77 smp hidden
        {2, 512, 0, 1.0f},      // well-behaved plug-ins: contributes no residual
        {3, 1024, 333, 1.0f},   // long chain with hidden latency
        {4, 64, 1, 2.0f},       // 1 sample hidden, boosted fader (+6 dB)
        {5, 2048, 1500, 0.25f}, // very late track, hidden latency near the plausibility limit
        {6, 0, 200, 0.0f},      // muted: must not leak anything
    };
    const std::vector<int> mixedBlocks = {512, 1, 64, 1023, 7, 2048, 128, 480, 33, 1, 1, 256};
    const long total = 48000;

    // A. NULL on the whole time, random callback sizes
    runScenario("NULL on, mixed latencies", mixed, mixedBlocks, total, {{0, true, false}}, false);
    // B. NULL off, DIFF panel open: bit-exact passthrough, but the analyzer sees the same residual
    runScenario("DIFF only", mixed, mixedBlocks, total, {{0, false, true}}, true);
    // C. NULL and DIFF both on
    runScenario("NULL + DIFF", mixed, mixedBlocks, total, {{0, true, true}}, true);
    // D. NULL toggled repeatedly (also while blocks are 1 sample), DIFF toggled once
    runScenario("NULL toggling", mixed, {1, 1, 1, 300, 64, 17, 512, 1, 90}, total,
                {{0, false, false}, {6000, true, false}, {13001, false, true}, {20000, true, true}, {28011, false, true},
                 {30000, true, true}, {45000, true, true}},
                true);
    // E. fixed latencies only: nothing to null. NULL output is exactly 0.0f once faded in, DIFF ORIG == FIXED
    runScenario("no unreported latency", {{1, 0, 0, 1.0f}, {2, 700, 0, 0.7f}, {3, 31, 0, 1.0f}}, mixedBlocks, 20000,
                {{0, true, true}}, true);
    // G. one callback far longer than the null timeline can serve (offline bounce with a huge buffer): residuals
    //    are dropped for that block, the timeline is cleared, and nothing stale resurfaces when it wraps around
    {
        std::vector<int> big(40, 512);
        big.push_back(20000);
        big.insert(big.end(), 300, 512);
        runScenario("oversized callback", mixed, big, 190000, {{0, true, false}}, false);
    }
    // F. a single track
    runScenario("single track", {{9, 0, 1500, 1.0f}}, {480, 480, 960}, 24000, {{0, true, true}}, true);

    // F2. P2-1: hidden latency far above what a ping may claim by itself, once the user has confirmed it
    runScenario("long hidden latency", {{1, 0, 6000, 0.8f}, {2, 500, 20000, 1.0f}, {3, 131, 300, 0.7f}, {4, 64, 0, 1.0f}},
                mixedBlocks, 60000, {{0, true, true}}, true);
    runScenario("longest hidden latency", {{1, 0, PdcFixer::kMaxLongUnreported, 1.0f}, {2, 9555, 0, 1.0f}},
                {512, 4096, 77}, 90000, {{0, true, true}}, true);

    // H. P0-1 stereo balance pan, split-stereo pan (L<->R swap & mono collapse), and A/B crossfader
    const std::vector<TrackSpec> stereoPanned = {
        {1, 128, 77, 1.0f, 1.0f, 0.0f, 0.0f, 0.0f},     // hard-left stereo balance
        {2, 0, 131, 1.0f, 0.0f, 0.0f, 0.0f, 0.75f},     // hard-right stereo balance @ -2.5 dB
        {3, 512, 42, 1.0f, 0.0f, 0.8f, 0.8f, 0.0f},     // split-stereo pan: L and R swapped!
        {4, 256, 95, 1.0f, 0.5f, 0.5f, 0.5f, 0.5f},     // split-stereo pan: mono sum
    };
    runScenario("stereo & split pan", stereoPanned, {512, 127, 64, 300}, 32000, {{0, true, true}}, true);

    // I. P0-4 fast-path gains.json polling in RemoteBridgeClient updates PdcHub 2x2 stereo matrices immediately
    {
        auto& hub = PdcFixer::PdcHub::instance();
        hub.resetAll();
        const char* prev = std::getenv("PDCFIXER_IPC_DIR");
        const std::string prevStr = prev ? prev : "";
#ifdef _WIN32
        const char* temp = std::getenv("TEMP");
        const std::string tmpDir = std::string(temp ? temp : ".") + "\\pdcfixer_gains_test";
        ::_putenv_s("PDCFIXER_IPC_DIR", tmpDir.c_str());
#else
        const std::string tmpDir = "/tmp/pdcfixer_gains_test";
        ::setenv("PDCFIXER_IPC_DIR", tmpDir.c_str(), 1);
#endif
        {
            PdcFixer::RemoteBridgeClient cli;
            std::ofstream ofs(tmpDir + "/gains.json", std::ios::binary | std::ios::trunc);
            ofs << "{\"ts\":12345678,\"g\":[[3,10000,0,0,0],[5,0,0,7500,2500]]}";
            ofs.close();
            CHECK(cli.pollGainsNow());
            CHECK(!cli.pollGainsNow()); // same ts -> no redundant rewrite
            CHECK(std::fabs(hub.channel(3).mixGainL.load() - 1.0f) < 1e-4f);
            CHECK(hub.channel(3).mixGainR.load() == 0.0f);
            CHECK(std::fabs(hub.channel(5).mixCrossLR.load() - 0.75f) < 1e-4f);
            CHECK(std::fabs(hub.channel(5).mixCrossRL.load() - 0.25f) < 1e-4f);
        }
#ifdef _WIN32
        ::_putenv_s("PDCFIXER_IPC_DIR", prevStr.c_str());  // an empty value removes it
#else
        if (prev) ::setenv("PDCFIXER_IPC_DIR", prevStr.c_str(), 1);
        else ::unsetenv("PDCFIXER_IPC_DIR");
#endif
        std::remove((tmpDir + "/gains.json").c_str());
    }

    // J. P0-5: Host-skipped callbacks (kContTimeValid jump) & setProcessing(false/true) reset unrepFilled_
    //    so a resumed track never differences against stale pre-gap history.
    {
        auto& hub = PdcFixer::PdcHub::instance();
        hub.resetAll();
        constexpr int blk = 128;
        constexpr int unrep = 40;
        PdcFixer::PdcFixerProcessor tr1;
        setupProc(tr1);
        hub.channel(1).startCount.store(1);
        hub.channel(1).measuredLatency.store(unrep);
        hub.channel(1).setMixGain(1.0f);
        SimpleParamChanges p1;
        p1.add(PdcFixer::kParamRole, 0.0);
        p1.add(PdcFixer::kParamPosition, 0.0);
        p1.add(PdcFixer::kParamChannel, 0.0);

        PdcFixer::PdcMasterProcessor mp;
        CHECK(mp.initialize(nullptr) == Steinberg::kResultOk);
        Steinberg::Vst::ProcessSetup ps{};
        ps.processMode = Steinberg::Vst::kRealtime;
        ps.symbolicSampleSize = Steinberg::Vst::kSample32;
        ps.maxSamplesPerBlock = blk;
        ps.sampleRate = 48000.0;
        CHECK(mp.setupProcessing(ps) == Steinberg::kResultOk);
        CHECK(mp.setActive(true) == Steinberg::kResultOk);
        hub.setLiveNullEnabled(true);

        std::vector<float> hotL(blk, 0.8f), hotR(blk, 0.8f), zL(blk, 0.0f), zR(blk, 0.0f);
        std::vector<float> oL(blk), oR(blk), mOutL(blk), mOutR(blk);
        auto runCont = [&](Steinberg::Vst::AudioEffect& fx, const float* iL, const float* iR,
                           float* outL, float* outR, int64_t contPos, SimpleParamChanges* pc) {
            Steinberg::Vst::AudioBusBuffers inBus{}, outBus{};
            float* inCh[2] = {const_cast<float*>(iL), const_cast<float*>(iR)};
            float* outCh[2] = {outL, outR};
            inBus.numChannels = outBus.numChannels = 2;
            inBus.channelBuffers32 = inCh;
            outBus.channelBuffers32 = outCh;
            Steinberg::Vst::ProcessContext ctx{};
            ctx.state = Steinberg::Vst::ProcessContext::kPlaying | Steinberg::Vst::ProcessContext::kContTimeValid;
            ctx.sampleRate = 48000.0;
            ctx.continousTimeSamples = contPos;
            Steinberg::Vst::ProcessData pd{};
            pd.processMode = Steinberg::Vst::kRealtime;
            pd.symbolicSampleSize = Steinberg::Vst::kSample32;
            pd.numSamples = blk;
            pd.numInputs = pd.numOutputs = 1;
            pd.inputs = &inBus;
            pd.outputs = &outBus;
            pd.inputParameterChanges = pc;
            pd.processContext = &ctx;
            CHECK(fx.process(pd) == Steinberg::kResultOk);
        };

        // Block 0 & 1: warm Track 1's history with +0.8f DC while Master drains
        runCont(tr1, hotL.data(), hotR.data(), oL.data(), oR.data(), 0, &p1);
        runCont(mp, zL.data(), zR.data(), mOutL.data(), mOutR.data(), 0, nullptr);
        runCont(tr1, hotL.data(), hotR.data(), oL.data(), oR.data(), blk, nullptr);
        runCont(mp, zL.data(), zR.data(), mOutL.data(), mOutR.data(), blk, nullptr);

        // Host SKIPS Track 1 for block 2 (contPos=256), Master still runs; then Track 1 resumes at contPos=384
        // with 0.0f input -> MUST NOT emit (0.0 - 0.8) = -0.8f stale-history click!
        runCont(mp, zL.data(), zR.data(), mOutL.data(), mOutR.data(), 2 * blk, nullptr);
        runCont(tr1, zL.data(), zR.data(), oL.data(), oR.data(), 3 * blk, nullptr);
        runCont(mp, zL.data(), zR.data(), mOutL.data(), mOutR.data(), 3 * blk, nullptr);
        for (int i = 0; i < blk; ++i) {
            CHECK(std::fabs(mOutL[static_cast<size_t>(i)]) < 1e-6f);
        }

        // Also check setProcessing(false -> true) resets history
        runCont(tr1, hotL.data(), hotR.data(), oL.data(), oR.data(), 4 * blk, nullptr);
        runCont(mp, zL.data(), zR.data(), mOutL.data(), mOutR.data(), 4 * blk, nullptr);
        CHECK(tr1.setProcessing(false) == Steinberg::kResultOk);
        CHECK(tr1.setProcessing(true) == Steinberg::kResultOk);
        runCont(tr1, zL.data(), zR.data(), oL.data(), oR.data(), 5 * blk, nullptr);
        runCont(mp, zL.data(), zR.data(), mOutL.data(), mOutR.data(), 5 * blk, nullptr);
        for (int i = 0; i < blk; ++i) {
            CHECK(std::fabs(mOutL[static_cast<size_t>(i)]) < 1e-6f);
        }

        CHECK(tr1.terminate() == Steinberg::kResultOk);
        CHECK(mp.terminate() == Steinberg::kResultOk);
    }

    // K. P0-2: Linear return send route (including Sends Only track) contributes exact send residual at return's nullDelay
    {
        auto& hub = PdcFixer::PdcHub::instance();
        hub.resetAll();
        constexpr int blk = 256;
        constexpr int unrep = 32;
        constexpr int retNullDelay = 64;
        PdcFixer::PdcFixerProcessor tr1;
        setupProc(tr1);
        hub.channel(1).startCount.store(1);
        hub.channel(1).measuredLatency.store(unrep);
        hub.channel(1).setMixGain(0.0f); // e.g. Sends Only track: direct path is 0
        hub.channel(1).setSendRoute(0, retNullDelay, 0.5f, 0.0f, 0.0f, 0.5f);
        SimpleParamChanges p1;
        p1.add(PdcFixer::kParamRole, 0.0);
        p1.add(PdcFixer::kParamPosition, 0.0);
        p1.add(PdcFixer::kParamChannel, 0.0);

        PdcFixer::PdcMasterProcessor mp;
        CHECK(mp.initialize(nullptr) == Steinberg::kResultOk);
        Steinberg::Vst::ProcessSetup ps{};
        ps.processMode = Steinberg::Vst::kRealtime;
        ps.symbolicSampleSize = Steinberg::Vst::kSample32;
        ps.maxSamplesPerBlock = blk;
        ps.sampleRate = 48000.0;
        CHECK(mp.setupProcessing(ps) == Steinberg::kResultOk);
        CHECK(mp.setActive(true) == Steinberg::kResultOk);
        hub.setLiveNullEnabled(true);

        std::vector<float> sL, sR;
        fillTestAudio(sL, sR, blk * 3, 77);
        std::vector<float> oL(blk), oR(blk), mOutL(blk * 3, 0.0f), mOutR(blk * 3, 0.0f);
        std::vector<float> zL(blk, 0.0f), zR(blk, 0.0f);
        auto runMp = [&](const float* iL, const float* iR, float* outL, float* outR) {
            Steinberg::Vst::AudioBusBuffers inBus{}, outBus{};
            float* inCh[2] = {const_cast<float*>(iL), const_cast<float*>(iR)};
            float* outCh[2] = {outL, outR};
            inBus.numChannels = outBus.numChannels = 2;
            inBus.channelBuffers32 = inCh;
            outBus.channelBuffers32 = outCh;
            Steinberg::Vst::ProcessContext ctx{};
            ctx.state = Steinberg::Vst::ProcessContext::kPlaying;
            ctx.sampleRate = 48000.0;
            Steinberg::Vst::ProcessData pd{};
            pd.processMode = Steinberg::Vst::kRealtime;
            pd.symbolicSampleSize = Steinberg::Vst::kSample32;
            pd.numSamples = blk;
            pd.numInputs = pd.numOutputs = 1;
            pd.inputs = &inBus;
            pd.outputs = &outBus;
            pd.processContext = &ctx;
            CHECK(mp.process(pd) == Steinberg::kResultOk);
        };
        for (int b = 0; b < 3; ++b) {
            runBlock(tr1, sL.data() + b * blk, sR.data() + b * blk, oL.data(), oR.data(), blk, b == 0 ? &p1 : nullptr);
            runMp(zL.data(), zR.data(), mOutL.data() + b * blk, mOutR.data() + b * blk);
        }
        // After warm-up + retNullDelay + 64-smp fade, Master outputs 0.5 * (s[t - retNullDelay] - s[t - retNullDelay - unrep])
        for (int t = blk + retNullDelay + unrep + 64; t < blk * 3; ++t) {
            const float expL = 0.5f * (sL[static_cast<size_t>(t - retNullDelay)] -
                                       sL[static_cast<size_t>(t - retNullDelay - unrep)]);
            CHECK(std::fabs(mOutL[static_cast<size_t>(t)] - expL) < 1e-5f);
        }
        CHECK(tr1.terminate() == Steinberg::kResultOk);
        CHECK(mp.terminate() == Steinberg::kResultOk);
    }

    // L. P2-3: Randomized latency sets, stereo gains, and callback sizes across fixed seeds
    for (uint32_t seed : {101u, 2026u, 9001u, 424242u}) {
        Lcg rng{seed};
        std::vector<TrackSpec> specs;
        const int nTracks = 2 + static_cast<int>(rng.nextU(4));
        for (int k = 0; k < nTracks; ++k) {
            const int decl = static_cast<int>(rng.nextU(1500));
            const int unrep = (k == 0) ? (10 + static_cast<int>(rng.nextU(800))) : static_cast<int>(rng.nextU(900));
            const float gL = 0.2f + 0.8f * (static_cast<float>(rng.nextU(100)) / 100.0f);
            const float gR = 0.2f + 0.8f * (static_cast<float>(rng.nextU(100)) / 100.0f);
            specs.push_back({k + 1, decl, unrep, 1.0f, gL, 0.0f, 0.0f, gR});
        }
        std::vector<int> blocks;
        for (int i = 0; i < 8; ++i) {
            blocks.push_back(16 + static_cast<int>(rng.nextU(1024)));
        }
        const std::string lbl = "seed_" + std::to_string(seed);
        runScenario(lbl.c_str(), specs, blocks, 24000, {{0, true, true}}, true);
    }
}
