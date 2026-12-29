#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace PdcFixer {

// Calibrated 4096-point Hann-windowed packed complex FFT spectrum diff analyzer + calibrated
// time-domain DIFF meters (RMS / True Peak / ITU-R BS.1770-4 LUFS):
// - White  = ORIG  (the mix as Live's own PDC alone would play it: FIXED - NULL residual, i.e. BYPASS)
// - Blue   = FIXED (live Master mix with every track's unreported latency compensated)
// - Orange = DIFF  (spectrum & level of FIXED - ORIG = exactly the signal the NULL button plays)
class SpectrumDiffAnalyzer {
public:
    enum class MeterMode : int {
        Rms = 0,
        TruePeak = 1,
        Lufs = 2
    };

    struct MeterValues {
        float rmsDb = -120.0f;
        float truePeakDb = -120.0f;
        float lufs = -120.0f;
    };

    static constexpr int kFftN = 4096;
    static constexpr int kWinN = 2048; // 2048-sample active window zero-padded to 4096 for low ~21ms transient lag
    static constexpr int kFftHalf = 2048;
    static constexpr float kDbFloor = -90.0f;
    static constexpr float kDbCeil = 12.0f;
    static constexpr int kTpTapsPerPhase = 12;

    SpectrumDiffAnalyzer() {
        constexpr double kPi = 3.14159265358979323846;
        double sumW = 0.0;
        for (int i = 0; i < kWinN; ++i) {
            hann_[i] = 0.5 * (1.0 - std::cos((2.0 * kPi * i) / (kWinN - 1)));
            sumW += hann_[i];
        }
        const double norm = 2.0 / sumW;
        for (int i = 0; i < kWinN; ++i) {
            hann_[i] *= norm;
        }
        for (int i = kWinN; i < kFftN; ++i) {
            hann_[i] = 0.0;
        }
        constexpr int logN = 12;
        for (int i = 0; i < kFftN; ++i) {
            int r = 0;
            for (int b = 0; b < logN; ++b) {
                if ((i >> b) & 1) r |= (1 << (logN - 1 - b));
            }
            bitRev_[i] = r;
        }
        for (int i = 0; i < kFftN / 2; ++i) {
            const double ang = -2.0 * kPi * i / kFftN;
            cosTbl_[i] = std::cos(ang);
            sinTbl_[i] = std::sin(ang);
        }
        // Precompute 4-phase 12-tap windowed-sinc polyphase FIR for 4x True Peak (phase 1, 2, 3)
        for (int ph = 1; ph < 4; ++ph) {
            const double frac = static_cast<double>(ph) * 0.25;
            double sum = 0.0;
            for (int k = 0; k < kTpTapsPerPhase; ++k) {
                const double x = static_cast<double>(k - (kTpTapsPerPhase / 2 - 1)) - frac;
                const double winPos = (static_cast<double>(k) + (1.0 - frac)) / static_cast<double>(kTpTapsPerPhase);
                const double w = 0.5 - 0.5 * std::cos(2.0 * kPi * winPos);
                const double sinc = (std::fabs(x) < 1e-12) ? 1.0 : (std::sin(kPi * x) / (kPi * x));
                tpCoeffs_[ph][k] = sinc * w;
                sum += tpCoeffs_[ph][k];
            }
            if (std::fabs(sum) > 1e-12) {
                for (int k = 0; k < kTpTapsPerPhase; ++k) tpCoeffs_[ph][k] /= sum;
            }
        }
        magOrig_.fill(0.0);
        magFixed_.fill(0.0);
        magDiff_.fill(0.0);
    }

