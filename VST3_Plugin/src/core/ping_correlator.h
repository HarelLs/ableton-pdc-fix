#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace PdcFixer {

// Real-time-safe broadband MLS / GCC-PHAT latency correlator with split-band dispersion check.
// - Chain Start transmits a deterministic 512-sample maximal-length sequence (flat spectrum, 0 dB crest,
//   -12 dBFS peak/RMS so limiters stay linear and gates open reliably).
// - Chain End captures mono input over a 4096-sample window anchored at max(0, declared - 1024).
// - analyze() runs with zero heap allocations using precomputed twiddle tables and reference FFT:
//   * Full-band regularized GCC-PHAT finds the exact integer sample lag (polarity-invert safe).
//   * Split-band GCC-PHAT (low 120..1200 Hz vs high 2000..14000 Hz) + cepstral filter-phase removal
//     keeps the true integer bulk latency accurate through minimum-phase filters and IIR oversamplers.
class PingCorrelator {
public:
    static constexpr int kFftN = 4096;
    static constexpr int kFftHalf = kFftN / 2;
    static constexpr int kLogN = 12;
    static constexpr int kProbeLen = 512;
    static constexpr int kPreDeclaredMargin = 1024;
    static constexpr int kHop = kFftN - 2 * kProbeLen;  // step to the next window (long_ping.h): an arrival later than
                                                        // this one can hold completely lies inside the next
    static constexpr float kProbeAmp = 0.25f; // -12 dBFS peak & RMS

    static constexpr int kMinBandBins = 28; // >= 28 bins guarantees theoretical PSR >= sqrt(56) = 7.48

    struct Result {
        bool matchedProbe = false; // true if the captured audio correlates with the 512-smp MLS probe
        int lagSamples = -1;       // bulk integer latency (earliest passband arrival when dispersed)
        int confidence = 0;        // 0..100
        int dispersion = 0;        // max - min lag (samples) across frequency bands (0 = constant)
        float psr = 0.0f;          // peak-to-sidelobe ratio of full-band GCC-PHAT
    };

    PingCorrelator() {
        constexpr float kPi = 3.14159265358979323846f;
        for (int i = 0; i < kFftN; ++i) {
            int r = 0;
            for (int b = 0; b < kLogN; ++b) {
                if ((i >> b) & 1) r |= (1 << (kLogN - 1 - b));
            }
            bitRev_[static_cast<size_t>(i)] = r;
        }
        for (int i = 0; i < kFftHalf; ++i) {
            const float ang = -2.0f * kPi * static_cast<float>(i) / static_cast<float>(kFftN);
            cosTbl_[static_cast<size_t>(i)] = std::cos(ang);
            sinTbl_[static_cast<size_t>(i)] = std::sin(ang);
        }

        // Precompute deterministic 9-bit MLS (x^9 + x^5 + 1, period 511) + 1 trailing zero = 512 samples
        for (int i = 0; i < kProbeLen; ++i) {
            probe_[static_cast<size_t>(i)] = probeSample(i);
        }

        // Precompute reference spectrum R = FFT(probe_ zero-padded to kFftN)
        std::array<float, kFftN> re{};
        std::array<float, kFftN> im{};
        for (int i = 0; i < kProbeLen; ++i) {
            re[static_cast<size_t>(i)] = probe_[static_cast<size_t>(i)];
        }
        fftInPlace(re, im, false);
        refRe_ = re;
        refIm_ = im;

        reset(0);
    }

    // O(1)-per-sample MLS transmitter for Chain Start (zero allocations, 8 bytes state).
    struct ProbeEmitter {
        uint32_t reg = 0x1FFu;
        int pos = kProbeLen;

        void start() {
            reg = 0x1FFu;
            pos = 0;
        }
        bool active() const { return pos < kProbeLen; }
        float next() {
            if (pos >= kProbeLen) return 0.0f;
            const int cur = pos++;
            if (cur >= kProbeLen - 1) return 0.0f;
            const float out = (reg & 1u) ? kProbeAmp : -kProbeAmp;
            const uint32_t lsb = reg & 1u;
            reg >>= 1;
            if (lsb) reg ^= 0x110u;
            return out;
        }
    };

