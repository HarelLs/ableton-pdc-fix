// Pro-Q-style 3-trace Spectrum Diff Analyzer for PDC_Master_Companion.amxd
// Displays:
//   - White  = ORIG  (uncompensated Ableton delay simulation)
//   - Blue   = FIXED (live PDC-fixed Master mix)
//   - Orange = DIFF  (spectral difference between ORIG and FIXED)
// Features:
//   - Single 4096-point Hann-windowed complex FFT packing ORIG (Re) + FIXED (Im)
//   - Log-frequency axis (0 Hz .. 20 kHz) with Pro-Q-style variable resolution:
//     high-res interpolated bins in low end, 1/12-octave RMS smoothing in highs
//   - +4.5 dB/oct tilt around 1 kHz, 90 dB range (0 to -90 dBFS), fast-attack/smooth-release ballistics
//   - Strict ES5 syntax for Max 8 + Max 9 compatibility

autowatch = 1;
mgraphics.init();
mgraphics.relative_coords = 0;
mgraphics.autofill = 0;

var FFT_N = 4096;
var WIN_N = 2048; // Latest 2048 samples zero-padded to 4096 for low transient lag + 11.7 Hz grid
var FFT_HALF = 2048;
var DB_FLOOR = -90.0;
var DB_CEIL = 0.0;
var TILT_DB_PER_OCT = 4.5;

var bufName = (jsarguments.length > 1 && jsarguments[1]) ? String(jsarguments[1]) : "---diffbuf";
var buf = null;
var sampleRate = 48000.0;

function ensureBuf() {
    if (!buf) {
        buf = new Buffer(bufName);
    }
    return buf;
}

function init_buf() {
    buf = new Buffer(bufName);
    mgraphics.redraw();
}

var showOrig = 1;
var showFixed = 1;
var showDiff = 1;

// Preallocated FFT buffers & lookup tables
var hannWin = new Array(FFT_N);
var bitRev = new Array(FFT_N);
var cosTbl = new Array(FFT_N / 2);
var sinTbl = new Array(FFT_N / 2);
var fftRe = new Array(FFT_N);
var fftIm = new Array(FFT_N);

var magOrig = new Array(FFT_HALF + 1);
var magFixed = new Array(FFT_HALF + 1);
var magDiff = new Array(FFT_HALF + 1);

// Smoothed display curves per pixel column
var dispOrig = [];
var dispFixed = [];
var dispDiff = [];
var lastPlotW = 0;

(function initTables() {
    var i, j, bit, ang;
    var sumW = 0.0;
    for (i = 0; i < WIN_N; i++) {
        hannWin[i] = 0.5 * (1.0 - Math.cos((2.0 * Math.PI * i) / (WIN_N - 1)));
        sumW += hannWin[i];
    }
    // Normalize so a 0 dBFS sine wave peaks at 0 dBFS
    var norm = 2.0 / sumW;
    for (i = 0; i < WIN_N; i++) {
        hannWin[i] *= norm;
    }
    for (i = WIN_N; i < FFT_N; i++) {
        hannWin[i] = 0.0;
    }

    var logN = 12; // log2(4096)
    for (i = 0; i < FFT_N; i++) {
        j = 0;
        for (bit = 0; bit < logN; bit++) {
            if ((i >> bit) & 1) j |= (1 << (logN - 1 - bit));
        }
        bitRev[i] = j;
    }
    for (i = 0; i < FFT_N / 2; i++) {
        ang = -2.0 * Math.PI * i / FFT_N;
        cosTbl[i] = Math.cos(ang);
        sinTbl[i] = Math.sin(ang);
    }
    for (i = 0; i <= FFT_HALF; i++) {
        magOrig[i] = 0.0;
        magFixed[i] = 0.0;
        magDiff[i] = 0.0;
    }
})();

function sr(val) {
    var v = parseFloat(val);
    if (v > 8000.0) sampleRate = v;
}

function show_orig(v) {
    showOrig = parseInt(v, 10) ? 1 : 0;
    mgraphics.redraw();
}

function show_fixed(v) {
    showFixed = parseInt(v, 10) ? 1 : 0;
    mgraphics.redraw();
}

function show_diff(v) {
    showDiff = parseInt(v, 10) ? 1 : 0;
    mgraphics.redraw();
}

function bang() {
    mgraphics.redraw();
}

function msg_int(writePos) {
    analyzeAt(parseInt(writePos, 10) || 0);
}

