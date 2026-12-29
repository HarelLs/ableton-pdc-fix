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
//   * Split-band GCC-PHAT (low 120..1200 Hz vs high 2000..14000 Hz) detects frequency-dependent group delay
//     (minimum-phase filters, polyphase IIR oversamplers) and fails closed with low confidence instead of
//     applying a bogus single-integer compensation.
class PingCorrelator {
public:
    static constexpr int kFftN = 4096;
    static constexpr int kFftHalf = kFftN / 2;
    static constexpr int kLogN = 12;
    static constexpr int kProbeLen = 512;
    static constexpr int kPreDeclaredMargin = 1024;
    static constexpr float kProbeAmp = 0.25f; // -12 dBFS peak & RMS

    struct Result {
        bool matchedProbe = false; // true if the captured audio correlates with the 512-smp MLS probe
        bool uncertain = false;    // true if frequency-dependent group delay or weak peak -> fail closed
        int lagSamples = -1;       // measured latency relative to ping start (samples), or -1
        int confidence = 0;        // 0..100
        int dispersion = 0;        // |lagLow - lagHigh| samples across low vs high bands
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
        if (lagFull < 0 || psrFull < 6.5f || coherence < 0.14f) {
            res.matchedProbe = false;
            return res;
        }
        res.matchedProbe = true;
        res.lagSamples = winStart_ + lagFull;

        // 4. Split-band dispersion check: compare low band (120..1200 Hz) vs high band (2000..14000 Hz)
        const int bLowLo = std::max(bPassLo, static_cast<int>(std::ceil(120.0 / binHz)));
        const int bLowHi = std::min(bPassHi, static_cast<int>(std::floor(1200.0 / binHz)));
        const int bHighLo = std::max(bPassLo, static_cast<int>(std::ceil(2000.0 / binHz)));
        const int bHighHi = std::min(bPassHi, static_cast<int>(std::floor(std::min(14000.0, 0.40 * sr) / binHz)));

        // Check band energies so a simple LPF or HPF isn't misclassified as frequency-dependent
        const float lowMean = bandMeanMag(bLowLo, bLowHi);
        const float highMean = bandMeanMag(bHighLo, bHighHi);
        const float overallMean = static_cast<float>(sumMag / static_cast<double>(passBins));

        int dispersion = 0;
        bool bothBandsValid = false;
        if (bLowHi - bLowLo >= 8 && bHighHi - bHighLo >= 16 &&
            lowMean > 0.05f * overallMean && highMean > 0.05f * overallMean) {
            const int searchLo = std::max(0, lagFull - 128);
            const int searchHi = std::min(maxSearchLag, lagFull + 128);
            float pkL = 0.0f, psrL = 0.0f;
            float pkH = 0.0f, psrH = 0.0f;
            const int lagL = findBandLag(bLowLo, bLowHi, 0.02f * lowMean, searchLo, searchHi, pkL, psrL);
            const int lagH = findBandLag(bHighLo, bHighHi, 0.02f * highMean, searchLo, searchHi, pkH, psrH);
            if (lagL >= 0 && lagH >= 0 && psrL >= 4.0f && psrH >= 4.0f) {
                bothBandsValid = true;
                dispersion = std::abs(lagL - lagH);
            }
        }
        res.dispersion = dispersion;

        // 5. Confidence score (0..100)
        // Map psrFull: 6.5 -> 50, 20.0+ -> 100
        int conf = static_cast<int>(std::lround(50.0 + 50.0 * std::clamp((psrFull - 6.5f) / 13.5f, 0.0f, 1.0f)));
        if (bothBandsValid && dispersion > 1) {
            conf -= 18 * (dispersion - 1);
        }
        // Fail closed when low and high bands clearly disagree on group delay (>= 3 samples spread)
        if (bothBandsValid && dispersion >= 3) {
            conf = std::min(conf, 40);
            res.uncertain = true;
        }
        res.confidence = std::clamp(conf, 0, 100);
        if (res.confidence < 50) res.uncertain = true;
        return res;
    }

private:
    float bandMeanMag(int bLo, int bHi) const {
        if (bHi < bLo) return 0.0f;
        double s = 0.0;
        for (int k = bLo; k <= bHi; ++k) {
            const size_t uk = static_cast<size_t>(k);
            s += std::hypot(crossRe_[uk], crossIm_[uk]);
        }
        return static_cast<float>(s / static_cast<double>(bHi - bLo + 1));
    }

    int findBandLag(int bLo, int bHi, float eps, int lagMin, int lagMax, float& outPeak, float& outPsr) {
        outPeak = 0.0f;
        outPsr = 0.0f;
        if (bHi < bLo || lagMax < lagMin) return -1;

        workRe_.fill(0.0f);
        workIm_.fill(0.0f);
        const float safeEps = std::max(eps, 1e-12f);
        for (int k = bLo; k <= bHi; ++k) {
            const size_t uk = static_cast<size_t>(k);
            const float gr = crossRe_[uk];
            const float gi = crossIm_[uk];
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

        // Sidelobe RMS across the entire 4096-point correlation excluding a ±8-sample guard around the peak
        double sumSq = 0.0;
        int cnt = 0;
        for (int i = 0; i < kFftN; ++i) {
            const int d = std::abs(i - bestLag);
            if (d <= 8 || d >= kFftN - 8) continue;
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
    std::array<float, kFftN> workRe_{};
    std::array<float, kFftN> workIm_{};
    std::array<float, kFftHalf + 1> crossRe_{};
    std::array<float, kFftHalf + 1> crossIm_{};
    int winStart_ = 0;
    int captured_ = 0;
};

} // namespace PdcFixer