    // Deterministic probe sample for index 0..kProbeLen-1 (0.0f outside).
    static float probeSample(int idx) {
        if (idx < 0 || idx >= kProbeLen - 1) return 0.0f;
        // 9-bit Galois LFSR (poly 0x110 = x^9 + x^5 + 1), seed 0x1FF
        uint32_t reg = 0x1FFu;
        for (int i = 0; i < idx; ++i) {
            const uint32_t lsb = reg & 1u;
            reg >>= 1;
            if (lsb) reg ^= 0x110u;
        }
        return (reg & 1u) ? kProbeAmp : -kProbeAmp;
    }

    void reset(int declaredLatency) {
        winStart_ = std::max(0, declaredLatency - kPreDeclaredMargin);
        captured_ = 0;
        capture_.fill(0.0f);
    }

    // Moves the window on, keeping what the two have in common.
    void nextWindow() {
        std::copy(capture_.begin() + kHop, capture_.end(), capture_.begin());
        std::fill(capture_.end() - kHop, capture_.end(), 0.0f);
        winStart_ += kHop;
        captured_ = std::max(0, captured_ - kHop);
    }
    bool full() const { return captured_ >= kFftN; }
    void saveWindow() {
        saved_ = capture_;
        savedStart_ = winStart_;
        savedCount_ = captured_;
    }
    void restoreWindow() {
        capture_ = saved_;
        winStart_ = savedStart_;
        captured_ = savedCount_;
    }

    int windowStart() const { return winStart_; }
    int capturedCount() const { return captured_; }

    // Audio thread: O(1) sample ingestion during an active ping.
    void push(int elapsed, float monoSample) {
        const int idx = elapsed - winStart_;
        if (idx < 0 || idx >= kFftN) return;
        capture_[static_cast<size_t>(idx)] = monoSample;
        if (idx + 1 > captured_) captured_ = idx + 1;
    }

