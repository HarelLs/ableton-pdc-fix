#include "master/pdc_master_ui.h"
#include "core/pdc_hub.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace PdcFixer {

namespace {

constexpr UiColor kColBgPanel     {0.071f, 0.078f, 0.090f, 1.0f}; // #121417
constexpr UiColor kColBgInset     {0.047f, 0.051f, 0.059f, 1.0f}; // #0C0D0F
constexpr UiColor kColBtnOff      {0.102f, 0.110f, 0.125f, 1.0f}; // #1A1C20
constexpr UiColor kColBtnActive   {0.141f, 0.278f, 0.502f, 1.0f}; // #244780
constexpr UiColor kColNavyBorder  {0.165f, 0.341f, 0.616f, 1.0f}; // #2A579D
constexpr UiColor kColTextWhite   {0.925f, 0.937f, 0.957f, 1.0f}; // #ECEFF4
constexpr UiColor kColTextDim     {0.541f, 0.565f, 0.608f, 1.0f}; // #8A909B
constexpr UiColor kColOrange      {0.922f, 0.478f, 0.141f, 1.0f}; // #EB7A24
constexpr UiColor kColOrangeFill  {0.240f, 0.120f, 0.040f, 1.0f};
constexpr UiColor kColBlue        {0.231f, 0.510f, 0.965f, 1.0f}; // #3B82F6
constexpr UiColor kColBlueFill    {0.075f, 0.165f, 0.325f, 1.0f};
constexpr UiColor kColWhiteFill   {0.160f, 0.170f, 0.210f, 1.0f};
constexpr UiColor kColCrimson     {0.863f, 0.149f, 0.149f, 1.0f}; // #DC2626
constexpr UiColor kColCrimsonFill {0.247f, 0.078f, 0.094f, 1.0f}; // #3F1418
constexpr UiColor kColHdrBg       {0.094f, 0.102f, 0.122f, 1.0f}; // #181A1F
constexpr UiColor kColRowPing     {0.059f, 0.125f, 0.239f, 1.0f}; // #0F203D
constexpr UiColor kColRowLom      {0.071f, 0.078f, 0.094f, 1.0f}; // #121418
constexpr UiColor kColRowLomText  {0.843f, 0.863f, 0.894f, 1.0f};
constexpr UiColor kColGridLine    {0.130f, 0.140f, 0.170f, 1.0f};

// Fixed left control column coordinates (logical design space; scaled by uiScale() when window grows)
constexpr MasterUiController::Rect kRcToggleTracks { 60.f,   7.f,  68.f, 15.f};
constexpr MasterUiController::Rect kRcToggleDiff   {131.f,   7.f,  48.f, 15.f};
constexpr MasterUiController::Rect kRcNull         {182.f,   7.f,  43.f, 15.f};
constexpr MasterUiController::Rect kRcBypass       {228.f,   7.f,  48.f, 15.f};
constexpr MasterUiController::Rect kRcPlayhead     { 12.f,  33.f, 129.f, 20.f};
constexpr MasterUiController::Rect kRcSnapBar      {147.f,  33.f, 129.f, 20.f};
constexpr MasterUiController::Rect kRcAutoAdd      { 12.f,  57.f, 129.f, 17.f};
constexpr MasterUiController::Rect kRcPreFx        {147.f,  57.f, 129.f, 17.f};
constexpr MasterUiController::Rect kRcPingAll      { 12.f,  78.f, 129.f, 17.f};
constexpr MasterUiController::Rect kRcScan         {147.f,  78.f, 129.f, 17.f};
constexpr MasterUiController::Rect kRcRemoveAll    { 12.f,  99.f, 129.f, 17.f};
constexpr MasterUiController::Rect kRcStop         {147.f,  99.f, 129.f, 17.f};
constexpr MasterUiController::Rect kRcLogHeader    { 12.f, 120.f, 202.f, 13.f};
constexpr MasterUiController::Rect kRcReadSet      {213.f, 120.f,  63.f, 13.f};
constexpr float kScrollbarW = 12.f;

float clampF(float v, float lo, float hi) {
    if (!(v >= lo)) return lo;
    if (v > hi) return hi;
    return v;
}

float freqToPlotX(double freq, float plotX, float plotW) {
    constexpr double fMin = 20.0;
    constexpr double fMax = 20000.0;
    if (freq <= fMin) return plotX;
    if (freq >= fMax) return plotX + plotW - 1.0f;
    return plotX + static_cast<float>((std::log(freq / fMin) / std::log(fMax / fMin)) * (plotW - 1.0f));
}

std::string formatHzShort(int hz) {
    if (hz >= 1000) {
        char b[24];
        if ((hz % 1000) < 50) std::snprintf(b, sizeof(b), "%dk", hz / 1000);
        else std::snprintf(b, sizeof(b), "%.1fk", static_cast<double>(hz) / 1000.0);
        return b;
    }
    return std::to_string(hz) + "Hz";
}

std::string formatVarBandRange(int loHz, int hiHz, int mask) {
    if (loHz > 0 && hiHz > loHz) {
        return formatHzShort(loHz) + "-" + formatHzShort(hiHz) + (hiHz >= 1000 ? "Hz" : "");
    }
    static constexpr const char* kLo[4] = {"120Hz", "600Hz", "2kHz", "6kHz"};
    static constexpr const char* kHi[4] = {"600Hz", "2kHz", "6kHz", "14kHz"};
    std::string out;
    int i = 0;
    while (i < 4) {
        if (((mask >> i) & 1) == 0) {
            ++i;
            continue;
        }
        int j = i;
        while (j + 1 < 4 && (((mask >> (j + 1)) & 1) != 0)) ++j;
        if (!out.empty()) out += ", ";
        out += std::string(kLo[i]) + "-" + kHi[j];
        i = j + 1;
    }
    return out.empty() ? std::string("freq-dep") : out;
}

// A PING row whose latency depends on frequency: shown as VAR, or FIX once Phase Fix aligns it (P1-4)
bool rowIsVar(const TrackLatencyRow& r, PhaseState& state) {
    state = PhaseState::None;
    if (r.type != "PING" || r.channel < 1 || r.channel > PdcHub::kNumChannels) return false;
    const auto& sl = PdcHub::instance().channel(r.channel);
    state = static_cast<PhaseState>(sl.phaseState.load(std::memory_order_relaxed));
    const int conf = sl.pingConfidence.load(std::memory_order_relaxed);
    return (conf >= 0 && conf < 50) || state != PhaseState::None;
}

// Phase Fix lines tracks up with each other; the Main has nothing to line up with and would only delay everything.
// P2-1: LONG. Orange while the user has to say whether so much hidden latency is real; blue once it is fixed (then VAR
// and FIX, which are about the same track, come first).
bool rowLongOpen(const TrackLatencyRow& r) { return r.longLat > 0 && !r.longOn; }

bool rowIsMain(const TrackLatencyRow& r) { return r.channel >= PdcHub::kNumChannels; }

std::vector<std::string> wrapLogText(IDrawContext& ctx, const std::string& text,
                                     float maxW, float fontSize) {
    std::vector<std::string> lines;
    if (text.empty()) return lines;
    std::string cur;
    size_t i = 0;
    while (i < text.size()) {
        if (text[i] == '\n') {
            lines.push_back(cur);
            cur.clear();
            ++i;
            continue;
        }
        while (i < text.size() && text[i] == ' ') ++i;
        if (i >= text.size()) break;
        size_t j = i;
        while (j < text.size() && text[j] != ' ' && text[j] != '\n') ++j;
        const std::string word = text.substr(i, j - i);
        i = j;

        const std::string cand = cur.empty() ? word : (cur + " " + word);
        if (ctx.measureTextWidth(cand, fontSize, false) <= maxW) {
            cur = cand;
        } else {
            if (!cur.empty()) {
                lines.push_back(cur);
                cur.clear();
            }
            if (ctx.measureTextWidth(word, fontSize, false) <= maxW) {
                cur = word;
            } else {
                for (char ch : word) {
                    const std::string next = cur + ch;
                    if (!cur.empty() && ctx.measureTextWidth(next, fontSize, false) > maxW) {
                        lines.push_back(cur);
                        cur.assign(1, ch);
                    } else {
                        cur = next;
                    }
                }
            }
        }
    }
    if (!cur.empty()) lines.push_back(cur);
    return lines;
}

} // namespace

MasterUiController::MasterUiController(std::shared_ptr<MasterSpectrumRing> ring)
    : ring_(std::move(ring)) {
    tmpFixed_.resize(SpectrumDiffAnalyzer::kFftN, 0.0f);
    tmpOrig_.resize(SpectrumDiffAnalyzer::kFftN, 0.0f);
}

MasterUiController::~MasterUiController() {
    shutdown();
}

void MasterUiController::syncNullAnalysis() {
    // The DIFF panel shows the NULL residual, so the tracks must produce it while the panel is open and not bypassed.
    PdcHub::instance().setNullAnalysisEnabled(activeViews_ > 0 && model_.showDiff != 0 && !model_.bypass);
}

void MasterUiController::start() {
    ++activeViews_;
    syncNullAnalysis();
    syncMeterTarget();
    remote_.setDesiredState(model_.mode, model_.bypass);
    remote_.start();
    remote_.requestScan(model_.mode, model_.bypass);
    dirty_ = true;
}

void MasterUiController::postStateWithoutView() {
    if (activeViews_ > 0) return;  // the running bridge sends the same state within its next scan
    const double sr = ring_ ? ring_->sampleRate() : 0.0;
    remote_.setSampleRate(sr);
    remote_.postState(model_.mode, model_.bypass);
}

void MasterUiController::stop() {
    if (activeViews_ > 1) {
        --activeViews_;
        return;
    }
    shutdown();
}

