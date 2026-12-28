#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace PdcFixer {

// Pro-Q-style 4096-point Hann-windowed packed complex FFT spectrum diff analyzer:
// - White  = ORIG  (the mix as Live's own PDC alone would play it: FIXED - NULL residual, i.e. BYPASS)
// - Blue   = FIXED (live Master mix with every track's unreported latency compensated)
// - Orange = DIFF  (spectrum of FIXED - ORIG = exactly the signal the NULL button plays)
class SpectrumDiffAnalyzer {
public:
    static constexpr int kFftN = 4096;
    static constexpr int kWinN = 2048; // 2048-sample active window zero-padded to 4096 for low ~21ms transient lag
    static constexpr int kFftHalf = 2048;
    static constexpr float kDbFloor = -90.0f;
    static constexpr float kDbCeil = 0.0f;
    static constexpr double kTiltDbPerOct = 4.5;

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
        magOrig_.fill(0.0);
        magFixed_.fill(0.0);
        magDiff_.fill(0.0);
    }

    void analyze(const float* origSamples, const float* fixedSamples, double sampleRate, int plotW) {
        if (!origSamples || !fixedSamples || plotW <= 0) return;
        const double sr = (sampleRate > 8000.0) ? sampleRate : 48000.0;
        constexpr int kOffset = kFftN - kWinN; // Use the latest 2048 samples at the tail of the 4096 buffer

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

        for (int px = 0; px < plotW; ++px) {
            const double normX = (plotW > 1) ? (static_cast<double>(px) / (plotW - 1)) : 0.0;
            const double freq = fMin * std::exp(normX * logRatio);

            const float dbO = powerToTiltedDb(sampleVariableRes(magOrig_, freq, octHalfWidth, binHz), freq);
            const float dbF = powerToTiltedDb(sampleVariableRes(magFixed_, freq, octHalfWidth, binHz), freq);
            const float dbD = powerToTiltedDb(sampleVariableRes(magDiff_, freq, octHalfWidth, binHz), freq);

            const size_t idx = static_cast<size_t>(px);
            dispOrig_[idx] += (dbO > dispOrig_[idx] ? 0.85f : 0.24f) * (dbO - dispOrig_[idx]);
            dispFixed_[idx] += (dbF > dispFixed_[idx] ? 0.85f : 0.24f) * (dbF - dispFixed_[idx]);
            dispDiff_[idx] += (dbD > dispDiff_[idx] ? 0.85f : 0.24f) * (dbD - dispDiff_[idx]);
        }
    }

    const std::vector<float>& dispOrig() const { return dispOrig_; }
    const std::vector<float>& dispFixed() const { return dispFixed_; }
    const std::vector<float>& dispDiff() const { return dispDiff_; }

private:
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

    static float powerToTiltedDb(double pwr, double freq) {
        if (!(pwr > 1e-11)) return kDbFloor;
        const double db = 4.342944819 * std::log(pwr);
        const double tilt = kTiltDbPerOct * (std::log(freq / 1000.0) / 0.69314718056);
        const double out = db + tilt;
        if (!(out >= kDbFloor)) return kDbFloor;
        if (out > kDbCeil) return kDbCeil;
        return static_cast<float>(out);
    }

    std::array<double, kFftN> hann_{};
    std::array<int, kFftN> bitRev_{};
    std::array<double, kFftN / 2> cosTbl_{};
    std::array<double, kFftN / 2> sinTbl_{};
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