    // Runs GCC-PHAT full-band + split-band correlation (zero heap allocation).
    Result analyze(double sampleRate) {
        Result res{};
        if (captured_ < 64) return res;
        const double sr = (sampleRate > 8000.0) ? sampleRate : 48000.0;

        double energy = 0.0;
        for (int i = 0; i < captured_; ++i) {
            const double v = capture_[static_cast<size_t>(i)];
            energy += v * v;
        }
        if (!(energy > 1e-10)) return res;

        // 1. Forward FFT of captured window
        workRe_ = capture_;
        workIm_.fill(0.0f);
        fftInPlace(workRe_, workIm_, false);

        // 2. Cross-spectrum G[k] = X[k] * conj(R[k])
        const double binHz = sr / static_cast<double>(kFftN);
        const int bPassLo = std::max(1, static_cast<int>(std::ceil(100.0 / binHz)));
        const int bPassHi = std::min(kFftHalf - 1,
                                     static_cast<int>(std::floor(std::min(18000.0, 0.42 * sr) / binHz)));

        double sumMag = 0.0;
        int passBins = 0;
        for (int k = 0; k <= kFftHalf; ++k) {
            const size_t uk = static_cast<size_t>(k);
            const float xr = workRe_[uk];
            const float xi = workIm_[uk];
            const float rr = refRe_[uk];
            const float ri = refIm_[uk];
            const float gr = xr * rr + xi * ri;
            const float gi = xi * rr - xr * ri;
            crossRe_[uk] = gr;
            crossIm_[uk] = gi;
            if (k >= bPassLo && k <= bPassHi) {
                sumMag += std::hypot(gr, gi);
                ++passBins;
            }
        }
        if (passBins <= 8 || !(sumMag > 1e-12)) return res;
        const float eps = static_cast<float>(0.02 * (sumMag / static_cast<double>(passBins)));

        // 3. Full-band regularized GCC-PHAT
        const int maxSearchLag = std::min(kFftN - kProbeLen, std::max(0, captured_ - 32));
        float peakFull = 0.0f;
        float psrFull = 0.0f;
        const int lagFull = findBandLag(bPassLo, bPassHi, eps, 0, maxSearchLag, peakFull, psrFull);
        res.psr = psrFull;

        // Normalized phase coherence in [0, 1]: for unit-magnitude PHAT bins, a perfectly coherent impulse has
        // peak = 2 * passBins / kFftN. A 1-sample spike against our 511-sample MLS spreads energy across 511
        // lags (coherence ~ 1/sqrt(511) ~ 0.045..0.08), whereas a real MLS through any normal/saturated chain
        // achieves coherence >= 0.18..1.00.
        const float maxPossiblePeak = static_cast<float>(2 * passBins) / static_cast<float>(kFftN);
        const float coherence = (maxPossiblePeak > 1e-6f) ? (peakFull / maxPossiblePeak) : 0.0f;
        // The same search with the chain's filter phase taken out: a low-pass or an EQ shifts phase without delaying
        // anything, and following it would report a latency that moves with every filter sweep.
        float peakTrue = 0.0f;
        float psrTrue = 0.0f;
        removeFilterPhase();
        const int lagTrue = findLagIn(phRe_, phIm_, bPassLo, bPassHi, eps, 0, maxSearchLag, peakTrue, psrTrue);
        // Only when that explains the phase better: a linear-phase filter does delay everything it lets through
        const bool trueFound = lagTrue >= 0 && psrTrue >= kMinTruePsr;
        const bool trueValid = trueFound && peakTrue > 1.1f * peakFull;
        if (lagFull < 0 || psrFull < 6.5f || coherence < 0.14f) {
            // A steep low-pass leaves too few strong bins to match directly
            res.matchedProbe = trueValid;
            if (trueValid) {
                res.psr = psrTrue;
                res.lagSamples = winStart_ + lagTrue;
                res.confidence = static_cast<int>(std::lround(50.0 + 50.0 * std::clamp((psrTrue - kMinTruePsr) / kMinTruePsr, 0.0f, 1.0f)));
            }
            return res;
        }
        res.matchedProbe = true;

        // 4. Multi-band dispersion check: each band gets >= kMinBandBins (28 bins) so narrow bands
        //    at high sample rates (96..384 kHz) still have high GCC-PHAT SNR and non-overlapping edges.
        struct BandDef { double fLo; double fHi; };
        constexpr BandDef kBands[4] = {
            {120.0, 600.0},
            {600.0, 2000.0},
            {2000.0, 6000.0},
            {6000.0, 14000.0},
        };
        const float overallMean = static_cast<float>(sumMag / static_cast<double>(passBins));
        const int searchLo = std::max(0, lagFull - 128);
        const int searchHi = std::min(maxSearchLag, lagFull + 128);

        int bandLags[4] = {-1, -1, -1, -1};
        int bandLoBin[4] = {0, 0, 0, 0};
        int bandHiBin[4] = {0, 0, 0, 0};
        int validCount = 0;
        int minBandLag = 0;
        int maxBandLag = 0;
        int nextMinBin = bPassLo;
        for (int b = 0; b < 4; ++b) {
            int bLo = std::max(nextMinBin, static_cast<int>(std::ceil(kBands[b].fLo / binHz)));
            int bHi = std::min(bPassHi, static_cast<int>(std::floor(std::min(kBands[b].fHi, 0.40 * sr) / binHz)));
            if (bHi - bLo + 1 < kMinBandBins) bHi = std::min(bPassHi, bLo + kMinBandBins - 1);
            if (bHi - bLo + 1 < kMinBandBins) break;
            nextMinBin = bHi + 1;
            const float bMean = bandMeanMag(bLo, bHi);
            if (bMean <= 0.05f * overallMean) continue;
            float pk = 0.0f, psrB = 0.0f;
            const int bLag = findBandLag(bLo, bHi, 0.02f * bMean, searchLo, searchHi, pk, psrB);
            const float bMaxPeak = static_cast<float>(2 * (bHi - bLo + 1)) / static_cast<float>(kFftN);
            const float bCoh = (bMaxPeak > 1e-6f) ? (pk / bMaxPeak) : 0.0f;
            if (bLag >= 0 && psrB >= 4.0f && bCoh >= 0.14f) {
                bandLags[b] = bLag;
                bandLoBin[b] = bLo;
                bandHiBin[b] = bHi;
                if (validCount == 0) {
                    minBandLag = maxBandLag = bLag;
                } else {
                    minBandLag = std::min(minBandLag, bLag);
                    maxBandLag = std::max(maxBandLag, bLag);
                }
                ++validCount;
            }
        }

        // Coarse 2-band check (low >= 28 bins vs high >= 28 bins)
        int bLowLo = std::max(bPassLo, static_cast<int>(std::ceil(120.0 / binHz)));
        int bLowHi = std::min(bPassHi, static_cast<int>(std::floor(1200.0 / binHz)));
        if (bLowHi - bLowLo + 1 < kMinBandBins) bLowHi = std::min(bPassHi, bLowLo + kMinBandBins - 1);
        const int bHighLo = std::max(bLowHi + 1, static_cast<int>(std::ceil(2000.0 / binHz)));
        const int bHighHi = std::min(bPassHi, static_cast<int>(std::floor(std::min(14000.0, 0.40 * sr) / binHz)));
        const float lowMean = bandMeanMag(bLowLo, bLowHi);
        const float highMean = bandMeanMag(bHighLo, bHighHi);

        int dispersion = (validCount >= 2) ? (maxBandLag - minBandLag) : 0;
        bool bothBandsValid = (validCount >= 2);
        int lagL = -1, lagH = -1;
        if (bLowHi - bLowLo + 1 >= kMinBandBins && bHighHi - bHighLo + 1 >= kMinBandBins &&
            lowMean > 0.05f * overallMean && highMean > 0.05f * overallMean) {
            float pkL = 0.0f, psrL = 0.0f;
            float pkH = 0.0f, psrH = 0.0f;
            lagL = findBandLag(bLowLo, bLowHi, 0.02f * lowMean, searchLo, searchHi, pkL, psrL);
            lagH = findBandLag(bHighLo, bHighHi, 0.02f * highMean, searchLo, searchHi, pkH, psrH);
            const float cL = pkL / std::max(1e-6f, static_cast<float>(2 * (bLowHi - bLowLo + 1)) / static_cast<float>(kFftN));
            const float cH = pkH / std::max(1e-6f, static_cast<float>(2 * (bHighHi - bHighLo + 1)) / static_cast<float>(kFftN));
            if (lagL >= 0 && lagH >= 0 && psrL >= 4.0f && psrH >= 4.0f && cL >= 0.14f && cH >= 0.14f) {
                bothBandsValid = true;
                dispersion = std::max(dispersion, std::abs(lagL - lagH));
                if (validCount < 2) {
                    minBandLag = std::min(lagL, lagH);
                    maxBandLag = std::max(lagL, lagH);
                } else {
                    minBandLag = std::min(minBandLag, std::min(lagL, lagH));
                    maxBandLag = std::max(maxBandLag, std::max(lagL, lagH));
                }
            }
        }
        res.dispersion = dispersion;

        // When frequency dispersion is detected, align to the earliest passband arrival (minBandLag)
        // so bulk unreported latency is still compensated without pushing any band early.
        int bulkLag = (bothBandsValid && dispersion >= 3 && lagFull > minBandLag + 1) ? minBandLag : lagFull;
        // (one sample apart is rounding: keep the earlier one, which never pushes the track early)
        // Bands that arrive apart can't come from a linear-phase filter, so there it only has to fit about as well.
        if (trueValid || (trueFound && bothBandsValid && dispersion >= 3 && peakTrue > 0.9f * peakFull)) {
            bulkLag = (std::abs(lagTrue - bulkLag) <= 1) ? std::min(lagTrue, bulkLag) : lagTrue;
        }
        res.lagSamples = winStart_ + bulkLag;

        // 5. Confidence score (0..100)
        // Map psrFull: 6.5 -> 50, 20.0+ -> 100
        int conf = static_cast<int>(std::lround(50.0 + 50.0 * std::clamp((psrFull - 6.5f) / 13.5f, 0.0f, 1.0f)));
        if (bothBandsValid && dispersion > 1) {
            conf -= 18 * (dispersion - 1);
        }
        res.confidence = std::clamp(conf, 0, 100);
        return res;
    }

private:
    static constexpr float kMinTruePsr = 12.0f;        // real chains reach 20+, noise and stray clicks stay below 7
    std::array<float, kFftHalf + 1> phRe_{};
    std::array<float, kFftHalf + 1> phIm_{};
    std::array<float, kFftHalf + 1> phMag_{};