void MasterUiController::shutdown() {
    activeViews_ = 0;
    syncNullAnalysis();
    if (liveNull_) {
        PdcHub::instance().setLiveNullEnabled(false);
        liveNull_ = false;
    }
    remote_.stop();
}

int MasterUiController::minWidth() const {
    int w = kControlsWidth;
    if (model_.showTracks) w += kTracksMinW;
    if (model_.showDiff) w += kDiffMinW;
    return w;
}

int MasterUiController::minHeight() const {
    return model_.showLog ? kHeight : kMinLogCollapsedHeight;
}

int MasterUiController::baseWidth() const {
    int w = kControlsWidth;
    if (model_.showTracks) w += kTracksDefaultW;
    if (model_.showDiff) w += kDiffDefaultW;
    return w;
}

int MasterUiController::baseHeight() const {
    return model_.showLog ? kHeight : kMinLogCollapsedHeight;
}

float MasterUiController::uiScale() const {
    const float sx = static_cast<float>(std::max(minWidth(), viewW_)) / static_cast<float>(baseWidth());
    const float sy = static_cast<float>(std::max(minHeight(), viewH_)) / static_cast<float>(baseHeight());
    return clampF(std::min(sx, sy), 1.0f, 3.0f);
}

void MasterUiController::setViewSize(int w, int h) {
    const int cw = std::max(minWidth(), w);
    const int ch = std::max(minHeight(), h);
    if (cw != viewW_ || ch != viewH_) {
        viewW_ = cw;
        viewH_ = ch;
        dirty_ = true;
    }
}

int MasterUiController::outdatedListenerRows() const {
    int n = 0;
    for (const auto& row : cachedSnap_.rows) {
        if (rowListenerOutdated(row)) ++n;
    }
    return n;
}

std::string MasterUiController::versionLabel(bool& warn) const {
    const std::string own = "v" PDCFIXER_VERSION_STR;
    warn = true;
    if (!cachedSnap_.scriptVersion.empty() && cachedSnap_.scriptVersion != PDCFIXER_VERSION_STR) {
        return own + " - Remote Script v" + cachedSnap_.scriptVersion + ": run the installer";
    }
    const int old = outdatedListenerRows();
    if (old > 0) {
        return own + " - " + std::to_string(old) + (old == 1 ? " track" : " tracks") + " with old listeners";
    }
    warn = false;
    return own;
}

void MasterUiController::setRowsForTest(std::vector<TrackLatencyRow> rows) {
    cachedSnap_.rows = std::move(rows);
    const Layout lay = computeLayout();
    const int maxScroll = std::max(0, static_cast<int>(cachedSnap_.rows.size()) - lay.visibleRows);
    scrollOffset_ = std::clamp(scrollOffset_, 0, maxScroll);
    dirty_ = true;
}

void MasterUiController::setModel(const MasterUiModel& m) {
    const bool diffChanged = (m.showDiff != model_.showDiff);
    const bool tracksChanged = (m.showTracks != model_.showTracks);
    const bool logChanged = (m.showLog != model_.showLog);
    const bool meterChanged = (m.meterMode != model_.meterMode);
    const float prevScale = uiScale();
    model_ = m;
    if (meterChanged) {
        lastRingWp_ = MasterSpectrumRing::kForceRefresh;
        lastMeterWp_ = MasterSpectrumRing::kForceRefresh;
    }
    if (model_.bypass && liveNull_) {
        // BYPASS from automation / a preset (not the button): the null monitor needs PDCFixer active
        liveNull_ = false;
        PdcHub::instance().setLiveNullEnabled(false);
    }
    if (diffChanged) {
        viewW_ += static_cast<int>(std::lround((model_.showDiff ? kDiffDefaultW : -kDiffDefaultW) * prevScale));
    }
    if (tracksChanged) {
        viewW_ += static_cast<int>(std::lround((model_.showTracks ? kTracksDefaultW : -kTracksDefaultW) * prevScale));
    }
    if (logChanged) {
        viewH_ += static_cast<int>(std::lround((model_.showLog ? kLogBodyHeight : -kLogBodyHeight) * prevScale));
    }
    viewW_ = std::max(minWidth(), viewW_);
    viewH_ = std::max(minHeight(), viewH_);
    syncNullAnalysis();
    syncMeterTarget();
    remote_.setDesiredState(model_.mode, model_.bypass);
    dirty_ = true;
    if ((diffChanged || tracksChanged || logChanged) && onResize_) {
        onResize_(viewW_, viewH_);
    }
}

MasterUiController::Layout MasterUiController::computeLayout() const {
    Layout lay;
    const float s = uiScale();
    lay.w = static_cast<float>(std::max(minWidth(), viewW_)) / s;
    lay.h = static_cast<float>(std::max(minHeight(), viewH_)) / s;
    lay.toggleTracks = kRcToggleTracks;
    lay.showDiff = kRcToggleDiff;
    lay.nullBtn = kRcNull;
    lay.bypass = kRcBypass;
    lay.logHeader = kRcLogHeader;
    lay.readSet = kRcReadSet;
    if (model_.showLog) {
        lay.statusBox = {12.f, 133.f, 264.f, std::max(26.f, lay.h - 146.f)};
    } else {
        lay.statusBox = {0.f, 0.f, 0.f, 0.f};
    }

    auto layoutDiffPanel = [&](float panel2X, float panel2W) {
        const float specX = panel2X + 10.f;
        const float specW = std::max(150.f, panel2W - 20.f);
        const float chkY = lay.h - 43.f;
        lay.diffPanel = {panel2X, 0.f, panel2W, lay.h};
        lay.specBox = {specX, 20.f, specW, std::max(60.f, chkY - 23.f)};

        // Align all DIFF controls to the inner FFT plot frame (excluding the 24 px dB-label gutter).
        const float plotX = specX + 24.f;
        const float plotY = lay.specBox.y + 5.f;
        const float plotW = std::max(32.f, specW - 28.f);
        const float plotH = std::max(24.f, lay.specBox.h - 19.f);
        lay.fftPlot = {plotX, plotY, plotW, plotH};
        lay.meterLabel = {plotX + 2.f, plotY + plotH - 12.5f, std::max(40.f, plotW - 4.f), 10.5f};

        const float chkW = std::floor((plotW - 6.f) / 3.f);
        constexpr float kBtnRmsW = 32.f;
        constexpr float kBtnTpW = 28.f;
        constexpr float kBtnLufsW = 36.f;
        constexpr float kBtnGap = 3.f;
        constexpr float kSelTotalW = kBtnRmsW + kBtnTpW + kBtnLufsW + kBtnGap * 2.f;
        const float selX = plotX + (plotW - kSelTotalW) * 0.5f;
        const float titleY = chkY + 16.f;
        const float selY = chkY + 25.f;

        lay.chkOrig = {plotX, chkY, chkW, 14.f};
        lay.chkFixed = {plotX + chkW + 3.f, chkY, chkW, 14.f};
        lay.chkDiff = {plotX + (chkW + 3.f) * 2.f, chkY, plotW - (chkW + 3.f) * 2.f, 14.f};
        lay.meterTitle = {plotX, titleY, plotW, 9.f};
        lay.btnMeterRms = {selX, selY, kBtnRmsW, 13.f};
        lay.btnMeterTp = {selX + kBtnRmsW + kBtnGap, selY, kBtnTpW, 13.f};
        lay.btnMeterLufs = {selX + kBtnRmsW + kBtnTpW + kBtnGap * 2.f, selY, kBtnLufsW, 13.f};
    };

    constexpr float kTableX = 286.f;
    if (model_.showTracks && !model_.showDiff) {
        const float tableW = std::max(202.f, lay.w - kTableX - 12.f);
        lay.mainPanel = {0.f, 0.f, lay.w, lay.h};
        lay.table = {kTableX, 10.f, tableW, std::max(128.f, lay.h - 20.f)};
    } else if (model_.showTracks && model_.showDiff) {
        const float availW = std::max(382.f, lay.w - kTableX - 12.f);
        const float extraW = std::max(0.f, availW - 438.f);
        const float baseTableW = std::min(230.f, availW - 190.f);
        const float tableW = std::max(192.f, baseTableW + extraW * 0.32f);
        const float panel2X = kTableX + tableW + 10.f;
        const float panel2W = std::max(170.f, lay.w - panel2X);

        lay.mainPanel = {0.f, 0.f, panel2X + 2.f, lay.h};
        lay.table = {kTableX, 10.f, tableW, std::max(128.f, lay.h - 20.f)};
        layoutDiffPanel(panel2X, panel2W);
    } else if (!model_.showTracks && model_.showDiff) {
        const float panel2X = static_cast<float>(kControlsWidth);
        const float panel2W = std::max(170.f, lay.w - panel2X);

        lay.mainPanel = {0.f, 0.f, panel2X + 2.f, lay.h};
        layoutDiffPanel(panel2X, panel2W);
    } else {
        lay.mainPanel = {0.f, 0.f, lay.w, lay.h};
    }

    if (model_.showTracks) {
        lay.scrollbar = {lay.table.x + lay.table.w - kScrollbarW, lay.table.y + 1.f,
                         kScrollbarW - 1.f, std::max(16.f, lay.table.h - 2.f)};
        const float dataW = lay.table.w - kScrollbarW;
        lay.colLatW = 70.f;
        lay.colTypeW = 42.f;
        lay.colTrackW = std::max(56.f, dataW - lay.colTypeW - lay.colLatW);
        lay.visibleRows = std::max(1, static_cast<int>((lay.table.h - 16.f) / 16.f));
    } else {
        lay.visibleRows = 1;
    }
    return lay;
}

