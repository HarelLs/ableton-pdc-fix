#undef NDEBUG  // Release builds would compile every assert() below out
#include <cassert>

#include "core/delay_line.h"
#include "core/pdc_hub.h"
#include "core/ping_correlator.h"
#include "core/sidechain_probe.h"
#include "core/ping_pick.h"
#include "core/switch_delay.h"

#include <cmath>
#include <iostream>
#include <vector>

int main() {
    // 1. Test exact sample-accurate stereo delay line
    {
        PdcFixer::StereoDelayLine dl(4096);
        dl.allocate();
        for (int i = 0; i < 100; ++i) {
            float inL = (i == 0) ? 1.0f : 0.0f;
            float outL = 0.0f, outR = 0.0f;
            dl.processSample(inL, inL, 37, outL, outR);
            if (i == 37) {
                assert(std::fabs(outL - 1.0f) < 1e-6f);
                assert(std::fabs(outR - 1.0f) < 1e-6f);
            } else {
                assert(std::fabs(outL) < 1e-6f);
            }
        }
    }

    // 2. Test Closest-Bar Grid Sync wrap math (120 BPM @ 48 kHz, 4/4: 1 bar = 96000 samples)
    {
        int added = PdcFixer::computeGridWrapDelay(2048, 120.0, 48000.0, 0, 768000);
        assert(added == 93952);
        assert((2048 + added) == 96000);
    }

    // 3. Test in-process Start -> 2048-sample chain -> End ping measurement + Master Lmax
    {
        auto& hub = PdcFixer::PdcHub::instance();
        hub.resetAll();
        hub.channel(1).startCount.fetch_add(1);
        hub.channel(1).endCount.fetch_add(1);
        hub.channel(2).endCount.fetch_add(1);
        hub.channel(2).activeLatency.store(500);

        // Simulate a 2048-sample plugin chain between Start and End on Channel 1
        PdcFixer::StereoDelayLine simulatedChain(4096);
        simulatedChain.allocate();
        hub.requestPing(1);
        assert(hub.channel(1).pingRequested.load());

        // Process 10 blocks of 512 samples
        const int blockSize = 512;
        for (int b = 0; b < 10; ++b) {
            std::vector<float> bufL(blockSize, 0.0f), bufR(blockSize, 0.0f);
            // Start injects impulse
            if (hub.channel(1).pingRequested.exchange(false)) {
                hub.channel(1).pingElapsed.store(0);
                hub.channel(1).pingInFlight.store(true);
                bufL[0] = 1.0f;
            }
            // Pass through 2048-sample plugin chain
            for (int i = 0; i < blockSize; ++i) {
                float oL = 0.0f, oR = 0.0f;
                simulatedChain.processSample(bufL[i], bufR[i], 2048, oL, oR);
                bufL[i] = oL;
                bufR[i] = oR;
            }
            // End detects impulse
            if (hub.channel(1).pingInFlight.load()) {
                int elapsed = hub.channel(1).pingElapsed.load();
                bool found = false;
                for (int i = 0; i < blockSize; ++i) {
                    if (std::fabs(bufL[i]) > 0.25f) {
                        hub.channel(1).measuredLatency.store(elapsed);
                        hub.channel(1).activeLatency.store(elapsed);
                        hub.channel(1).pingInFlight.store(false);
                        found = true;
                        break;
                    }
                    ++elapsed;
                }
                if (!found) hub.channel(1).pingElapsed.store(elapsed);
            }
        }

        assert(hub.channel(1).measuredLatency.load() == 2048);
        assert(hub.computeGlobalMaxLatency() == 2048);
        // Channel 2 (500 smp) should receive 2048 - 500 = 1548 samples in Align Tracks mode
        assert((hub.computeGlobalMaxLatency() - hub.channel(2).activeLatency.load()) == 1548);
    }

    // Regression test: cloning Track 1 (Ch1) and moving clone to Ch2 must NOT wipe out Ch1!
    auto& hub = PdcFixer::PdcHub::instance();
    hub.resetAll();
    hub.channel(1).endCount.fetch_add(1);
    hub.channel(1).activeLatency.store(4096);
    hub.channel(1).endCount.fetch_add(1);
    hub.channel(1).endCount.fetch_sub(1);
    hub.channel(2).endCount.fetch_add(1);
    hub.channel(2).activeLatency.store(0);
    assert(hub.channel(1).hasEnd());
    assert(hub.computeGlobalMaxLatency() == 4096);

    // Closest-bar Grid Sync tests (4/4 and 3/4 at 120 BPM, 48 kHz)
    // 4/4: 1 bar = 96,000 samples
    assert(PdcFixer::computeClosestBarDelay(0, 120.0, 48000.0, 4, 4, 768000) == 0);
    assert(PdcFixer::computeClosestBarDelay(2048, 120.0, 48000.0, 4, 4, 768000) == 93952);
    assert(PdcFixer::computeClosestBarDelay(96000, 120.0, 48000.0, 4, 4, 768000) == 0);
    assert(PdcFixer::computeClosestBarDelay(100000, 120.0, 48000.0, 4, 4, 768000) == 92000);
    // A wrap that doesn't fit the buffer is skipped, never cut short (a partial bar lines up with nothing)
    assert(PdcFixer::computeClosestBarDelay(1000, 120.0, 192000.0, 4, 4, 262143) == 0);
    assert(PdcFixer::computeClosestBarDelay(1000, 1.0e-9, 48000.0, 4, 4, 262143) == 0);
    // 3/4: 1 bar = 72,000 samples
    assert(PdcFixer::computeClosestBarDelay(2048, 120.0, 48000.0, 3, 4, 768000) == 69952);
    // Longer LFO cycles (V-1): 2 bars at 120 BPM / 48 kHz fit the buffer, 4 bars don't and fall back to one bar
    assert(PdcFixer::computeClosestBarDelay(2048, 120.0, 48000.0, 4, 4, 262143, 2) == 192000 - 2048);
    assert(PdcFixer::computeClosestBarDelay(192000, 120.0, 48000.0, 4, 4, 262143, 2) == 0);
    assert(PdcFixer::computeClosestBarDelay(96000, 120.0, 48000.0, 4, 4, 262143, 2) == 96000);
    assert(PdcFixer::computeClosestBarDelay(2048, 120.0, 48000.0, 4, 4, 262143, 4) == 93952);
    assert(PdcFixer::computeClosestBarDelay(2048, 174.0, 44100.0, 4, 4, 262143, 4) == 243310 - 2048);
    assert(PdcFixer::wrapBarsFromGrid(2) == 1 && PdcFixer::wrapBarsFromGrid(0) == 1);  // Grid's old default: one bar
    assert(PdcFixer::wrapBarsFromGrid(3) == 2 && PdcFixer::wrapBarsFromGrid(4) == 4);

    // Global ping-in-flight sync gate test
    hub.channel(7).startCount.store(1);
    hub.requestPing(7);  // no End on the channel: nothing would ever finish this ping
    assert(!hub.channel(7).pingRequested.load());
    hub.channel(7).startCount.store(0);
    assert(!hub.isAnyPingInFlight());
    hub.channel(2).pingInFlight.store(true);
    assert(hub.isAnyPingInFlight());
    hub.channel(2).pingInFlight.store(false);
    assert(!hub.isAnyPingInFlight());

    // Regression test: A/B bypass (Start -> Master -> Start) must preserve measuredLatency
    hub.channel(3).startCount.fetch_add(1);
    hub.channel(3).measuredLatency.store(3072);
    hub.channel(3).startCount.fetch_sub(1); // bypassed to Master
    hub.channel(3).startCount.fetch_add(1); // restored to Start
    assert(hub.channel(3).measuredLatency.load() == 3072);

    // Regression test: requestPing clears stale snapshot fields before re-measuring
    hub.channel(3).manualAtPing.store(2048);
    hub.channel(3).preAtPing.store(64);
    hub.channel(3).endCount.store(1);  // a ping needs both ends
    hub.requestPing(3);
    assert(hub.channel(3).measuredLatency.load() == -1);
    assert(hub.channel(3).manualAtPing.load() == -1);
    assert(hub.channel(3).preAtPing.load() == -1);
    hub.channel(3).endCount.store(0);

    // RT-safety: an unallocated delay line never allocates on the audio path, reports "not valid",
    // and the background DelayBufferService fulfils requestAllocation() off the audio thread.
    {
        PdcFixer::StereoDelayLine lazy;
        float oL = 1.0f, oR = 1.0f;
        assert(!lazy.isReady());
        assert(!lazy.processSample(0.5f, 0.5f, 10, oL, oR));
        assert(oL == 0.0f && oR == 0.0f);
        // 0-sample delay is always a bit-exact pass-through, even without a buffer
        assert(lazy.processSample(0.25f, -0.25f, 0, oL, oR));
        assert(oL == 0.25f && oR == -0.25f);

        lazy.requestAllocation();
        assert(lazy.allocationRequested());
        PdcFixer::DelayBufferService::instance().serviceNow();
        assert(lazy.isReady());
        assert(!lazy.allocationRequested());

        // Warm-up reports invalid until `delay` samples have been written, then returns exact audio
        for (int i = 0; i < 5; ++i) {
            const bool valid = lazy.processSample(static_cast<float>(i + 1), 0.0f, 3, oL, oR);
            assert(valid == (i >= 3));
            if (valid) assert(oL == static_cast<float>(i - 2));
        }
    }

    // Sidechain probe: two keys fire coded bursts in the same rounds; a ducker keyed by key B reacts only in
    // B's rounds, so the End's result spells B's code. Round 3 is the silent control round.
    {
        using PdcFixer::SidechainProbe;
        const double sr = 48000.0;
        const int rounds = 4;
        const int codeA = 0b011, codeB = 0b110, n = 256;
        SidechainProbe startT, endT, keyA, keyB;
        startT.start(rounds, sr, 0);
        endT.start(rounds, sr, 0);
        keyA.start(rounds, sr, 0);
        keyB.start(rounds, sr, 0);
        const int period = endT.timingInfo().period;
        std::vector<float> nL(n), nR(n), aL(n), aR(n), bL(n), bR(n), zero(n, 0.0f), dL(n), dR(n);
        double env = 0.0, energyB[4] = {0, 0, 0, 0};
        long long pos = 0;
        while (endT.active()) {
            startT.renderNoise(nL.data(), nR.data(), n);
            keyA.processEnd(zero.data(), zero.data(), aL.data(), aR.data(), n, codeA);
            keyB.processEnd(zero.data(), zero.data(), bL.data(), bR.data(), n, codeB);
            for (int i = 0; i < n; ++i, ++pos) {
                const int r = static_cast<int>(pos / period);
                if (r < 4) energyB[r] += static_cast<double>(bL[i]) * bL[i];
                env = std::max(static_cast<double>(std::fabs(bL[i])), env * 0.9995);  // fast attack, ~80 ms hold
                const float gain = env > 0.1 ? 0.25f : 1.0f;                          // -12 dB while keyed
                dL[i] = nL[i] * gain;
                dR[i] = nR[i] * gain;
            }
            endT.processEnd(dL.data(), dR.data(), dL.data(), dR.data(), n, 0);  // in-place, like Live
            for (int i = 0; i < n; ++i) assert(dL[i] == 0.0f && dR[i] == 0.0f);   // a non-key End stays silent
        }
        assert(energyB[0] == 0.0 && energyB[1] > 1.0 && energyB[2] > 1.0 && energyB[3] == 0.0);
        assert(endT.result() == codeB);
        assert(keyA.result() == 0);  // no chain noise reached the key Ends: nothing to react to

        // Decision rule: dips and gate openings count; ordinary level wobble does not
        assert(SidechainProbe::reacted(1e-3, 0.9e-3, 1.1e-3, 0.2e-3, 1.0e-3));    // -7 dB dip
        assert(!SidechainProbe::reacted(1e-3, 0.9e-3, 1.1e-3, 0.8e-3, 1.2e-3));   // within the wobble
        assert(SidechainProbe::reacted(0.0, 0.0, 0.0, 0.0, 1e-3));                // closed gate opened
        assert(!SidechainProbe::reacted(1e-3, 0.5e-3, 2e-3, 0.4e-3, 2.2e-3));     // noisy chain: threshold widens
        assert(!SidechainProbe::reacted(1e-3, 0.95e-3, 1.05e-3, 0.9e-3, 4e-3));   // +6 dB: a ducker's release
        assert(SidechainProbe::reacted(1e-4, 0.95e-4, 1.05e-4, 0.9e-4, 2e-3));    // +13 dB: a gate opened
    }

    // Ping pick: first sample reaching half of the strongest arrival
    {
        using PdcFixer::PingPick;
        PingPick pp;
        auto run = [&](const std::vector<std::pair<int, float>>& ev) {
            pp.reset();
            for (const auto& e : ev) pp.add(e.first, e.second);
            return pp.pick();
        };
        assert(run({}) == -1);
        assert(run({{100, 1.0f}}) == 100);                                        // plain impulse
        assert(run({{7508, 0.4f}, {8000, 0.45f}, {9555, 1.0f}, {9556, 0.6f}}) == 9555);  // linear-phase pre-ring
        assert(run({{1000, 0.6f}, {1500, 0.7f}}) == 1000);                        // dry hit, slightly louder echo
        assert(run({{50, 0.06f}, {51, 0.2f}, {52, 0.45f}, {53, 0.5f}, {54, 0.3f}}) == 52);  // filtered onset
        // Slow rise of thousands of records: bounded storage, still the first sample over half the peak
        pp.reset();
        for (int i = 0; i < 5000; ++i) pp.add(i, 0.05f + 0.0002f * static_cast<float>(i));
        const float half = 0.5f * pp.peak();
        const int exact = static_cast<int>(std::ceil((half - 0.05f) / 0.0002f));
        assert(std::abs(pp.pick() - exact) <= 30);  // within the 1 % record spacing
    }

    // P1-4: Broadband MLS + GCC-PHAT PingCorrelator & frequency-dependent latency detection
    {
        using PdcFixer::PingCorrelator;
        PingCorrelator corr;
        std::vector<float> ref(PingCorrelator::kProbeLen, 0.0f);
        PingCorrelator::ProbeEmitter em;
        em.start();
        for (int i = 0; i < PingCorrelator::kProbeLen; ++i) {
            ref[static_cast<size_t>(i)] = em.next();
            assert(ref[static_cast<size_t>(i)] == PingCorrelator::probeSample(i));
        }

        // 1) Pure delay (0, 77, 9555 with declared=9478, and -30 dB quiet chain)
        for (auto tc : std::vector<std::tuple<int, int, float>>{{0, 0, 1.0f}, {0, 77, 1.0f}, {9478, 9555, 1.0f}, {500, 712, 0.03f}}) {
            const int decl = std::get<0>(tc);
            const int actual = std::get<1>(tc);
            const float gain = std::get<2>(tc);
            corr.reset(decl);
            const int endT = actual + PingCorrelator::kProbeLen + 128;
            for (int t = 0; t < endT; ++t) {
                const int ri = t - actual;
                const float x = (ri >= 0 && ri < PingCorrelator::kProbeLen) ? gain * ref[static_cast<size_t>(ri)] : 0.0f;
                corr.push(t, x);
            }
            const auto r = corr.analyze(48000.0);
            assert(r.matchedProbe && !r.uncertain);
            assert(r.lagSamples == actual);
            assert(r.confidence >= 90 && r.dispersion == 0);
        }

        // 2) Linear-phase FIR (129-tap symmetric windowed-sinc LPF, group delay = 64) + 50 smp base = 114 smp
        {
            constexpr int M = 129;
            constexpr int half = M / 2;
            std::vector<float> h(M, 0.0f);
            constexpr double pi = 3.14159265358979323846;
            const double fc = 0.28; // normalized cutoff (13.4 kHz @ 48 kHz)
            for (int k = 0; k < M; ++k) {
                const int m = k - half;
                const double sinc = (m == 0) ? (2.0 * fc) : (std::sin(2.0 * pi * fc * m) / (pi * m));
                const double w = 0.54 - 0.46 * std::cos(2.0 * pi * k / (M - 1));
                h[static_cast<size_t>(k)] = static_cast<float>(sinc * w);
            }
            corr.reset(64);
            const int base = 50;
            for (int t = 0; t < 1600; ++t) {
                float y = 0.0f;
                for (int k = 0; k < M; ++k) {
                    const int ri = t - base - k;
                    if (ri >= 0 && ri < PingCorrelator::kProbeLen) y += h[static_cast<size_t>(k)] * ref[static_cast<size_t>(ri)];
                }
                corr.push(t, y);
            }
            const auto r = corr.analyze(48000.0);
            assert(r.matchedProbe && !r.uncertain);
            assert(r.lagSamples == base + half);
            assert(r.dispersion <= 1 && r.confidence >= 80);
        }

        // 3) Heavy saturator + polarity inversion (-tanh(5 * x)) + delay 333
        {
            corr.reset(300);
            for (int t = 0; t < 1500; ++t) {
                const int ri = t - 333;
                const float x = (ri >= 0 && ri < PingCorrelator::kProbeLen) ? ref[static_cast<size_t>(ri)] : 0.0f;
                corr.push(t, -std::tanh(5.0f * x));
            }
            const auto r = corr.analyze(48000.0);
            assert(r.matchedProbe && !r.uncertain);
            assert(r.lagSamples == 333);
            assert(r.confidence >= 75);
        }

        // 4) Frequency-dependent minimum-phase all-pass chain (16 cascaded 1st-order all-pass stages, a=0.72):
        //    low frequencies experience ~30+ samples more group delay than high frequencies.
        //    Verify across 44.1..384 kHz that every band has >= 28 bins, bulk delay is kept, and varLoHz/varHiHz are reported.
        for (double sr : {44100.0, 48000.0, 96000.0, 192000.0, 384000.0}) {
            constexpr int kStages = 16;
            const float a = 0.72f;
            float x1[kStages] = {};
            float y1[kStages] = {};
            corr.reset(0);
            for (int t = 0; t < 1800; ++t) {
                const int ri = t - 40;
                float s = (ri >= 0 && ri < PingCorrelator::kProbeLen) ? ref[static_cast<size_t>(ri)] : 0.0f;
                for (int st = 0; st < kStages; ++st) {
                    const float y = -a * s + x1[st] + a * y1[st];
                    x1[st] = s;
                    y1[st] = y;
                    s = y;
                }
                corr.push(t, s);
            }
            const auto r = corr.analyze(sr);
            assert(r.matchedProbe);
            assert(r.uncertain && r.dispersion >= 3 && r.confidence < 50);
            // The bulk lag is that of the earliest band, 6..14 kHz: between the chain's group delays at its edges
            auto groupDelay = [&](double hz) {
                const double w = 2.0 * 3.14159265358979 * hz / sr;
                return kStages * (1.0 - a * a) / (1.0 + a * a - 2.0 * a * std::cos(w));
            };
            assert(r.lagSamples >= 40 + groupDelay(14000.0) - 2.0 && r.lagSamples <= 40 + groupDelay(6000.0) + 2.0);
            assert((r.varBandMask & 0x3) != 0);
            assert(r.varLoHz >= 100 && r.varHiHz > r.varLoHz);
        }

        // 5) Synthetic 1-sample spike: must NOT claim matchedProbe (allows PingPick fallback)
        {
            corr.reset(480);
            corr.push(1024, 0.10f);
            const auto r = corr.analyze(48000.0);
            assert(!r.matchedProbe);
        }

        // 5b) Phase alignment (P1-4): the FIR designed from the ping lines the whole spectrum up with the bulk latency
        //     + pre, without touching the level. Checked in the time domain on an independent signal, not on the ping.
        {
            using PdcFixer::PhaseFir;
            constexpr int kStages = 16;
            for (double sr : {44100.0, 48000.0, 96000.0}) {
                for (float pol : {1.0f, -1.0f}) {
                    struct Chain {
                        float x1[kStages] = {};
                        float y1[kStages] = {};
                        float dl[77] = {};
                        int p = 0;
                        float pol = 1.0f;
                        float run(float s) {
                            for (int st = 0; st < kStages; ++st) {
                                const float y = -0.72f * s + x1[st] + 0.72f * y1[st];
                                x1[st] = s;
                                y1[st] = y;
                                s = y;
                            }
                            const float out = dl[p];
                            dl[p] = pol * s;
                            p = (p + 1) % 77;
                            return out;
                        }
                    };
                    Chain ping;
                    ping.pol = pol;
                    corr.reset(0);
                    for (int t = 0; t < 2688; ++t) {
                        corr.push(t, ping.run(t < PingCorrelator::kProbeLen ? ref[static_cast<size_t>(t)] : 0.0f));
                    }
                    const auto r = corr.analyze(sr);
                    assert(r.uncertain && r.dispersion >= 3);
                    PhaseFir fir;
                    assert(corr.designPhaseFir(r, sr, fir));
                    assert(fir.valid() && fir.pre < 200 && fir.sampleRate == sr);
                    assert(corr.phaseAgreement(fir, fir) > 0.9999f);

                    // Noise band-limited to ~120 Hz .. 0.3 fs through chain + FIR = the same noise, only later
                    Chain c;
                    c.pol = pol;
                    PdcFixer::PhaseConvolver conv;
                    conv.allocate(333);
                    constexpr int total = 333 * 60;
                    std::vector<float> dry(total), wet(total), out(total);
                    uint32_t seed = 7;
                    float lp1 = 0.0f, lp2 = 0.0f, hp = 0.0f;
                    for (int i = 0; i < total; ++i) {
                        seed = seed * 1664525u + 1013904223u;
                        const float w = static_cast<float>(static_cast<int32_t>(seed)) / 2147483648.0f;
                        lp1 += 0.6f * (w - lp1);
                        lp2 += 0.6f * (lp1 - lp2);
                        hp += static_cast<float>(6.2831853 * 120.0 / sr) * (lp2 - hp);
                        dry[static_cast<size_t>(i)] = lp2 - hp;
                        wet[static_cast<size_t>(i)] = c.run(dry[static_cast<size_t>(i)]);
                    }
                    for (int pos = 0; pos < total; pos += 333) {
                        conv.process(fir, wet.data() + pos, wet.data() + pos, 333);
                        std::copy(conv.outL(), conv.outL() + 333, out.begin() + pos);
                    }
                    const int lag = r.lagSamples + fir.pre;
                    double sig = 0.0, errFixed = 0.0, errBulk = 0.0;
                    for (int i = 4000; i < total; ++i) {
                        const double d = pol * dry[static_cast<size_t>(i - lag)];
                        const double b = pol * dry[static_cast<size_t>(i - r.lagSamples)];
                        sig += d * d;
                        errFixed += (out[static_cast<size_t>(i)] - d) * (out[static_cast<size_t>(i)] - d);
                        errBulk += (wet[static_cast<size_t>(i)] - b) * (wet[static_cast<size_t>(i)] - b);
                    }
                    assert(errBulk > 0.5 * sig);           // bulk compensation alone: nowhere near
                    assert(errFixed < 1e-3 * sig);         // aligned: residual below -30 dB
                }
            }

            // The same correction rounded one sample apart still counts as the same; a different one doesn't
            {
                PhaseFir a, b;
                a.taps = 41; a.pre = 30; a.h[28] = 0.4f; a.h[29] = -0.6f; a.h[30] = 0.7f;
                b = a;
                b.pre = 29;
                assert(corr.phaseAgreement(a, b) > 0.999f);
                b.pre = 26;
                assert(corr.phaseAgreement(a, b) < 0.9f);
            }
            // Joining audio midway fades in at the filter's delay (no step); a transport start keeps its first beat
            for (bool fade : {true, false}) {
                PhaseFir d;  // a pure 200-sample delay
                d.taps = 201;
                d.pre = 200;
                d.h[200] = 1.0f;
                PdcFixer::PhaseConvolver conv;
                conv.allocate(48);
                conv.reset(fade);
                const std::vector<float> one(48, 1.0f);
                float prev = 0.0f, maxStep = 0.0f;
                for (int b = 0; b < 40; ++b) {
                    conv.process(d, one.data(), one.data(), 48);
                    for (int i = 0; i < 48; ++i) {
                        maxStep = std::max(maxStep, std::fabs(conv.outL()[i] - prev));
                        prev = conv.outL()[i];
                    }
                }
                assert(prev == 1.0f);
                assert(fade ? maxStep < 0.02f : maxStep == 1.0f);
            }

            // Hopeless input is refused instead of colouring the sound: phase swamped by unrelated noise
            corr.reset(0);
            uint32_t seed = 99;
            float x1[kStages] = {}, y1[kStages] = {};
            for (int t = 0; t < 2688; ++t) {
                float s = (t < PingCorrelator::kProbeLen) ? ref[static_cast<size_t>(t)] : 0.0f;
                for (int st = 0; st < kStages; ++st) {
                    const float y = -0.72f * s + x1[st] + 0.72f * y1[st];
                    x1[st] = s;
                    y1[st] = y;
                    s = y;
                }
                seed = seed * 1664525u + 1013904223u;
                corr.push(t, s + 0.15f * static_cast<float>(static_cast<int32_t>(seed)) / 2147483648.0f);
            }
            const auto rn = corr.analyze(48000.0);
            PhaseFir bad;
            assert(!corr.designPhaseFir(rn, 48000.0, bad) && bad.taps == 0);
        }

        // 5b) Filters shift phase but delay nothing: whatever their cutoff, only the chain's real latency counts.
        //     (A closed 90 Hz low-pass on an automated Auto Filter used to read 117 smp.)
        {
            struct Biquad {
                double b0, b1, b2, a1, a2, x1 = 0, x2 = 0, y1 = 0, y2 = 0;
                Biquad(bool highPass, double hz, double q) {
                    const double w = 6.283185307179586 * hz / 48000.0, c = std::cos(w), al = std::sin(w) / (2.0 * q);
                    const double a0 = 1.0 + al;
                    b1 = (highPass ? -(1.0 + c) : (1.0 - c)) / a0;
                    b0 = b2 = std::fabs(b1) / 2.0;
                    a1 = -2.0 * c / a0;
                    a2 = (1.0 - al) / a0;
                }
                double run(double x) {
                    const double y = b0 * x + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
                    x2 = x1; x1 = x; y2 = y1; y1 = y;
                    return y;
                }
            };
            struct Case { bool hp; double hz; int tolerance; };
            for (int actual : {0, 700}) {
                for (const Case& c : {Case{false, 90.0, 8}, Case{false, 200.0, 4}, Case{false, 500.0, 2},
                                      Case{false, 1500.0, 1}, Case{false, 6000.0, 1}, Case{true, 100.0, 0},
                                      Case{true, 300.0, 0}, Case{true, 2000.0, 0}}) {
                    Biquad f1(c.hp, c.hz, 0.54), f2(c.hp, c.hz, 1.31);
                    corr.reset(0);
                    for (int t = 0; t < 4096; ++t) {
                        const int ri = t - actual;
                        const double x = (ri >= 0 && ri < PingCorrelator::kProbeLen) ? ref[static_cast<size_t>(ri)] : 0.0;
                        corr.push(t, static_cast<float>(f2.run(f1.run(x))));
                    }
                    const auto r = corr.analyze(48000.0);
                    assert(r.matchedProbe && std::abs(r.lagSamples - actual) <= c.tolerance);
                }
            }
            // Filtered or plain noise must still not pass for the probe
            for (bool filtered : {false, true}) {
                Biquad f(false, 90.0, 0.7);
                uint32_t seed = 9;
                corr.reset(0);
                for (int t = 0; t < 4096; ++t) {
                    seed = seed * 1664525u + 1013904223u;
                    const double v = 0.2 * static_cast<double>(static_cast<int32_t>(seed)) / 2147483648.0;
                    corr.push(t, static_cast<float>(filtered ? f.run(v) : v));
                }
                assert(!corr.analyze(48000.0).matchedProbe);
            }
        }

        // 5c) What a high-pass removed is only noise: it must not make the correction long, different on every ping
        //     (it jumped between 45 and 1010 smp), or look like a chain that keeps moving
        {
            const double w = 6.283185307179586 * 1500.0 / 48000.0, c = std::cos(w);
            uint32_t seed = 77;
            PdcFixer::PhaseFir prev;
            int lo = 1 << 20, hi = 0;
            for (int run = 0; run < 8; ++run) {
                double st[2][4] = {};
                corr.reset(0);
                for (int t = 0; t < 4096; ++t) {
                    double x = t < PingCorrelator::kProbeLen ? ref[static_cast<size_t>(t)] : 0.0;
                    for (int s2 = 0; s2 < 2; ++s2) {
                        const double al = std::sin(w) / (2.0 * (s2 == 0 ? 0.54 : 1.6)), a0 = 1.0 + al;
                        double* z = st[s2];
                        const double y = ((1.0 + c) / 2.0 * (x - 2.0 * z[0] + z[1]) + 2.0 * c * z[2] - (1.0 - al) * z[3]) / a0;
                        z[1] = z[0]; z[0] = x; z[3] = z[2]; z[2] = y;
                        x = y;
                    }
                    seed = seed * 1664525u + 1013904223u;
                    corr.push(t, static_cast<float>(x + 2e-4 * static_cast<double>(static_cast<int32_t>(seed)) / 2147483648.0));
                }
                const auto r = corr.analyze(48000.0);
                PdcFixer::PhaseFir fir;
                assert(r.matchedProbe && corr.designPhaseFir(r, 48000.0, fir));
                lo = std::min(lo, fir.pre);
                hi = std::max(hi, fir.pre);
                assert(run == 0 || corr.phaseAgreement(prev, fir) > 0.995f);
                prev = fir;
            }
            assert(hi <= 160 && hi - lo <= 40);
        }

        // 6) All Ableton-supported sample rates (22.05 kHz .. 384 kHz): PingCorrelator, SidechainProbe timing,
        //    and computeClosestBarDelay behave accurately at every rate.
        for (double sr : {22050.0, 32000.0, 44100.0, 48000.0, 88200.0, 96000.0, 176400.0, 192000.0, 352800.0, 384000.0}) {
            const int actual = 123;
            corr.reset(0);
            for (int t = 0; t < actual + PingCorrelator::kProbeLen + 128; ++t) {
                const int ri = t - actual;
                corr.push(t, (ri >= 0 && ri < PingCorrelator::kProbeLen) ? ref[static_cast<size_t>(ri)] : 0.0f);
            }
            const auto r = corr.analyze(sr);
            assert(r.matchedProbe && !r.uncertain && r.lagSamples == actual && r.confidence >= 85);

            const auto pt = PdcFixer::SidechainProbe::timing(sr, 512);
            assert(pt.period > 0 && pt.baseFirst > 0 && pt.probeWins >= 1 &&
                   pt.probeFirst + pt.probeWins * pt.win <= pt.period);

            constexpr int kMaxDelay = 262143;
            const int barSmp = static_cast<int>(2.0 * sr + 0.5); // 120 BPM, 4/4 = 2.0 s/bar
            if (barSmp <= kMaxDelay) {
                const int wrap = PdcFixer::computeClosestBarDelay(1000, 120.0, sr, 4, 4, kMaxDelay);
                assert(1000 + wrap == barSmp);
            }
        }
    }

    // Switch Delay: exact delay, and a change is a crossfade in continuing audio (no gap, no click)
    {
        PdcFixer::SwitchDelay sd;
        sd.prepare(512);
        const int total = 6000;
        std::vector<float> x(total);
        for (int i = 0; i < total; ++i) x[static_cast<size_t>(i)] = std::sin(0.01f * static_cast<float>(i));
        std::vector<float> y;
        const int blocks[] = {1, 64, 512, 100, 7};
        for (int p = 0, b = 0; p < total; ++b) {
            const int n = std::min(blocks[b % 5], total - p);
            sd.process(x.data() + p, x.data() + p, n, p < 2000 ? 0 : (p < 4000 ? 532 : 0));
            for (int i = 0; i < n; ++i) {
                y.push_back(sd.outL()[i]);
                assert(sd.outL()[i] == sd.outR()[i]);
            }
            p += n;
        }
        float step = 0.0f;
        for (int i = 1; i < total; ++i) step = std::max(step, std::fabs(y[static_cast<size_t>(i)] - y[static_cast<size_t>(i - 1)]));
        assert(step < 0.025f);
        for (int i = 0; i < 1900; ++i) assert(y[static_cast<size_t>(i)] == x[static_cast<size_t>(i)]);
        for (int i = 3000; i < 3900; ++i) assert(y[static_cast<size_t>(i)] == x[static_cast<size_t>(i - 532)]);
        for (int i = 5000; i < total; ++i) assert(y[static_cast<size_t>(i)] == x[static_cast<size_t>(i)]);
        // after a reset it starts at its delay right away, without old audio
        sd.reset();
        const std::vector<float> one(512, 1.0f);
        sd.process(one.data(), one.data(), 512, 100);
        assert(sd.outL()[99] == 0.0f && sd.outL()[100] == 1.0f);
    }

    std::cout << "ALL PDCFIXER VST3 CORE TESTS PASSED!" << std::endl;
    return 0;
}