    void analyze(const float* origSamples, const float* fixedSamples, double sampleRate, int plotW,
                 MeterMode mode = MeterMode::Rms) {
        if (!origSamples || !fixedSamples || plotW <= 0) return;
        const double sr = (sampleRate > 8000.0) ? sampleRate : 48000.0;
        constexpr int kOffset = kFftN - kWinN; // Use the latest 2048 samples at the tail of the 4096 buffer
        updateKWeighting(sr);

        for (int i = 0; i < kFftN; ++i) {
            const int r = bitRev_[i];
            if (r < kWinN) {
                const double w = hann_[r];
                const int src = kOffset + r;
                fftRe_[i] = static_cast<double>(origSamples[src]) * w;
                fftIm_[i] = static_cast<double>(fixedSamples[src]) * w;
            } else {
                fftRe_[i] = 0.0;
                fftIm_[i] = 0.0;
            }
        }

        for (int len = 2; len <= kFftN; len <<= 1) {
            const int half = len >> 1;
            const int step = kFftN / len;
            for (int i = 0; i < kFftN; i += len) {
                int twIdx = 0;
                for (int k = 0; k < half; ++k) {
                    const int idx1 = i + k;
                    const int idx2 = idx1 + half;
                    const double c = cosTbl_[twIdx];
                    const double s = sinTbl_[twIdx];
                    const double tRe = fftRe_[idx2] * c - fftIm_[idx2] * s;
                    const double tIm = fftRe_[idx2] * s + fftIm_[idx2] * c;
                    const double uRe = fftRe_[idx1];
                    const double uIm = fftIm_[idx1];
                    fftRe_[idx1] = uRe + tRe;
                    fftIm_[idx1] = uIm + tIm;
                    fftRe_[idx2] = uRe - tRe;
                    fftIm_[idx2] = uIm - tIm;
                    twIdx += step;
                }
            }
        }

        magOrig_[0] = fftRe_[0] * fftRe_[0];
        magFixed_[0] = fftIm_[0] * fftIm_[0];
        const double dcDiff = fftIm_[0] - fftRe_[0];
        magDiff_[0] = dcDiff * dcDiff;

        for (int k = 1; k < kFftHalf; ++k) {
            const int nk = kFftN - k;
            const double zr = fftRe_[k];
            const double zi = fftIm_[k];
            const double zcr = fftRe_[nk];
            const double zci = -fftIm_[nk];

            const double oRe = 0.5 * (zr + zcr);
            const double oIm = 0.5 * (zi + zci);
            const double fRe = 0.5 * (zi - zci);
            const double fIm = -0.5 * (zr - zcr);
            const double dRe = fRe - oRe;
            const double dIm = fIm - oIm;

            magOrig_[k] = oRe * oRe + oIm * oIm;
            magFixed_[k] = fRe * fRe + fIm * fIm;
            magDiff_[k] = dRe * dRe + dIm * dIm;
        }

        const double nyqO = fftRe_[kFftHalf];
        const double nyqF = fftIm_[kFftHalf];
        const double nyqD = nyqF - nyqO;
        magOrig_[kFftHalf] = nyqO * nyqO;
        magFixed_[kFftHalf] = nyqF * nyqF;
        magDiff_[kFftHalf] = nyqD * nyqD;

        if (static_cast<int>(dispOrig_.size()) != plotW) {
            dispOrig_.assign(static_cast<size_t>(plotW), kDbFloor);
            dispFixed_.assign(static_cast<size_t>(plotW), kDbFloor);
            dispDiff_.assign(static_cast<size_t>(plotW), kDbFloor);
        }

        const double binHz = sr / static_cast<double>(kFftN);
        constexpr double fMin = 20.0;
        constexpr double fMax = 20000.0;
        const double logRatio = std::log(fMax / fMin);
        const double octHalfWidth = std::pow(2.0, 1.0 / 24.0);
        // Mode calibration:
        // - TruePeak: 1.0x bin power (0 dBFS sine peaks at 0.0 dB)
        // - Rms:      0.5x bin power (0 dBFS sine reads exact -3.01 dBFS RMS)
        // - Lufs:     0.5x bin power * |H_K(f)|^2 * 10^(-0.691/10) (BS.1770-4 K-weighted)
        const double modeScale = (mode == MeterMode::TruePeak) ? 1.0
                               : (mode == MeterMode::Lufs) ? (0.5 * 0.8529036)
                                                           : 0.5;

        for (int px = 0; px < plotW; ++px) {
            const double normX = (plotW > 1) ? (static_cast<double>(px) / (plotW - 1)) : 0.0;
            const double freq = fMin * std::exp(normX * logRatio);
            const double kw = (mode == MeterMode::Lufs) ? kWeightGainSq(freq, sr) : 1.0;

            const float dbO = powerToDb(sampleVariableRes(magOrig_, freq, octHalfWidth, binHz) * modeScale * kw);
            const float dbF = powerToDb(sampleVariableRes(magFixed_, freq, octHalfWidth, binHz) * modeScale * kw);
            const float dbD = powerToDb(sampleVariableRes(magDiff_, freq, octHalfWidth, binHz) * modeScale * kw);

            const size_t idx = static_cast<size_t>(px);
            dispOrig_[idx] += (dbO > dispOrig_[idx] ? 0.85f : 0.24f) * (dbO - dispOrig_[idx]);
            dispFixed_[idx] += (dbF > dispFixed_[idx] ? 0.85f : 0.24f) * (dbF - dispFixed_[idx]);
            dispDiff_[idx] += (dbD > dispDiff_[idx] ? 0.85f : 0.24f) * (dbD - dispDiff_[idx]);
        }
    }