bool MasterUiController::scrollbarThumb(const Layout& lay, float& outY, float& outH) const {
    const int totalRows = static_cast<int>(cachedSnap_.rows.size());
    if (!model_.showTracks || totalRows <= lay.visibleRows || lay.scrollbar.h <= 2.f) {
        outY = lay.scrollbar.y;
        outH = lay.scrollbar.h;
        return false;
    }
    outH = std::max(18.f, lay.scrollbar.h * (static_cast<float>(lay.visibleRows) / static_cast<float>(totalRows)));
    outH = std::min(outH, lay.scrollbar.h);
    const float frac = static_cast<float>(scrollOffset_) / static_cast<float>(totalRows - lay.visibleRows);
    outY = lay.scrollbar.y + clampF(frac, 0.0f, 1.0f) * (lay.scrollbar.h - outH);
    return true;
}

void MasterUiController::setScrollFromTrackY(const Layout& lay, float y) {
    const int totalRows = static_cast<int>(cachedSnap_.rows.size());
    const int maxScroll = std::max(0, totalRows - lay.visibleRows);
    if (maxScroll == 0) return;
    float thumbY = 0.f, thumbH = 0.f;
    if (!scrollbarThumb(lay, thumbY, thumbH)) return;
    const float travel = std::max(1.0f, lay.scrollbar.h - thumbH);
    const float frac = clampF((y - scrollDragGrabY_ - lay.scrollbar.y) / travel, 0.0f, 1.0f);
    const int next = std::clamp(static_cast<int>(std::lround(frac * static_cast<float>(maxScroll))), 0, maxScroll);
    if (next != scrollOffset_) {
        scrollOffset_ = next;
        dirty_ = true;
    }
}

std::string MasterUiController::formatLat(int samples, double sr) const {
    const int s = std::max(0, samples);
    if (model_.unitMs) {
        const double rate = (sr > 8000.0) ? sr : 48000.0;
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%.1f ms", (static_cast<double>(s) / rate) * 1000.0);
        return buf;
    }
    return std::to_string(s) + " smp";
}

bool MasterUiController::tick() {
    bool needsRepaint = dirty_;
    dirty_ = false;

    if (flashWidget_ != kNone && std::chrono::steady_clock::now() >= flashUntil_) {
        flashWidget_ = kNone;
        needsRepaint = true;
    }

    const RemoteSnapshot snap = remote_.snapshot();
    if (snap.connected != cachedSnap_.connected ||
        snap.busy != cachedSnap_.busy ||
        snap.maxLat != cachedSnap_.maxLat ||
        snap.onCount != cachedSnap_.onCount ||
        snap.pingCount != cachedSnap_.pingCount ||
        snap.missCount != cachedSnap_.missCount ||
        snap.status != cachedSnap_.status ||
        snap.scriptVersion != cachedSnap_.scriptVersion ||
        snap.readSet != cachedSnap_.readSet ||
        snap.rows.size() != cachedSnap_.rows.size()) {
        needsRepaint = true;
    } else {
        for (size_t i = 0; i < snap.rows.size(); ++i) {
            if (snap.rows[i].name != cachedSnap_.rows[i].name ||
                snap.rows[i].type != cachedSnap_.rows[i].type ||
                snap.rows[i].samples != cachedSnap_.rows[i].samples ||
                snap.rows[i].channel != cachedSnap_.rows[i].channel ||
                snap.rows[i].listenerVersion != cachedSnap_.rows[i].listenerVersion ||
                snap.rows[i].approxNull != cachedSnap_.rows[i].approxNull ||
                snap.rows[i].longLat != cachedSnap_.rows[i].longLat ||
                snap.rows[i].longOn != cachedSnap_.rows[i].longOn ||
                snap.rows[i].phaseFix != cachedSnap_.rows[i].phaseFix) {
                needsRepaint = true;
                break;
            }
        }
    }
    cachedSnap_ = snap;
    if (pendingFixTrack_ != 0) {
        // The click is done once the script reports the new setting and has finished measuring
        bool waiting = false;
        for (const auto& row : cachedSnap_.rows) {
            if (row.trackId == pendingFixTrack_) waiting = cachedSnap_.busy || (pendingIsLong_ ? row.longOn : row.phaseFix) != pendingFixOn_;
        }
        if (!waiting || std::chrono::steady_clock::now() >= pendingFixUntil_) {
            pendingFixTrack_ = 0;
            needsRepaint = true;
        }
    }
    // VAR / FIX and their LOG text come straight from the listeners, not from the Remote Script's rows
    uint64_t phaseSig = 1469598103934665603ull;
    for (const auto& row : cachedSnap_.rows) {
        if (row.channel < 1 || row.channel > PdcHub::kNumChannels) continue;
        const auto& sl = PdcHub::instance().channel(row.channel);
        const int conf = sl.pingConfidence.load(std::memory_order_relaxed);
        for (int v : {row.channel, sl.phaseState.load(std::memory_order_relaxed),
                      sl.phaseDelay.load(std::memory_order_relaxed), (conf >= 0 && conf < 50) ? 1 : 0}) {
            phaseSig = (phaseSig ^ static_cast<uint64_t>(static_cast<uint32_t>(v))) * 1099511628211ull;
        }
    }
    if (phaseSig != lastPhaseSig_) {
        lastPhaseSig_ = phaseSig;
        needsRepaint = true;
    }

    const Layout lay = computeLayout();
    const int maxRows = static_cast<int>(cachedSnap_.rows.size());
    const int maxScroll = std::max(0, maxRows - lay.visibleRows);
    if (scrollOffset_ > maxScroll) scrollOffset_ = maxScroll;

    if (ring_) {
        // Always track the real host rate: ms display and the Remote Script's bar math depend on it.
        const double hostSr = ring_->sampleRate();
        if (hostSr > 8000.0) {
            if (hostSr != sampleRate_) needsRepaint = true;
            sampleRate_ = hostSr;
            remote_.setSampleRate(hostSr);
        }
        const int hostBuf = ring_->bufferSize();
        if (hostBuf != bufferSize_) {
            bufferSize_ = hostBuf;
            needsRepaint = true;
        }
    }

    if (liveNull_) {
        auto& hub = PdcHub::instance();
        const int dispDb = static_cast<int>(std::lround(hub.liveNullRmsDb()));
        int maxU = 0;
        const int fixedCh = hub.liveNullStats(maxU);
        if (dispDb != lastNullDispDb_ || fixedCh != lastNullFixedCh_) {
            lastNullDispDb_ = dispDb;
            lastNullFixedCh_ = fixedCh;
            needsRepaint = true;
        }
    }

    if (model_.showDiff && ring_) {
        const int plotW = std::max(32, static_cast<int>(lay.specBox.w) - 28);
        if (plotW != lastPlotW_ || model_.meterMode != lastMeterMode_) {
            lastPlotW_ = plotW;
            lastMeterMode_ = model_.meterMode;
            lastRingWp_ = MasterSpectrumRing::kForceRefresh; // re-analyse at the new width/mode even while paused
        }
        double sr = sampleRate_;
        if (ring_->copyWindow(tmpFixed_.data(), tmpOrig_.data(), SpectrumDiffAnalyzer::kFftN, sr, lastRingWp_)) {
            sampleRate_ = sr;
            fft_.analyze(tmpOrig_.data(), tmpFixed_.data(), sampleRate_, plotW,
                         static_cast<SpectrumDiffAnalyzer::MeterMode>(model_.meterMode));
            needsRepaint = true;
        }
        const uint32_t ctxKey =
            (model_.bypass ? 1u : 0u) | (liveNull_ ? 2u : 0u) | (preferDiffMeter_ ? 4u : 0u) |
            (model_.showOrig ? 8u : 0u) | (model_.showFixed ? 16u : 0u) | (model_.showDiffTrace ? 32u : 0u) |
            (static_cast<uint32_t>(model_.meterMode) << 6);
        const bool ctxChanged = (ctxKey != lastMeterCtxKey_);
        if (ctxChanged) {
            lastMeterCtxKey_ = ctxKey;
            lastMeterWp_ = MasterSpectrumRing::kForceRefresh;
        }
        const int meterWin = std::clamp(static_cast<int>(std::lround(0.4 * sampleRate_)), 2048, 192000);
        if (static_cast<int>(tmpDiffL_.size()) < meterWin) {
            tmpDiffL_.assign(static_cast<size_t>(meterWin), 0.0f);
            tmpDiffR_.assign(static_cast<size_t>(meterWin), 0.0f);
        }
        const auto prevTarget = meterTarget_;
        const auto wantTarget = desiredMeterTarget();
        bool eqOrig = false;
        if (ring_->copyMeterWindow(wantTarget, tmpDiffL_.data(), tmpDiffR_.data(), meterWin, sr, lastMeterWp_, eqOrig)) {
            sampleRate_ = sr;
            meterFixedEqOrig_ = eqOrig;
            syncMeterTarget();
            const auto nextM = fft_.computeMeters(tmpDiffL_.data(), tmpDiffR_.data(), meterWin, sampleRate_);
            // Smooth True Peak release gently so inter-sample spikes remain readable at 30 fps
            if (!ctxChanged && nextM.truePeakDb < diffMeters_.truePeakDb && diffMeters_.truePeakDb > -115.0f) {
                diffMeters_.truePeakDb = std::max(nextM.truePeakDb, diffMeters_.truePeakDb - 0.8f);
            } else {
                diffMeters_.truePeakDb = nextM.truePeakDb;
            }
            diffMeters_.rmsDb = nextM.rmsDb;
            diffMeters_.lufs = nextM.lufs;
            needsRepaint = true;
        } else {
            syncMeterTarget();
            if (meterTarget_ != prevTarget) needsRepaint = true;
        }
    }

    return needsRepaint;
}