function msg_float(writePos) {
    analyzeAt(Math.floor(writePos) || 0);
}

function write_pos(writePos) {
    analyzeAt(parseInt(writePos, 10) || 0);
}

function computePackedFFT(origSamples, fixedSamples, writePos) {
    var i, k, r, len, half, step, idx1, idx2, twIdx;
    var c, s, tRe, tIm, uRe, uIm;
    var nMask = FFT_N - 1;

    var offset = FFT_N - WIN_N;
    for (i = 0; i < FFT_N; i++) {
        r = bitRev[i];
        if (r < WIN_N) {
            var srcIdx = (writePos + offset + r) & nMask;
            var w = hannWin[r];
            fftRe[i] = (origSamples[srcIdx] || 0.0) * w;
            fftIm[i] = (fixedSamples[srcIdx] || 0.0) * w;
        } else {
            fftRe[i] = 0.0;
            fftIm[i] = 0.0;
        }
    }

    for (len = 2; len <= FFT_N; len <<= 1) {
        half = len >> 1;
        step = FFT_N / len;
        for (i = 0; i < FFT_N; i += len) {
            twIdx = 0;
            for (k = 0; k < half; k++) {
                idx1 = i + k;
                idx2 = idx1 + half;
                c = cosTbl[twIdx];
                s = sinTbl[twIdx];
                tRe = fftRe[idx2] * c - fftIm[idx2] * s;
                tIm = fftRe[idx2] * s + fftIm[idx2] * c;
                uRe = fftRe[idx1];
                uIm = fftIm[idx1];
                fftRe[idx1] = uRe + tRe;
                fftIm[idx1] = uIm + tIm;
                fftRe[idx2] = uRe - tRe;
                fftIm[idx2] = uIm - tIm;
                twIdx += step;
            }
        }
    }

    // Unpack two real spectra (ORIG from Re, FIXED from Im) and compute complex DIFF = 0.5*(FIXED - ORIG)
    magOrig[0] = fftRe[0] * fftRe[0];
    magFixed[0] = fftIm[0] * fftIm[0];
    var dcDiff = 0.5 * (fftIm[0] - fftRe[0]);
    magDiff[0] = dcDiff * dcDiff;

    for (k = 1; k < FFT_HALF; k++) {
        var nk = FFT_N - k;
        var zr = fftRe[k], zi = fftIm[k];
        var zcr = fftRe[nk], zci = -fftIm[nk];

        var oRe = 0.5 * (zr + zcr);
        var oIm = 0.5 * (zi + zci);
        var fRe = 0.5 * (zi - zci);
        var fIm = -0.5 * (zr - zcr);
        var dRe = fRe - oRe;
        var dIm = fIm - oIm;

        magOrig[k] = oRe * oRe + oIm * oIm;
        magFixed[k] = fRe * fRe + fIm * fIm;
        magDiff[k] = dRe * dRe + dIm * dIm;
    }

    var nyqO = fftRe[FFT_HALF];
    var nyqF = fftIm[FFT_HALF];
    var nyqD = nyqF - nyqO;
    magOrig[FFT_HALF] = nyqO * nyqO;
    magFixed[FFT_HALF] = nyqF * nyqF;
    magDiff[FFT_HALF] = nyqD * nyqD;
}

function sampleVariableResPower(magArr, fCenter, octHalfWidth, binHz) {
    var fLo = fCenter / octHalfWidth;
    var fHi = fCenter * octHalfWidth;
    var bLo = Math.floor(fLo / binHz);
    var bHi = Math.ceil(fHi / binHz);
    if (bLo < 1) bLo = 1;
    if (bHi >= FFT_HALF) bHi = FFT_HALF - 1;

    // Low end: narrow bin spacing -> linearly interpolate exact fractional bin for sharp sub/bass detail
    if (bHi - bLo <= 1) {
        var bExact = fCenter / binHz;
        var b0 = Math.floor(bExact);
        if (b0 < 1) b0 = 1;
        if (b0 >= FFT_HALF) b0 = FFT_HALF - 1;
        var frac = bExact - b0;
        if (frac < 0.0) frac = 0.0;
        if (frac > 1.0) frac = 1.0;
        return magArr[b0] * (1.0 - frac) + magArr[b0 + 1] * frac;
    }

    // Mid/High end: peak power across 1/12-octave window so 0 dBFS sines stay 0 dBFS across all octaves
    var maxP = 0.0;
    for (var b = bLo; b <= bHi; b++) {
        if (magArr[b] > maxP) maxP = magArr[b];
    }
    return maxP;
}