    // Computes calibrated time-domain RMS, 4x oversampled True Peak (dBTP), and 400ms BS.1770-4 Momentary
    // LUFS over a stereo residual window.
    MeterValues computeMeters(const float* diffL, const float* diffR, int count, double sampleRate) {
        MeterValues m;
        if (!diffL || !diffR || count <= 0) return m;
        const double sr = (sampleRate > 8000.0) ? sampleRate : 48000.0;
        updateKWeighting(sr);

        // 1. RMS & 4x True Peak over the latest 40 ms (at least 2048 samples): longer than the gap between two
        // meter refreshes, so no peak goes unseen at high sample rates
        const int rmsLen = std::min(count, std::max(kWinN, static_cast<int>(sr * 0.04)));
        const int rmsStart = count - rmsLen;
        double sumSq = 0.0;
        double maxTp = 0.0;
        for (int i = rmsStart; i < count; ++i) {
            const double l = diffL[i];
            const double r = diffR[i];
            sumSq += 0.5 * (l * l + r * r);
            maxTp = std::max(maxTp, std::max(std::fabs(l), std::fabs(r)));
        }
        if (rmsLen >= kTpTapsPerPhase) {
            for (int i = std::max(rmsStart, kTpTapsPerPhase / 2 - 1); i <= count - (kTpTapsPerPhase / 2 + 1); ++i) {
                for (int ph = 1; ph < 4; ++ph) {
                    double yL = 0.0, yR = 0.0;
                    const int base = i - (kTpTapsPerPhase / 2 - 1);
                    for (int k = 0; k < kTpTapsPerPhase; ++k) {
                        const double c = tpCoeffs_[ph][k];
                        yL += c * diffL[base + k];
                        yR += c * diffR[base + k];
                    }
                    maxTp = std::max(maxTp, std::max(std::fabs(yL), std::fabs(yR)));
                }
            }
        }
        m.rmsDb = (sumSq > 1e-18)
                      ? static_cast<float>(std::clamp(10.0 * std::log10(sumSq / static_cast<double>(rmsLen)), -120.0, 24.0))
                      : -120.0f;
        m.truePeakDb = (maxTp > 1e-9)
                           ? static_cast<float>(std::clamp(20.0 * std::log10(maxTp), -120.0, 24.0))
                           : -120.0f;

        // 2. ITU-R BS.1770-4 K-weighted Momentary LUFS (400 ms window)
        const int lufsLen = std::min(count, std::max(64, static_cast<int>(std::lround(0.4 * sr))));
        const int lufsStart = count - lufsLen;
        BiquadState s1L{}, s2L{}, s1R{}, s2R{};
        double kSumL = 0.0, kSumR = 0.0;
        for (int i = lufsStart; i < count; ++i) {
            const double yL = runBiquad(kwStage2_, runBiquad(kwStage1_, diffL[i], s1L), s2L);
            const double yR = runBiquad(kwStage2_, runBiquad(kwStage1_, diffR[i], s1R), s2R);
            kSumL += yL * yL;
            kSumR += yR * yR;
        }
        const double meanPower = (kSumL + kSumR) / static_cast<double>(lufsLen);
        m.lufs = (meanPower > 1e-18)
                     ? static_cast<float>(std::clamp(-0.691 + 10.0 * std::log10(meanPower), -120.0, 24.0))
                     : -120.0f;
        return m;
    }

    const std::vector<float>& dispOrig() const { return dispOrig_; }
    const std::vector<float>& dispFixed() const { return dispFixed_; }
    const std::vector<float>& dispDiff() const { return dispDiff_; }

private:
    struct BiquadCoeffs {
        double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0;
    };
    struct BiquadState {
        double z1 = 0.0, z2 = 0.0;
    };

    static double runBiquad(const BiquadCoeffs& c, double x, BiquadState& s) {
        const double y = c.b0 * x + s.z1;
        s.z1 = c.b1 * x - c.a1 * y + s.z2;
        s.z2 = c.b2 * x - c.a2 * y;
        return y;
    }

    static double biquadMagSq(const BiquadCoeffs& c, double freq, double sr) {
        constexpr double kPi = 3.14159265358979323846;
        const double w = 2.0 * kPi * freq / sr;
        const double cw = std::cos(w);
        const double c2w = std::cos(2.0 * w);
        const double sw = std::sin(w);
        const double s2w = std::sin(2.0 * w);
        const double nr = c.b0 + c.b1 * cw + c.b2 * c2w;
        const double ni = -(c.b1 * sw + c.b2 * s2w);
        const double dr = 1.0 + c.a1 * cw + c.a2 * c2w;
        const double di = -(c.a1 * sw + c.a2 * s2w);
        const double den = dr * dr + di * di;
        return (den > 1e-24) ? ((nr * nr + ni * ni) / den) : 1.0;
    }