MasterSpectrumRing::MeterTarget MasterUiController::desiredMeterTarget() const {
    using MT = MasterSpectrumRing::MeterTarget;
    if (model_.bypass) return MT::Orig;
    if (liveNull_ || preferDiffMeter_ || (model_.showDiffTrace && !model_.showFixed)) return MT::Diff;
    if (!model_.showFixed && model_.showOrig) return MT::Orig;
    return MT::Fixed;
}

void MasterUiController::syncMeterTarget() {
    const auto want = desiredMeterTarget();
    meterTarget_ = (want == MasterSpectrumRing::MeterTarget::Fixed && meterFixedEqOrig_)
                 ? MasterSpectrumRing::MeterTarget::Orig
                 : want;
}

MasterUiController::WidgetId MasterUiController::hitTest(float x, float y, const Layout& lay) const {
    if (kRcPlayhead.contains(x, y)) return kBtnPlayhead;
    if (kRcSnapBar.contains(x, y)) return kBtnSnapBar;
    if (kRcAutoAdd.contains(x, y)) return kBtnAutoAdd;
    if (kRcPreFx.contains(x, y)) return kBtnAddPreFx;
    if (kRcPingAll.contains(x, y)) return kBtnPingAll;
    if (kRcScan.contains(x, y)) return kBtnScan;
    if (kRcRemoveAll.contains(x, y)) return kBtnRemoveAll;
    if (kRcStop.contains(x, y)) return kBtnStop;
    if (lay.readSet.contains(x, y)) return kChkReadSet;
    if (lay.logHeader.contains(x, y)) return kBtnToggleLog;
    if (lay.toggleTracks.contains(x, y)) return kBtnToggleTracks;
    if (lay.showDiff.contains(x, y)) return kBtnShowDiff;
    if (lay.nullBtn.contains(x, y)) return kBtnNull;
    if (lay.bypass.contains(x, y)) return kBtnBypass;
    if (model_.showTracks) {
        if (lay.scrollbar.contains(x, y)) return kScrollbar;
        if (lay.table.contains(x, y)) return kTableArea;
    }
    if (model_.showDiff) {
        if (lay.meterLabel.contains(x, y)) return kBtnMeterTarget;
        if (lay.btnMeterRms.contains(x, y)) return kBtnMeterRms;
        if (lay.btnMeterTp.contains(x, y)) return kBtnMeterTp;
        if (lay.btnMeterLufs.contains(x, y)) return kBtnMeterLufs;
        if (lay.chkOrig.contains(x, y)) return kChkOrig;
        if (lay.chkFixed.contains(x, y)) return kChkFixed;
        if (lay.chkDiff.contains(x, y)) return kChkDiff;
    }
    return kNone;
}

bool MasterUiController::onMouseDown(float x, float y) {
    const float s = uiScale();
    x /= s;
    y /= s;
    const Layout lay = computeLayout();
    const WidgetId w = hitTest(x, y, lay);
    if (w == kNone) return false;

    auto flash = [&](WidgetId wid) {
        flashWidget_ = wid;
        flashUntil_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(100);
    };

    switch (w) {
        case kBtnPlayhead:
            model_.mode = 0;
            if (onParam_) onParam_(kMasterParamMode, 0.0);
            remote_.requestScan(model_.mode, model_.bypass);
            break;
        case kBtnSnapBar:
            model_.mode = 1;
            if (onParam_) onParam_(kMasterParamMode, 1.0);
            remote_.requestScan(model_.mode, model_.bypass);
            break;
        case kBtnAutoAdd:
            flash(kBtnAutoAdd);
            remote_.requestAutoInsert(model_.includeStart, model_.mode, model_.bypass);
            break;
        case kBtnAddPreFx:
            model_.includeStart = model_.includeStart ? 0 : 1;
            if (onParam_) onParam_(kMasterParamIncludeStart, model_.includeStart ? 1.0 : 0.0);
            break;
        case kBtnPingAll:
            flash(kBtnPingAll);
            remote_.requestPingAll(model_.mode, model_.bypass);
            break;
        case kBtnScan:
            flash(kBtnScan);
            remote_.requestScan(model_.mode, model_.bypass);
            break;
        case kBtnRemoveAll:
            flash(kBtnRemoveAll);
            remote_.requestRemoveAll(model_.mode, model_.bypass);
            break;
        case kBtnStop:
            flash(kBtnStop);
            remote_.requestStop();
            break;
        case kChkReadSet:
            // Nothing to switch while the script isn't running: it isn't reading anything then
            if (readSetKnown()) remote_.requestReadSet(cachedSnap_.readSet == 0, model_.mode, model_.bypass);
            break;
        case kBtnToggleLog: {
            const float prevScale = uiScale();
            model_.showLog = !model_.showLog;
            viewH_ = std::max(minHeight(),
                              viewH_ + static_cast<int>(std::lround((model_.showLog ? kLogBodyHeight : -kLogBodyHeight) * prevScale)));
            if (onResize_) onResize_(viewW_, viewH_);
            break;
        }
        case kBtnToggleTracks: {
            const float prevScale = uiScale();
            model_.showTracks = !model_.showTracks;
            draggingScrollbar_ = false;
            viewW_ = std::max(minWidth(),
                              viewW_ + static_cast<int>(std::lround((model_.showTracks ? kTracksDefaultW : -kTracksDefaultW) * prevScale)));
            if (onResize_) onResize_(viewW_, viewH_);
            break;
        }
        case kBtnShowDiff: {
            const float prevScale = uiScale();
            model_.showDiff = model_.showDiff ? 0 : 1;
            viewW_ = std::max(minWidth(),
                              viewW_ + static_cast<int>(std::lround((model_.showDiff ? kDiffDefaultW : -kDiffDefaultW) * prevScale)));
            if (onParam_) onParam_(kMasterParamShowDiff, model_.showDiff ? 1.0 : 0.0);
            syncNullAnalysis();
            if (onResize_) onResize_(viewW_, viewH_);
            break;
        }
        case kBtnNull:
            liveNull_ = !liveNull_;
            if (liveNull_ && model_.bypass) {
                // Live Null requires PDCFixer active (never toggles bypass on its own when exiting)
                model_.bypass = 0;
                if (onParam_) onParam_(kMasterParamBypass, 0.0);
                remote_.requestSetBypass(0, model_.mode);
            }
            lastNullDispDb_ = -120;
            lastNullFixedCh_ = -1;
            PdcHub::instance().setLiveNullEnabled(liveNull_);
            syncNullAnalysis();
            break;
        case kBtnBypass:
            if (liveNull_) {
                liveNull_ = false;
                PdcHub::instance().setLiveNullEnabled(false);
            }
            model_.bypass = model_.bypass ? 0 : 1;
            if (onParam_) onParam_(kMasterParamBypass, model_.bypass ? 1.0 : 0.0);
            remote_.requestSetBypass(model_.bypass, model_.mode);
            syncNullAnalysis();
            break;
        case kChkOrig:
            model_.showOrig = model_.showOrig ? 0 : 1;
            if (onParam_) onParam_(kMasterParamShowOrig, model_.showOrig ? 1.0 : 0.0);
            break;
        case kChkFixed:
            model_.showFixed = model_.showFixed ? 0 : 1;
            if (onParam_) onParam_(kMasterParamShowFixed, model_.showFixed ? 1.0 : 0.0);
            break;
        case kChkDiff:
            model_.showDiffTrace = model_.showDiffTrace ? 0 : 1;
            if (onParam_) onParam_(kMasterParamShowDiffTrace, model_.showDiffTrace ? 1.0 : 0.0);
            break;
        case kBtnMeterTarget:
            preferDiffMeter_ = !preferDiffMeter_;
            lastMeterWp_ = MasterSpectrumRing::kForceRefresh;
            break;
        case kBtnMeterRms:
            model_.meterMode = 0;
            lastRingWp_ = MasterSpectrumRing::kForceRefresh;
            lastMeterWp_ = MasterSpectrumRing::kForceRefresh;
            if (onParam_) onParam_(kMasterParamMeterMode, 0.0);
            break;
        case kBtnMeterTp:
            model_.meterMode = 1;
            lastRingWp_ = MasterSpectrumRing::kForceRefresh;
            lastMeterWp_ = MasterSpectrumRing::kForceRefresh;
            if (onParam_) onParam_(kMasterParamMeterMode, 0.5);
            break;
        case kBtnMeterLufs:
            model_.meterMode = 2;
            lastRingWp_ = MasterSpectrumRing::kForceRefresh;
            lastMeterWp_ = MasterSpectrumRing::kForceRefresh;
            if (onParam_) onParam_(kMasterParamMeterMode, 1.0);
            break;
        case kScrollbar: {
            float thumbY = 0.f, thumbH = 0.f;
            if (scrollbarThumb(lay, thumbY, thumbH)) {
                draggingScrollbar_ = true;
                if (y >= thumbY && y <= thumbY + thumbH) {
                    scrollDragGrabY_ = y - thumbY;
                } else {
                    scrollDragGrabY_ = thumbH * 0.5f;
                    setScrollFromTrackY(lay, y);
                }
            }
            break;
        }
        case kTableArea: {
            const float relY = y - (lay.table.y + 16.0f);
            const float relX = x - lay.table.x;
            const float latColStart = lay.colTrackW + lay.colTypeW;
            const float dataW = lay.table.w - kScrollbarW;
            if (relY < 0.0f) {
                if (relX >= latColStart && relX < dataW) {
                    model_.unitMs = !model_.unitMs;
                }
                break;
            }
            if (relX >= latColStart && relX < dataW) {
                model_.unitMs = !model_.unitMs;
            } else if (relX < dataW) {
                const int rowIdx = scrollOffset_ + static_cast<int>(relY / 16.0f);
                if (rowIdx >= 0 && rowIdx < static_cast<int>(cachedSnap_.rows.size())) {
                    const auto& row = cachedSnap_.rows[static_cast<size_t>(rowIdx)];
                    PhaseState ps = PhaseState::None;
                    if (relX >= lay.colTrackW && !rowListenerOutdated(row)) {
                        const bool longClick = rowLongOpen(row) || (row.longOn && !row.phaseFix && !rowIsVar(row, ps));
                        if (longClick && !model_.bypass) {
                            if (cachedSnap_.busy || pendingFixTrack_ != 0) break;  // still measuring
                            pendingFixTrack_ = row.trackId;
                            pendingFixOn_ = !row.longOn;
                            pendingIsLong_ = true;
                            pendingFixUntil_ = std::chrono::steady_clock::now() + std::chrono::seconds(15);
                            remote_.requestLongLatency(row.trackId, row.longOn ? 0 : row.longLat, model_.mode, model_.bypass);
                            break;
                        }
                        if (longClick) break;
                        const bool canFix = row.phaseFix || (rowIsVar(row, ps) && !rowIsMain(row));
                        if (canFix && !model_.bypass) {
                            if (cachedSnap_.busy || pendingFixTrack_ != 0) break;  // still measuring
                            pendingFixTrack_ = row.trackId;
                            pendingFixOn_ = !row.phaseFix;
                            pendingIsLong_ = false;
                            pendingFixUntil_ = std::chrono::steady_clock::now() + std::chrono::seconds(15);
                            remote_.requestPhaseFix(row.trackId, pendingFixOn_, model_.mode, model_.bypass);
                            break;
                        }
                        if (rowIsVar(row, ps) || row.approxNull) break;  // the LOG explains the badge
                    }
                    remote_.requestSelectTrack(cachedSnap_.rows[static_cast<size_t>(rowIdx)].trackId);
                }
            }
            break;
        }
        default: break;
    }

    syncMeterTarget();
    dirty_ = true;
    return true;
}