    float bandMeanMag(int bLo, int bHi) const {
        if (bHi < bLo) return 0.0f;
        double s = 0.0;
        for (int k = bLo; k <= bHi; ++k) {
            const size_t uk = static_cast<size_t>(k);
            s += std::hypot(crossRe_[uk], crossIm_[uk]);
        }
        return static_cast<float>(s / static_cast<double>(bHi - bLo + 1));
    }

    // Cross-spectrum of the chain without its minimum phase (the phase any filter or EQ has because of its level
    // curve), into phRe_ / phIm_: what is left is the chain's real delay plus any all-pass phase. The minimum phase
    // is the Hilbert transform of the log level, done here by folding the cepstrum.
    void removeFilterPhase() {
        constexpr int kSmooth = 4;  // bins each side: the probe's own spectrum has deep notches between them
        double top = 0.0;
        for (int k = 0; k <= kFftHalf; ++k) {
            double x2 = 0.0, r2 = 0.0;
            for (int j = std::max(0, k - kSmooth); j <= std::min(kFftHalf, k + kSmooth); ++j) {
                const size_t uj = static_cast<size_t>(j);
                const double r = static_cast<double>(refRe_[uj]) * refRe_[uj] + static_cast<double>(refIm_[uj]) * refIm_[uj];
                const double g = static_cast<double>(crossRe_[uj]) * crossRe_[uj] + static_cast<double>(crossIm_[uj]) * crossIm_[uj];
                r2 += r;
                if (r > 1e-12) x2 += g / r;
            }
            const double h2 = x2 / std::max(r2, 1e-12);
            phMag_[static_cast<size_t>(k)] = static_cast<float>(h2);
            top = std::max(top, h2);
        }
        const float floorPow = static_cast<float>(std::max(top * 1e-12, 1e-30));  // -120 dB below the loudest bin
        for (int k = 0; k <= kFftHalf; ++k) {
            const float l = 0.5f * std::log(std::max(phMag_[static_cast<size_t>(k)], floorPow));
            workRe_[static_cast<size_t>(k)] = l;
            if (k > 0 && k < kFftHalf) workRe_[static_cast<size_t>(kFftN - k)] = l;
        }
        workIm_.fill(0.0f);
        fftInPlace(workRe_, workIm_, true);
        for (int i = 1; i < kFftHalf; ++i) {
            workRe_[static_cast<size_t>(i)] *= 2.0f;
            workRe_[static_cast<size_t>(kFftN - i)] = 0.0f;
        }
        workIm_.fill(0.0f);
        fftInPlace(workRe_, workIm_, false);
        for (int k = 0; k <= kFftHalf; ++k) {
            const size_t uk = static_cast<size_t>(k);
            const float c = std::cos(workIm_[uk]);
            const float d = std::sin(workIm_[uk]);
            phRe_[uk] = crossRe_[uk] * c + crossIm_[uk] * d;
            phIm_[uk] = crossIm_[uk] * c - crossRe_[uk] * d;
        }
    }