function powerToTiltedDb(pwr, freq) {
    if (!(pwr > 1e-11)) return DB_FLOOR;
    var db = 4.342944819 * Math.log(pwr); // 10 * log10(pwr)
    var tilt = TILT_DB_PER_OCT * (Math.log(freq / 1000.0) / 0.69314718056);
    var out = db + tilt;
    if (!(out >= DB_FLOOR)) out = DB_FLOOR;
    if (out > DB_CEIL) out = DB_CEIL;
    return out;
}

function analyzeAt(writePos) {
    var b = ensureBuf();
    var fc = b.framecount();
    var cc = b.channelcount();
    if (fc < FFT_N || cc < 2) {
        mgraphics.redraw();
        return;
    }

    var origSamples = b.peek(1, 0, FFT_N);
    var fixedSamples = b.peek(2, 0, FFT_N);
    if (!origSamples || !fixedSamples || origSamples.length < FFT_N || fixedSamples.length < FFT_N) {
        return;
    }

    computePackedFFT(origSamples, fixedSamples, writePos & (FFT_N - 1));

    var sz = mgraphics.size;
    var plotW = Math.max(32, Math.floor(sz[0] - 28));
    if (plotW !== lastPlotW) {
        dispOrig = new Array(plotW);
        dispFixed = new Array(plotW);
        dispDiff = new Array(plotW);
        for (var initI = 0; initI < plotW; initI++) {
            dispOrig[initI] = DB_FLOOR;
            dispFixed[initI] = DB_FLOOR;
            dispDiff[initI] = DB_FLOOR;
        }
        lastPlotW = plotW;
    }

    var binHz = sampleRate / FFT_N;
    var fMin = 20.0;
    var fMax = 20000.0;
    var logRatio = Math.log(fMax / fMin);
    var octHalfWidth = Math.pow(2.0, 1.0 / 24.0); // 1/12-octave total width in mids/highs

    for (var px = 0; px < plotW; px++) {
        var normX = (plotW > 1) ? (px / (plotW - 1)) : 0.0;
        var freq = fMin * Math.exp(normX * logRatio);

        var dbO = powerToTiltedDb(sampleVariableResPower(magOrig, freq, octHalfWidth, binHz), freq);
        var dbF = powerToTiltedDb(sampleVariableResPower(magFixed, freq, octHalfWidth, binHz), freq);
        var dbD = powerToTiltedDb(sampleVariableResPower(magDiff, freq, octHalfWidth, binHz), freq);

        // Fast attack (0.85), smooth release (0.24)
        dispOrig[px] += (dbO > dispOrig[px] ? 0.85 : 0.24) * (dbO - dispOrig[px]);
        dispFixed[px] += (dbF > dispFixed[px] ? 0.85 : 0.24) * (dbF - dispFixed[px]);
        dispDiff[px] += (dbD > dispDiff[px] ? 0.85 : 0.24) * (dbD - dispDiff[px]);
    }

    mgraphics.redraw();
}

function clampVal(v, lo, hi) {
    if (!(v >= lo)) return lo;
    if (v > hi) return hi;
    return v;
}

function drawCurve(arr, plotX, plotY, plotW, plotH, lineCol, fillAlpha) {
    if (!arr || arr.length !== plotW) return;
    var i, x, y;
    var span = DB_CEIL - DB_FLOOR;
    var yMin = plotY + 0.5;
    var yMax = plotY + plotH - 0.5;

    if (fillAlpha > 0.0) {
        mgraphics.new_path();
        mgraphics.move_to(plotX, plotY + plotH);
        for (i = 0; i < plotW; i++) {
            x = plotX + i;
            y = clampVal(plotY + ((DB_CEIL - arr[i]) / span) * plotH, yMin, yMax);
            mgraphics.line_to(x, y);
        }
        mgraphics.line_to(plotX + plotW - 1, plotY + plotH);
        mgraphics.close_path();
        mgraphics.set_source_rgba(lineCol[0], lineCol[1], lineCol[2], fillAlpha);
        mgraphics.fill();
    }

    mgraphics.new_path();
    for (i = 0; i < plotW; i++) {
        x = plotX + i;
        y = clampVal(plotY + ((DB_CEIL - arr[i]) / span) * plotH, yMin, yMax);
        if (i === 0) mgraphics.move_to(x, y);
        else mgraphics.line_to(x, y);
    }
    mgraphics.set_line_width(1.25);
    mgraphics.set_source_rgba(lineCol[0], lineCol[1], lineCol[2], lineCol[3]);
    mgraphics.stroke();
}