bool MasterUiController::onMouseMove(float x, float y) {
    if (draggingScrollbar_) return onMouseDrag(x, y);
    const float s = uiScale();
    const float lx = x / s;
    const float ly = y / s;
    const Layout lay = computeLayout();
    const WidgetId w = hitTest(lx, ly, lay);
    int nextRow = -1;
    if (w == kTableArea && model_.showTracks) {
        const float relY = ly - (lay.table.y + 16.0f);
        const float relX = lx - lay.table.x;
        if (relY >= 0.0f && relX >= 0.0f && relX < (lay.table.w - kScrollbarW)) {
            const int idx = scrollOffset_ + static_cast<int>(relY / 16.0f);
            if (idx >= 0 && idx < static_cast<int>(cachedSnap_.rows.size())) nextRow = idx;
        }
    }
    if (w != hoveredWidget_ || nextRow != hoveredRow_) {
        hoveredWidget_ = w;
        hoveredRow_ = nextRow;
        dirty_ = true;
        return true;
    }
    return false;
}

bool MasterUiController::onMouseDrag(float /*x*/, float y) {
    if (!draggingScrollbar_) return false;
    const float s = uiScale();
    const Layout lay = computeLayout();
    const int before = scrollOffset_;
    setScrollFromTrackY(lay, y / s);
    return scrollOffset_ != before;
}

bool MasterUiController::onMouseUp(float x, float y) {
    if (!draggingScrollbar_) return false;
    draggingScrollbar_ = false;
    const float s = uiScale();
    const Layout lay = computeLayout();
    hoveredWidget_ = hitTest(x / s, y / s, lay);
    syncMeterTarget();
    dirty_ = true;
    return true;
}

bool MasterUiController::onMouseLeave() {
    if (draggingScrollbar_) return false;
    if (hoveredWidget_ != kNone || hoveredRow_ != -1) {
        hoveredWidget_ = kNone;
        hoveredRow_ = -1;
        dirty_ = true;
        return true;
    }
    return false;
}

bool MasterUiController::onMouseWheel(float deltaRows) {
    if (!model_.showTracks) return false;
    const Layout lay = computeLayout();
    const int maxScroll = std::max(0, static_cast<int>(cachedSnap_.rows.size()) - lay.visibleRows);
    if (maxScroll == 0 || deltaRows == 0.0f) return false;
    if ((wheelAccum_ > 0.0f && deltaRows < 0.0f) || (wheelAccum_ < 0.0f && deltaRows > 0.0f)) {
        wheelAccum_ = 0.0f;
    }
    wheelAccum_ += deltaRows;
    const int rows = static_cast<int>(std::trunc(wheelAccum_));
    if (rows == 0) return false;
    wheelAccum_ -= static_cast<float>(rows);
    // Positive delta = scroll up (smaller index), negative delta = scroll down (larger index).
    const int next = std::clamp(scrollOffset_ - rows, 0, maxScroll);
    if (next != scrollOffset_) {
        scrollOffset_ = next;
        dirty_ = true;
        return true;
    }
    return false;
}

void MasterUiController::drawButton(IDrawContext& ctx, Rect r, const std::string& label,
                                    bool active, bool isCrimsonHover, bool hovered,
                                    bool orangeActive, bool flashActive, float fontSize) const {
    UiColor fill = kColBtnOff;
    UiColor border = kColNavyBorder;
    UiColor text = kColTextDim;

    if (flashActive) {
        fill = kColTextWhite;
        text = kColBgInset;
    } else if (isCrimsonHover && hovered) {
        fill = kColCrimsonFill;
        border = kColCrimson;
        text = kColCrimson;
    } else if (orangeActive) {
        fill = kColOrange;
        border = kColOrange;
        text = kColBgInset;
    } else if (active) {
        fill = kColBtnActive;
        text = kColTextWhite;
    } else if (hovered) {
        text = kColTextWhite;
    }

    ctx.fillRect(r.x, r.y, r.w, r.h, fill);
    ctx.strokeRect(r.x + 0.5f, r.y + 0.5f, r.w - 1.0f, r.h - 1.0f, border, 1.0f);
    ctx.drawText(label, r.x + 2.0f, r.y, r.w - 4.0f, r.h, fontSize, active || orangeActive, text, TextAlign::Center);
}

void MasterUiController::drawCollapseToggle(IDrawContext& ctx, Rect r, const std::string& title,
                                            bool expanded, bool hovered, bool leftAligned, float fontSize) const {
    const UiColor fill = expanded ? (leftAligned ? kColHdrBg : kColBtnActive) : kColBtnOff;
    const UiColor textCol = (expanded || hovered) ? kColTextWhite : kColTextDim;
    const UiColor triCol = hovered ? kColTextWhite : (expanded ? kColBlue : kColTextDim);

    ctx.fillRect(r.x, r.y, r.w, r.h, fill);
    ctx.strokeRect(r.x + 0.5f, r.y + 0.5f, r.w - 1.0f, r.h - 1.0f, kColNavyBorder, 1.0f);

    const float titleW = ctx.measureTextWidth(title, fontSize, expanded);
    constexpr float triW = 4.8f;
    constexpr float triHalfH = 3.0f;
    constexpr float gap = 4.0f;
    const float totalW = triW + gap + titleW;
    const float startX = leftAligned ? (r.x + 6.0f) : (r.x + std::max(3.0f, (r.w - totalW) * 0.5f));
    const float cy = r.y + r.h * 0.5f;

    if (!expanded) {
        // Collapsed: small forward triangle + title
        const UiPoint tri[3] = {
            {startX, cy - triHalfH},
            {startX + triW, cy},
            {startX, cy + triHalfH}
        };
        ctx.fillPolygon(tri, 3, triCol);
        ctx.drawText(title, startX + triW + gap, r.y, std::max(4.f, r.x + r.w - (startX + triW + gap) - 2.f),
                     r.h, fontSize, false, textCol, TextAlign::Left);
    } else {
        // Expanded: title + backwards triangle
        ctx.drawText(title, startX, r.y, titleW + 2.f, r.h, fontSize, true, textCol, TextAlign::Left);
        const float tx = startX + titleW + gap;
        const UiPoint tri[3] = {
            {tx + triW, cy - triHalfH},
            {tx, cy},
            {tx + triW, cy + triHalfH}
        };
        ctx.fillPolygon(tri, 3, triCol);
    }
}

void MasterUiController::drawCheckbox(IDrawContext& ctx, Rect r, const std::string& label,
                                      bool checked, bool known, UiColor accentCol, UiColor fillOnCol, float fontSize) const {
    ctx.fillRect(r.x, r.y, r.w, r.h, checked ? fillOnCol : kColBtnOff);
    ctx.strokeRect(r.x + 0.5f, r.y + 0.5f, r.w - 1.0f, r.h - 1.0f, accentCol, 1.0f);
    const std::string text = (checked ? "✓ " : (known ? "[ ] " : "[?] ")) + label;
    ctx.drawText(text, r.x + 2.0f, r.y, r.w - 4.0f, r.h, fontSize, checked,
                 checked ? accentCol : kColTextDim, TextAlign::Center);
}