    void updateKWeighting(double sr) {
        if (std::fabs(sr - kwSr_) < 1.0) return;
        kwSr_ = sr;
        constexpr double kPi = 3.14159265358979323846;
        // BS.1770-4 Stage 1: pre-filter high shelf
        {
            constexpr double f0 = 1681.974450955533;
            constexpr double G = 3.999843853973347;
            constexpr double Q = 0.7071752369554196;
            const double K = std::tan(kPi * f0 / sr);
            const double Vh = std::pow(10.0, G / 20.0);
            const double Vb = std::pow(Vh, 0.4996667741545416);
            const double a0 = 1.0 + K / Q + K * K;
            kwStage1_.b0 = (Vh + Vb * K / Q + K * K) / a0;
            kwStage1_.b1 = 2.0 * (K * K - Vh) / a0;
            kwStage1_.b2 = (Vh - Vb * K / Q + K * K) / a0;
            kwStage1_.a1 = 2.0 * (K * K - 1.0) / a0;
            kwStage1_.a2 = (1.0 - K / Q + K * K) / a0;
        }
        // BS.1770-4 Stage 2: RLB high-pass
        {
            constexpr double f0 = 38.13547087602444;
            constexpr double Q = 0.5003270373238773;
            const double K = std::tan(kPi * f0 / sr);
            const double a0 = 1.0 + K / Q + K * K;
            kwStage2_.b0 = 1.0 / a0;
            kwStage2_.b1 = -2.0 / a0;
            kwStage2_.b2 = 1.0 / a0;
            kwStage2_.a1 = 2.0 * (K * K - 1.0) / a0;
            kwStage2_.a2 = (1.0 - K / Q + K * K) / a0;
        }
    }

    double kWeightGainSq(double freq, double sr) const {
        return biquadMagSq(kwStage1_, freq, sr) * biquadMagSq(kwStage2_, freq, sr);
    }

    static double sampleVariableRes(const std::array<double, kFftHalf + 1>& mag, double fCenter,
                                    double octHalfWidth, double binHz) {
        int bLo = static_cast<int>(std::floor((fCenter / octHalfWidth) / binHz));
        int bHi = static_cast<int>(std::ceil((fCenter * octHalfWidth) / binHz));
        if (bLo < 1) bLo = 1;
        if (bHi >= kFftHalf) bHi = kFftHalf - 1;

        if (bHi - bLo <= 1) {
            const double bExact = fCenter / binHz;
            int b0 = static_cast<int>(std::floor(bExact));
            if (b0 < 1) b0 = 1;
            if (b0 >= kFftHalf) b0 = kFftHalf - 1;
            const double frac = std::clamp(bExact - b0, 0.0, 1.0);
            return mag[static_cast<size_t>(b0)] * (1.0 - frac) + mag[static_cast<size_t>(b0 + 1)] * frac;
        }

        double maxP = 0.0;
        for (int b = bLo; b <= bHi; ++b) {
            if (mag[static_cast<size_t>(b)] > maxP) maxP = mag[static_cast<size_t>(b)];
        }
        return maxP;
    }

    static float powerToDb(double pwr) {
        if (!(pwr > 1e-11)) return kDbFloor;
        const double db = 4.342944819 * std::log(pwr);
        if (!(db >= kDbFloor)) return kDbFloor;
        if (db > kDbCeil) return kDbCeil;
        return static_cast<float>(db);
    }

    std::array<double, kFftN> hann_{};
    std::array<int, kFftN> bitRev_{};
    std::array<double, kFftN / 2> cosTbl_{};
    std::array<double, kFftN / 2> sinTbl_{};
    std::array<std::array<double, kTpTapsPerPhase>, 4> tpCoeffs_{};
    double kwSr_ = 0.0;
    BiquadCoeffs kwStage1_{};
    BiquadCoeffs kwStage2_{};
    std::array<double, kFftN> fftRe_{};
    std::array<double, kFftN> fftIm_{};
    std::array<double, kFftHalf + 1> magOrig_{};
    std::array<double, kFftHalf + 1> magFixed_{};
    std::array<double, kFftHalf + 1> magDiff_{};
    std::vector<float> dispOrig_;
    std::vector<float> dispFixed_;
    std::vector<float> dispDiff_;
};

} // namespace PdcFixer