function freqToX(freq, plotX, plotW) {
    var fMin = 20.0;
    var fMax = 20000.0;
    if (freq <= fMin) return plotX;
    if (freq >= fMax) return plotX + plotW - 1;
    return plotX + (Math.log(freq / fMin) / Math.log(fMax / fMin)) * (plotW - 1);
}

function paint() {
    var sz = mgraphics.size;
    var w = sz[0];
    var h = sz[1];

    var plotX = 24;
    var plotY = 5;
    var plotW = Math.max(32, Math.floor(w - 28));
    var plotH = Math.max(24, Math.floor(h - 19));

    mgraphics.identity_matrix();
    mgraphics.new_path();

    // Obsidian background
    mgraphics.set_source_rgba(0.047, 0.051, 0.059, 1.0);
    mgraphics.rectangle(0, 0, w, h);
    mgraphics.fill();

    mgraphics.select_font_face("JetBrains Mono Medium");
    mgraphics.set_font_size(7.0);

    // Horizontal dBFS grid + left scale labels
    var dbs = [0, -20, -40, -60, -80];
    var span = DB_CEIL - DB_FLOOR;
    for (var di = 0; di < dbs.length; di++) {
        var dbVal = dbs[di];
        var gy = Math.round(plotY + ((DB_CEIL - dbVal) / span) * plotH) + 0.5;
        mgraphics.new_path();
        mgraphics.set_line_width(1.0);
        mgraphics.set_source_rgba(0.13, 0.14, 0.17, 1.0);
        mgraphics.move_to(plotX, gy);
        mgraphics.line_to(plotX + plotW, gy);
        mgraphics.stroke();

        var lbl = String(dbVal);
        var tm = mgraphics.text_measure(lbl);
        mgraphics.set_source_rgba(0.541, 0.565, 0.608, 1.0);
        mgraphics.move_to(plotX - tm[0] - 3, gy + 2.5);
        mgraphics.show_text(lbl);
    }

    // Vertical log-frequency grid + bottom frequency labels (0Hz .. 20k)
    var freqTicks = [
        [20, "0Hz"],
        [100, "100"],
        [500, "500"],
        [1000, "1k"],
        [5000, "5k"],
        [20000, "20k"]
    ];
    for (var fi = 0; fi < freqTicks.length; fi++) {
        var fVal = freqTicks[fi][0];
        var fTxt = freqTicks[fi][1];
        var fx = Math.round(freqToX(fVal, plotX, plotW)) + 0.5;

        if (fi > 0 && fi < freqTicks.length - 1) {
            mgraphics.new_path();
            mgraphics.set_line_width(1.0);
            mgraphics.set_source_rgba(0.13, 0.14, 0.17, 1.0);
            mgraphics.move_to(fx, plotY);
            mgraphics.line_to(fx, plotY + plotH);
            mgraphics.stroke();
        }

        var fm = mgraphics.text_measure(fTxt);
        var tx = fx - fm[0] * 0.5;
        if (fi === 0) tx = plotX;
        if (fi === freqTicks.length - 1) tx = plotX + plotW - fm[0];
        mgraphics.set_source_rgba(0.541, 0.565, 0.608, 1.0);
        mgraphics.move_to(tx, plotY + plotH + 10);
        mgraphics.show_text(fTxt);
    }

    // Draw enabled spectrum traces: White = ORIG, Blue = FIXED, Orange = DIFF
    if (showOrig) {
        drawCurve(dispOrig, plotX, plotY, plotW, plotH, [0.925, 0.937, 0.957, 0.92], 0.06);
    }
    if (showFixed) {
        drawCurve(dispFixed, plotX, plotY, plotW, plotH, [0.231, 0.510, 0.965, 0.95], 0.10);
    }
    if (showDiff) {
        drawCurve(dispDiff, plotX, plotY, plotW, plotH, [0.922, 0.478, 0.141, 0.98], 0.22);
    }

    // Crisp midnight-navy plot frame border
    mgraphics.new_path();
    mgraphics.set_line_width(1.0);
    mgraphics.set_source_rgba(0.165, 0.341, 0.616, 1.0);
    mgraphics.rectangle(plotX + 0.5, plotY + 0.5, plotW - 1, plotH - 1);
    mgraphics.stroke();
}