    int findBandLag(int bLo, int bHi, float eps, int lagMin, int lagMax, float& outPeak, float& outPsr) {
        return findLagIn(crossRe_, crossIm_, bLo, bHi, eps, lagMin, lagMax, outPeak, outPsr);
    }

    template <class Spectrum>
    int findLagIn(const Spectrum& specRe, const Spectrum& specIm, int bLo, int bHi, float eps, int lagMin, int lagMax,
                  float& outPeak, float& outPsr) {
        outPeak = 0.0f;
        outPsr = 0.0f;
        if (bHi < bLo || lagMax < lagMin) return -1;

        workRe_.fill(0.0f);
        workIm_.fill(0.0f);
        const float safeEps = std::max(eps, 1e-12f);
        for (int k = bLo; k <= bHi; ++k) {
            const size_t uk = static_cast<size_t>(k);
            const float gr = specRe[uk];
            const float gi = specIm[uk];
            const float mag = std::hypot(gr, gi) + safeEps;
            const float pr = gr / mag;
            const float pi = gi / mag;
            workRe_[uk] = pr;
            workIm_[uk] = pi;
            const size_t nk = static_cast<size_t>(kFftN - k);
            workRe_[nk] = pr;
            workIm_[nk] = -pi;
        }
        fftInPlace(workRe_, workIm_, true);

        int bestLag = -1;
        float bestAbs = 0.0f;
        for (int lag = lagMin; lag <= lagMax; ++lag) {
            const float v = std::fabs(workRe_[static_cast<size_t>(lag)]);
            if (v > bestAbs) {
                bestAbs = v;
                bestLag = lag;
            }
        }
        if (bestLag < 0 || !(bestAbs > 0.0f)) return -1;

        // Sidelobe RMS across the 4096-point correlation excluding the band's main-lobe width
        const int bandBins = std::max(1, bHi - bLo + 1);
        const int guard = std::clamp(kFftN / (2 * bandBins), 8, 96);
        double sumSq = 0.0;
        int cnt = 0;
        for (int i = 0; i < kFftN; ++i) {
            const int d = std::abs(i - bestLag);
            if (d <= guard || d >= kFftN - guard) continue;
            const float v = workRe_[static_cast<size_t>(i)];
            sumSq += static_cast<double>(v) * v;
            ++cnt;
        }
        const float rms = (cnt > 0 && sumSq > 1e-20) ? static_cast<float>(std::sqrt(sumSq / cnt)) : 1e-10f;
        outPeak = bestAbs;
        outPsr = bestAbs / rms;
        return bestLag;
    }