void MasterUiController::drawSpectrum(IDrawContext& ctx, const Layout& lay) const {
    const float bx = lay.specBox.x;
    const float by = lay.specBox.y;
    const float bw = lay.specBox.w;
    const float bh = lay.specBox.h;

    const float plotX = bx + 24.0f;
    const float plotY = by + 5.0f;
    const float plotW = std::max(32.0f, bw - 28.0f);
    const float plotH = std::max(24.0f, bh - 19.0f);

    ctx.fillRect(bx, by, bw, bh, kColBgInset);

    constexpr int dbs[] = {12, 0, -20, -40, -60, -80};
    constexpr float span = SpectrumDiffAnalyzer::kDbCeil - SpectrumDiffAnalyzer::kDbFloor;
    for (int db : dbs) {
        const float gy = std::round(plotY + ((SpectrumDiffAnalyzer::kDbCeil - static_cast<float>(db)) / span) * plotH) + 0.5f;
        const UiColor lineCol = (db == 0) ? UiColor{0.22f, 0.24f, 0.30f, 1.0f} : kColGridLine;
        ctx.drawLine(plotX, gy, plotX + plotW, gy, lineCol, 1.0f);
        const std::string lbl = (db > 0) ? ("+" + std::to_string(db)) : std::to_string(db);
        ctx.drawText(lbl, bx, gy - 5.0f, 21.0f, 10.0f, 6.5f, false,
                     (db == 0) ? kColTextWhite : kColTextDim, TextAlign::Right);
    }

    struct FTick { double f; const char* lbl; };
    constexpr FTick ticks[] = {
        {20.0, "0Hz"}, {100.0, "100"}, {500.0, "500"}, {1000.0, "1k"}, {5000.0, "5k"}, {20000.0, "20k"}
    };
    for (int fi = 0; fi < 6; ++fi) {
        const float fx = std::round(freqToPlotX(ticks[fi].f, plotX, plotW)) + 0.5f;
        if (fi > 0 && fi < 5) {
            ctx.drawLine(fx, plotY, fx, plotY + plotH, kColGridLine, 1.0f);
        }
        const float lw = ctx.measureTextWidth(ticks[fi].lbl, 6.8f, false);
        float tx = fx - lw * 0.5f;
        if (fi == 0) tx = plotX;
        if (fi == 5) tx = plotX + plotW - lw;
        ctx.drawText(ticks[fi].lbl, tx, plotY + plotH + 1.0f, lw + 4.0f, 11.0f, 6.8f, false, kColTextDim, TextAlign::Left);
    }

    auto drawTrace = [&](const std::vector<float>& arr, UiColor col, float fillAlpha) {
        const int colW = static_cast<int>(plotW);
        if (static_cast<int>(arr.size()) != colW || colW < 2) return;
        const float yMin = plotY + 0.5f;
        const float yMax = plotY + plotH - 0.5f;

        std::vector<UiPoint> poly;
        poly.reserve(static_cast<size_t>(colW) + 2);
        poly.push_back({plotX, plotY + plotH});
        for (int i = 0; i < colW; ++i) {
            const float x = plotX + static_cast<float>(i);
            const float y = clampF(plotY + ((SpectrumDiffAnalyzer::kDbCeil - arr[static_cast<size_t>(i)]) / span) * plotH, yMin, yMax);
            poly.push_back({x, y});
        }
        poly.push_back({plotX + plotW - 1.0f, plotY + plotH});

        if (fillAlpha > 0.0f) {
            UiColor fcol = col;
            fcol.a = fillAlpha;
            ctx.fillPolygon(poly.data(), poly.size(), fcol);
        }
        ctx.strokePolyline(poly.data() + 1, static_cast<size_t>(colW), col, 1.25f);
    };

    if (model_.showOrig) drawTrace(fft_.dispOrig(), {0.925f, 0.937f, 0.957f, 0.92f}, 0.06f);
    if (model_.showFixed) drawTrace(fft_.dispFixed(), {0.231f, 0.510f, 0.965f, 0.95f}, 0.10f);
    if (model_.showDiffTrace) drawTrace(fft_.dispDiff(), {0.922f, 0.478f, 0.141f, 0.98f}, 0.22f);

    ctx.strokeRect(plotX + 0.5f, plotY + 0.5f, plotW - 1.0f, plotH - 1.0f, kColNavyBorder, 1.0f);

    // Live calibrated level readout (FIXED / DIFF / ORIG) in bottom-left inside the FFT frame
    char meterBuf[48];
    const float valDb = (model_.meterMode == 1) ? diffMeters_.truePeakDb
                      : (model_.meterMode == 2) ? diffMeters_.lufs
                                                : diffMeters_.rmsDb;
    const char* unit = (model_.meterMode == 1) ? "dBTP"
                     : (model_.meterMode == 2) ? "LUFS"
                                               : "dB";
    const char* srcLbl = (meterTarget_ == MasterSpectrumRing::MeterTarget::Diff) ? "DIFF"
                       : (meterTarget_ == MasterSpectrumRing::MeterTarget::Orig) ? "ORIG"
                                                                                 : "FIXED";
    const UiColor srcCol = (meterTarget_ == MasterSpectrumRing::MeterTarget::Diff) ? kColOrange
                         : (meterTarget_ == MasterSpectrumRing::MeterTarget::Orig) ? kColTextWhite
                                                                                   : kColBlue;
    if (valDb <= -115.0f) {
        std::snprintf(meterBuf, sizeof(meterBuf), "%s -inf %s", srcLbl, unit);
    } else {
        std::snprintf(meterBuf, sizeof(meterBuf), "%s %+.1f %s", srcLbl, valDb, unit);
    }
    const float pillW = std::min(plotW - 4.0f, ctx.measureTextWidth(meterBuf, 6.5f, false) + 6.0f);
    const float pillX = plotX + 2.0f;
    const float pillY = plotY + plotH - 12.5f;
    ctx.fillRect(pillX, pillY, pillW, 10.5f, {kColBgInset.r, kColBgInset.g, kColBgInset.b, 0.86f});
    ctx.strokeRect(pillX + 0.5f, pillY + 0.5f, pillW - 1.0f, 9.5f, {srcCol.r, srcCol.g, srcCol.b, 0.60f}, 1.0f);
    ctx.drawText(meterBuf, pillX + 3.0f, pillY, std::max(10.0f, pillW - 4.0f), 10.5f,
                 6.5f, false, srcCol, TextAlign::Left);
}

void MasterUiController::paint(IDrawContext& ctx) {
    const Layout lay = computeLayout();

    // 1. Main panel
    ctx.fillRect(lay.mainPanel.x, lay.mainPanel.y, lay.mainPanel.w, lay.mainPanel.h, kColBgPanel);
    ctx.strokeRect(0.5f, 0.5f, lay.mainPanel.w - 1.0f, lay.mainPanel.h - 1.0f, kColNavyBorder, 1.0f);

    // Core header: brand + collapsible CHANNELS / DIFF toggles + NULL live diff + BYPASS
    ctx.drawText("PDCFIX", 12.f, 6.f, 46.f, 16.f, 9.5f, true, kColTextWhite, TextAlign::Left);
    drawCollapseToggle(ctx, lay.toggleTracks, "CHANNELS", model_.showTracks,
                       hoveredWidget_ == kBtnToggleTracks, false, 6.6f);
    drawCollapseToggle(ctx, lay.showDiff, "DIFF", model_.showDiff != 0,
                       hoveredWidget_ == kBtnShowDiff, false, 6.6f);

    drawButton(ctx, lay.nullBtn, "NULL", liveNull_, false, hoveredWidget_ == kBtnNull, false, false, 7.0f);
    drawButton(ctx, lay.bypass, "BYPASS", false, false, hoveredWidget_ == kBtnBypass, model_.bypass != 0, false, 6.9f);

    ctx.drawText("DELAY MODES", 12.f, 23.f, 264.f, 9.f, 6.8f, false, kColTextDim, TextAlign::Center);

    drawButton(ctx, kRcPlayhead, "MIN LATENCY", model_.mode == 0, false, hoveredWidget_ == kBtnPlayhead, false, false, 8.0f);
    drawButton(ctx, kRcSnapBar, "MAX LATENCY", model_.mode == 1, false, hoveredWidget_ == kBtnSnapBar, false, false, 8.0f);
    drawButton(ctx, kRcAutoAdd, "AUTO ADD LISTENERS", false, false, hoveredWidget_ == kBtnAutoAdd, false, flashWidget_ == kBtnAutoAdd, 7.4f);
    drawButton(ctx, kRcPreFx, "ADD PRE-FX LISTENERS", model_.includeStart != 0, false, hoveredWidget_ == kBtnAddPreFx, false, false, 7.2f);
    drawButton(ctx, kRcPingAll, "PING ALL LISTENERS", false, false, hoveredWidget_ == kBtnPingAll, false, flashWidget_ == kBtnPingAll, 7.4f);
    drawButton(ctx, kRcScan, "SCAN", false, false, hoveredWidget_ == kBtnScan, false, flashWidget_ == kBtnScan, 7.6f);
    drawButton(ctx, kRcRemoveAll, "REMOVE ALL LISTENERS", false, true, hoveredWidget_ == kBtnRemoveAll, false, flashWidget_ == kBtnRemoveAll, 7.2f);
    drawButton(ctx, kRcStop, "STOP", false, true, hoveredWidget_ == kBtnStop, false, flashWidget_ == kBtnStop, 7.6f);

    // Collapsible Log / Status section
    drawCollapseToggle(ctx, lay.logHeader, "LOG", model_.showLog, hoveredWidget_ == kBtnToggleLog, true, 6.9f);
    const bool readsSet = readSetKnown() && cachedSnap_.readSet == 1;
    drawCheckbox(ctx, lay.readSet, "READ .ALS", readsSet, readSetKnown(),
                 readSetKnown() && (readsSet || hoveredWidget_ == kChkReadSet) ? kColBlue : kColNavyBorder, kColBlueFill, 6.4f);
    char statsBuf[128];
    char bufNotice[64];
    int minBuf = kMinBufferSize;
    int recBuf = kRecBufferSize;
    recommendedBufferSizes(sampleRate_, minBuf, recBuf);
    const bool lowBuffer = (bufferSize_ > 0 && bufferSize_ < minBuf);
    if (lowBuffer) {
        std::snprintf(bufNotice, sizeof(bufNotice), "LOW BUF %d smp! Use %d-%d+", bufferSize_, minBuf, recBuf);
    } else if (bufferSize_ >= minBuf) {
        std::snprintf(bufNotice, sizeof(bufNotice), "Buf: %d smp (%d+ OK)", bufferSize_, minBuf);
    } else {
        std::snprintf(bufNotice, sizeof(bufNotice), "Use %d-%d+ smp buffer", minBuf, recBuf);
    }

    std::string statusLine = cachedSnap_.status;
    UiColor statusCol = cachedSnap_.connected ? kColTextDim : kColOrange;
    UiColor statsCol = cachedSnap_.connected ? kColBlue : kColOrange;

    if (liveNull_) {
        auto& hub = PdcHub::instance();
        int maxU = 0;
        const int fixedCh = hub.liveNullStats(maxU);
        const float rmsDb = hub.liveNullRmsDb();
        if (fixedCh == 0) {
            statusLine = "Null monitor active (0 smp unreported - run PING ALL)";
            std::snprintf(statsBuf, sizeof(statsBuf), "Null: -inf dB  (0 active channels)");
        } else {
            statusLine = "Null monitor active (live timing difference)";
            if (rmsDb <= -115.0f) {
                std::snprintf(statsBuf, sizeof(statsBuf), "Fixed: %d ch (max %d smp)  Diff: -inf dB", fixedCh, maxU);
            } else {
                std::snprintf(statsBuf, sizeof(statsBuf), "Fixed: %d ch (max %d smp)  Diff: %.1f dB", fixedCh, maxU, rmsDb);
            }
        }
        statusCol = kColTextDim;
        statsCol = kColBlue;
    } else {
        if (lowBuffer && cachedSnap_.connected && !cachedSnap_.busy) {
            char lowMsg[128];
            std::snprintf(lowMsg, sizeof(lowMsg),
                          "Low buffer (%d smp): use >= %d smp (%d rec.)", bufferSize_, minBuf, recBuf);
            statusLine = lowMsg;
            statusCol = kColOrange;
        } else if (!cachedSnap_.busy) {
            auto rowVarInfo = [&](const TrackLatencyRow& r, bool hovered, int& outDisp, int& outMask, int& outLo,
                                  int& outHi) {
                PhaseState ps = PhaseState::None;
                if (!rowIsVar(r, ps)) return false;
                if (ps == PhaseState::Active && !hovered) return false;  // solved: nothing to report
                const auto& sl = PdcHub::instance().channel(r.channel);
                outDisp = sl.pingDispersion.load(std::memory_order_relaxed);
                outMask = sl.pingVarBands.load(std::memory_order_relaxed);
                outLo = sl.pingVarLoHz.load(std::memory_order_relaxed);
                outHi = sl.pingVarHiHz.load(std::memory_order_relaxed);
                return true;
            };
            bool fixedHover = false;
            int varCount = 0, firstIdx = -1, disp = 0, mask = 0, loHz = 0, hiHz = 0;
            for (int idx = 0; idx < static_cast<int>(cachedSnap_.rows.size()); ++idx) {
                int d = 0, m = 0, l = 0, h = 0;
                if (rowVarInfo(cachedSnap_.rows[static_cast<size_t>(idx)], idx == hoveredRow_, d, m, l, h)) {
                    ++varCount;
                    if (firstIdx < 0 || idx == hoveredRow_) {
                        firstIdx = idx;
                        disp = d;
                        mask = m;
                        loHz = l;
                        hiHz = h;
                    }
                }
            }
            const TrackLatencyRow* hov = (hoveredRow_ >= 0 && hoveredRow_ < static_cast<int>(cachedSnap_.rows.size()))
                                             ? &cachedSnap_.rows[static_cast<size_t>(hoveredRow_)] : nullptr;
            PhaseState hovState = PhaseState::None;
            const bool hovVar = hov && rowIsVar(*hov, hovState);
            if (hov && !rowListenerOutdated(*hov) && (rowLongOpen(*hov) || (hov->longOn && !hovVar && !hov->phaseFix))) {
                if (hov->longOn) {
                    statusLine = hov->name + ": " + formatLat(hov->longLat, sampleRate_) + " of hidden latency fixed, as you confirmed. Click LONG to undo.";
                    statusCol = kColBlue;
                } else {
                    statusLine = hov->name + ": " + formatLat(hov->longLat, sampleRate_) + " later than Live knows. Is it a slow plug-in, like a linear-phase EQ? Click LONG to fix it. If it is an echo or a reverb, leave it.";
                    statusCol = kColOrange;
                }
            } else if (hov && !hovVar && !rowListenerOutdated(*hov) && (hov->phaseFix || hov->approxNull)) {
                if (hov->phaseFix) {
                    statusLine = hov->name + ": Phase Fix is on, but all frequencies are already aligned. Click FIX to switch it off.";
                } else {
                    statusLine = hov->name + ": timing is fixed. ~ = NULL / DIFF can't show it exactly (hidden latency in a rack, a reverb / delay return, or a group with effects).";
                }
                statusCol = kColTextDim;
            } else if (varCount > 0 && (cachedSnap_.connected || hoveredRow_ == firstIdx)) {
                if (varCount == 1 || hoveredRow_ == firstIdx) {
                    const auto& vr = cachedSnap_.rows[static_cast<size_t>(firstIdx)];
                    PhaseState ps = PhaseState::None;
                    rowIsVar(vr, ps);
                    const int pd = PdcHub::instance().channel(vr.channel).phaseDelay.load(std::memory_order_relaxed);
                    const std::string cost = "(+" + formatLat(pd, sampleRate_) + ")";
                    if (ps == PhaseState::Active) {
                        statusLine = vr.name + ": all frequencies aligned " + cost + ". Click FIX to undo.";
                    } else {
                        statusLine = vr.name + ": bulk fixed; " + formatVarBandRange(loHz, hiHz, mask) + " +" +
                                     std::to_string(disp) + " smp";
                        if (ps == PhaseState::Available && rowIsMain(vr)) statusLine += ". Fine on the Main: every track gets the same";
                        else if (ps == PhaseState::Available) statusLine += ". Click VAR to align it " + cost;
                        if (ps == PhaseState::Unusable) statusLine += ". Too long or distorted to align fully";
                        if (ps == PhaseState::Moving) statusLine += ". Keeps moving (modulation): can't align fully";
                    }
                    fixedHover = ps == PhaseState::Active;
                } else {
                    statusLine = std::to_string(varCount) + " VAR tracks: freq-dep phase (hover row)";
                }
                statusCol = fixedHover ? kColBlue : kColOrange;
            }
        }
        std::snprintf(statsBuf, sizeof(statsBuf), "On: %d (%dP)  Miss: %d  Max: %s",
                      cachedSnap_.onCount, cachedSnap_.pingCount, cachedSnap_.missCount,
                      formatLat(cachedSnap_.maxLat, sampleRate_).c_str());
    }

    if (hoveredWidget_ == kBtnPlayhead) {
        statusLine = "MIN LATENCY: Aligns PDC & sidechains with 0 extra bar delay. Synced duckers may drift after latency.";
        statusCol = kColBlue;
    } else if (hoveredWidget_ == kBtnSnapBar) {
        statusLine = "MAX LATENCY: Aligns PDC & sidechains + rounds synced duckers to 1 whole bar so LFOs snap to grid.";
        statusCol = kColBlue;
    }

    const bool readSetHover = hoveredWidget_ == kChkReadSet;
    if (readSetHover) {
        if (!cachedSnap_.connected) {
            statusLine = "READ .ALS: may PDCFIX read your saved set? You can choose once the PDCFixer Remote Script is running: only the script reads it.";
        } else if (!readSetKnown()) {
            statusLine = "READ .ALS: the installed Remote Script is older and can't switch this off. Run the installer.";
        } else if (readsSet) {
            statusLine = "READ .ALS is on: your saved set is read on this computer only, never changed or sent, for what Live hides from scripts: sidechain sources, automation, Track Delays, sends. Click to turn it off.";
        } else {
            statusLine = "READ .ALS is off: your saved set is never opened. PING ALL finds hidden sidechains without it, but NULL / DIFF don't know Track Delays. Click to turn it on.";
        }
        statusCol = kColBlue;
    }

    const float noticeX = lay.logHeader.x + 30.f;
    const float noticeW = lay.logHeader.w - 35.f;
    if (!model_.showLog) {
        const std::string line = readSetHover ? (!cachedSnap_.connected ? "Remote Script isn't running"
                                                 : !readSetKnown() ? "Older Remote Script: run the installer"
                                                 : readsSet      ? "Saved set: read here only, never sent"
                                                                 : "Your saved set is never opened")
                                              : std::string(lowBuffer ? bufNotice : statsBuf);
        const bool warnBuf = lowBuffer && !readSetHover;
        const float size = ctx.measureTextWidth(line, 6.8f, warnBuf) <= noticeW ? 6.8f : 6.2f;
        ctx.drawText(line, noticeX, lay.logHeader.y, noticeW, lay.logHeader.h, warnBuf ? 6.4f : size, warnBuf,
                     warnBuf ? kColOrange : (readSetHover ? kColBlue : statsCol), TextAlign::Right);
    } else {
        ctx.drawText(bufNotice, noticeX, lay.logHeader.y, noticeW, lay.logHeader.h,
                     6.4f, lowBuffer, lowBuffer ? kColOrange : kColTextDim, TextAlign::Right);
        ctx.fillRect(lay.statusBox.x, lay.statusBox.y, lay.statusBox.w, lay.statusBox.h, kColBgInset);
        ctx.strokeRect(lay.statusBox.x + 0.5f, lay.statusBox.y + 0.5f, lay.statusBox.w - 1.0f, lay.statusBox.h - 1.0f, kColNavyBorder, 1.0f);

        const float textX = lay.statusBox.x + 5.f;
        const float textW = std::max(40.f, lay.statusBox.w - 10.f);
        const float wrapW = std::max(36.f, textW - 2.f);
        const float boxH = lay.statusBox.h;

        float fontSize = 7.0f;
        float lineH = 12.0f;
        auto statusLines = wrapLogText(ctx, statusLine, wrapW, fontSize);
        if (statusLines.size() > 1 || (static_cast<float>(statusLines.size() + 1) * lineH + 2.0f > boxH)) {
            fontSize = 6.2f;
            lineH = 8.1f;
            statusLines = wrapLogText(ctx, statusLine, wrapW, fontSize);
            const int availLines = std::max(2, static_cast<int>((boxH - 1.5f) / lineH));
            if (static_cast<int>(statusLines.size()) > availLines) {
                fontSize = 5.5f;
                lineH = 7.4f;
                statusLines = wrapLogText(ctx, statusLine, wrapW, fontSize);
            }
        }
        const int maxLines = std::max(1, static_cast<int>((boxH - 1.5f) / lineH));
        const int drawStatus = std::min(static_cast<int>(statusLines.size()), maxLines);
        float cy = lay.statusBox.y + 1.0f;
        for (int li = 0; li < drawStatus; ++li) {
            ctx.drawText(statusLines[static_cast<size_t>(li)], textX, cy, textW, lineH,
                         fontSize, false, statusCol, TextAlign::Left);
            cy += lineH;
        }
        if (drawStatus < maxLines) {
            ctx.drawText(statsBuf, textX, cy, textW, lineH, fontSize, false, statsCol, TextAlign::Left);
        }
    }

    // Bottom attribution, version (orange when the Remote Script or any listener is on another version)
    // and vendor tag
    ctx.drawText("fixed by HL", 12.f, lay.h - 11.5f, 140.f, 10.f, 6.2f, false, kColTextDim, TextAlign::Left);
    {
        bool warn = false;
        const std::string ver = versionLabel(warn);
        const float vx = 12.f + ctx.measureTextWidth("fixed by HL", 6.2f, false) + 6.f;
        const float vw = warn ? std::max(40.f, static_cast<float>(lay.w) - vx - 12.f) : std::max(40.f, 228.f - vx);
        ctx.drawText(ver, vx, lay.h - 11.5f, vw, 10.f, 6.2f, false, warn ? kColOrange : kColTextDim, TextAlign::Left);
        if (!warn) {
            ctx.drawText("HL-Plugins", 180.f, lay.h - 11.5f, 96.f, 10.f, 6.2f, false, kColTextDim, TextAlign::Right);
        }
    }

    // 2. Collapsible Channel Names / Latency sidebar with draggable scrollbar
    if (model_.showTracks) {
        const float dataW = lay.table.w - kScrollbarW;
        ctx.fillRect(lay.table.x, lay.table.y, lay.table.w, lay.table.h, kColBgInset);
        ctx.fillRect(lay.table.x, lay.table.y, dataW, 16.f, kColHdrBg);
        ctx.drawText("Track",   lay.table.x + 4.f,                          lay.table.y, lay.colTrackW - 4.f, 16.f, 7.4f, false, kColTextDim, TextAlign::Left);
        ctx.drawText("Type",    lay.table.x + lay.colTrackW,                lay.table.y, lay.colTypeW,        16.f, 7.4f, false, kColTextDim, TextAlign::Left);
        ctx.drawText("Latency", lay.table.x + lay.colTrackW + lay.colTypeW, lay.table.y, lay.colLatW - 2.f,   16.f, 7.4f, false, kColTextDim, TextAlign::Left);

        const int totalRows = static_cast<int>(cachedSnap_.rows.size());
        for (int r = 0; r < lay.visibleRows; ++r) {
            const int dataIdx = scrollOffset_ + r;
            if (dataIdx >= totalRows) break;
            const auto& row = cachedSnap_.rows[static_cast<size_t>(dataIdx)];
            const float ry = lay.table.y + 16.0f + static_cast<float>(r) * 16.0f;

            UiColor rBg = kColBgInset;
            UiColor rFg = kColTextDim;
            if (row.type == "PING") {
                rBg = kColRowPing;
                rFg = kColTextWhite;
            } else if (row.type == "LOM") {
                rBg = kColRowLom;
                rFg = kColRowLomText;
            }
            ctx.fillRect(lay.table.x, ry, dataW, 16.f, rBg);
            ctx.drawLine(lay.table.x, ry + 15.5f, lay.table.x + dataW, ry + 15.5f, kColGridLine, 1.0f);
            ctx.drawText(row.name,                            lay.table.x + 4.f,                          ry, lay.colTrackW - 4.f, 16.f, 7.3f, false, rFg, TextAlign::Left);
            const bool oldListener = rowListenerOutdated(row);  // AUTO ADD LISTENERS upgrades them
            PhaseState phase = PhaseState::None;
            const bool longOpen = !oldListener && rowLongOpen(row);
            const bool isVar = !oldListener && !longOpen && rowIsVar(row, phase);
            const bool phaseFixed = isVar && phase == PhaseState::Active;
            const bool varLatency = isVar && !phaseFixed;
            const bool approx = !oldListener && !longOpen && !varLatency && row.approxNull;
            const bool longFixed = !oldListener && !isVar && !row.phaseFix && row.longLat > 0 && row.longOn;
            const bool fixIdle = !oldListener && !longOpen && !isVar && row.phaseFix;  // on, with nothing to correct
            const std::string typeText = (pendingFixTrack_ != 0 && row.trackId == pendingFixTrack_) ? std::string("...")
                                       : oldListener ? std::string("OLD")
                                       : longOpen    ? std::string("LONG")
                                       : (varLatency ? std::string("VAR")
                                                     : ((phaseFixed || fixIdle ? std::string("FIX") : longFixed ? std::string("LONG") : row.type) + (approx ? "~" : "")));
            ctx.drawText(typeText, lay.table.x + lay.colTrackW, ry, lay.colTypeW, 16.f, 7.3f,
                         false, (oldListener || longOpen || varLatency) ? kColOrange
                                : (phaseFixed || longFixed ? kColBlue : (fixIdle ? kColTextDim : (approx ? kColOrange : rFg))), TextAlign::Left);
            ctx.drawText(formatLat(row.samples, sampleRate_), lay.table.x + lay.colTrackW + lay.colTypeW, ry, lay.colLatW - 2.f,   16.f, 7.3f, false, rFg, TextAlign::Left);
        }

        // Interactive scrollbar track + thumb
        ctx.fillRect(lay.scrollbar.x, lay.scrollbar.y, lay.scrollbar.w, lay.scrollbar.h, kColHdrBg);
        ctx.drawLine(lay.scrollbar.x + 0.5f, lay.scrollbar.y, lay.scrollbar.x + 0.5f, lay.scrollbar.y + lay.scrollbar.h, kColGridLine, 1.0f);
        float thumbY = 0.f, thumbH = 0.f;
        if (scrollbarThumb(lay, thumbY, thumbH)) {
            const UiColor thumbCol = draggingScrollbar_ ? kColTextWhite
                                   : (hoveredWidget_ == kScrollbar ? kColBlue : kColNavyBorder);
            ctx.fillRect(lay.scrollbar.x + 2.f, thumbY, lay.scrollbar.w - 4.f, thumbH, thumbCol);
        }
        ctx.strokeRect(lay.table.x + 0.5f, lay.table.y + 0.5f, lay.table.w - 1.0f, lay.table.h - 1.0f, kColNavyBorder, 1.0f);
    }

    // 3. Expandable Spectrum Diff panel
    if (model_.showDiff) {
        ctx.fillRect(lay.diffPanel.x, lay.diffPanel.y, lay.diffPanel.w, lay.diffPanel.h, kColBgPanel);
        ctx.strokeRect(lay.diffPanel.x + 0.5f, 0.5f, lay.diffPanel.w - 1.0f, lay.diffPanel.h - 1.0f, kColNavyBorder, 1.0f);
        ctx.drawText("SPECTRUM  [ORIG / FIXED / DIFF]", lay.fftPlot.x, 4.f, lay.fftPlot.w, 14.f, 7.3f, false, kColTextDim, TextAlign::Center);
        drawSpectrum(ctx, lay);
        drawCheckbox(ctx, lay.chkOrig,  "ORIG",  model_.showOrig != 0,      true, kColTextWhite, kColWhiteFill);
        drawCheckbox(ctx, lay.chkFixed, "FIXED", model_.showFixed != 0,     true, kColBlue,      kColBlueFill);
        drawCheckbox(ctx, lay.chkDiff,  "DIFF",  model_.showDiffTrace != 0, true, kColOrange,    kColOrangeFill);
        ctx.drawText("METERING MODE", lay.meterTitle.x, lay.meterTitle.y, lay.meterTitle.w, lay.meterTitle.h,
                     6.2f, false, kColTextDim, TextAlign::Center);
        drawButton(ctx, lay.btnMeterRms,  "RMS",  model_.meterMode == 0, false, hoveredWidget_ == kBtnMeterRms,  false, false, 6.5f);
        drawButton(ctx, lay.btnMeterTp,   "TP",   model_.meterMode == 1, false, hoveredWidget_ == kBtnMeterTp,   false, false, 6.5f);
        drawButton(ctx, lay.btnMeterLufs, "LUFS", model_.meterMode == 2, false, hoveredWidget_ == kBtnMeterLufs, false, false, 6.5f);
    }

    // Subtle corner resize grip lines
    ctx.drawLine(lay.w - 9.f, lay.h - 2.f, lay.w - 2.f, lay.h - 9.f, kColNavyBorder, 1.0f);
    ctx.drawLine(lay.w - 5.f, lay.h - 2.f, lay.w - 2.f, lay.h - 5.f, kColNavyBorder, 1.0f);
}

} // namespace PdcFixer