    void fftInPlace(std::array<float, kFftN>& re, std::array<float, kFftN>& im, bool inverse) const {
        for (int i = 0; i < kFftN; ++i) {
            const int r = bitRev_[static_cast<size_t>(i)];
            if (i < r) {
                std::swap(re[static_cast<size_t>(i)], re[static_cast<size_t>(r)]);
                std::swap(im[static_cast<size_t>(i)], im[static_cast<size_t>(r)]);
            }
        }
        const float sign = inverse ? -1.0f : 1.0f;
        for (int len = 2; len <= kFftN; len <<= 1) {
            const int half = len >> 1;
            const int step = kFftN / len;
            for (int i = 0; i < kFftN; i += len) {
                int tw = 0;
                for (int k = 0; k < half; ++k) {
                    const size_t i1 = static_cast<size_t>(i + k);
                    const size_t i2 = static_cast<size_t>(i + k + half);
                    const float c = cosTbl_[static_cast<size_t>(tw)];
                    const float s = sign * sinTbl_[static_cast<size_t>(tw)];
                    const float tr = re[i2] * c - im[i2] * s;
                    const float ti = re[i2] * s + im[i2] * c;
                    re[i2] = re[i1] - tr;
                    im[i2] = im[i1] - ti;
                    re[i1] += tr;
                    im[i1] += ti;
                    tw += step;
                }
            }
        }
        if (inverse) {
            constexpr float invN = 1.0f / static_cast<float>(kFftN);
            for (int i = 0; i < kFftN; ++i) {
                re[static_cast<size_t>(i)] *= invN;
                im[static_cast<size_t>(i)] *= invN;
            }
        }
    }

    std::array<int, kFftN> bitRev_{};
    std::array<float, kFftHalf> cosTbl_{};
    std::array<float, kFftHalf> sinTbl_{};
    std::array<float, kProbeLen> probe_{};
    std::array<float, kFftN> refRe_{};
    std::array<float, kFftN> refIm_{};
    std::array<float, kFftN> capture_{};
    std::array<float, kFftN> saved_{};
    int savedStart_ = 0;
    int savedCount_ = 0;
    std::array<float, kFftN> workRe_{};
    std::array<float, kFftN> workIm_{};
    std::array<float, kFftHalf + 1> crossRe_{};
    std::array<float, kFftHalf + 1> crossIm_{};
    int winStart_ = 0;
    int captured_ = 0;
};

} // namespace PdcFixer
