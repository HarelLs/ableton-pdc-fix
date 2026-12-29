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
constexpr MasterUiController::Rect kRcLogHeader    { 12.f, 120.f, 264.f, 13.f};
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
    remote_.setDesiredState(model_.mode, model_.bypass);
    remote_.start();
    remote_.requestScan(model_.mode, model_.bypass);
    dirty_ = true;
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
    const float prevScale = uiScale();
    model_ = m;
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
    if (model_.showLog) {
        lay.statusBox = {12.f, 133.f, 264.f, std::max(26.f, lay.h - 146.f)};
    } else {
        lay.statusBox = {0.f, 0.f, 0.f, 0.f};
    }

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
        const float specX = panel2X + 10.f;
        const float specW = std::max(150.f, panel2W - 20.f);
        const float chkY = lay.h - 23.f;
        const float chkW = std::floor((specW - 6.f) / 3.f);

        lay.mainPanel = {0.f, 0.f, panel2X + 2.f, lay.h};
        lay.diffPanel = {panel2X, 0.f, panel2W, lay.h};
        lay.table = {kTableX, 10.f, tableW, std::max(128.f, lay.h - 20.f)};
        lay.specBox = {specX, 20.f, specW, std::max(80.f, lay.h - 46.f)};
        lay.chkOrig = {specX, chkY, chkW, 15.f};
        lay.chkFixed = {specX + chkW + 3.f, chkY, chkW, 15.f};
        lay.chkDiff = {specX + (chkW + 3.f) * 2.f, chkY, specW - (chkW + 3.f) * 2.f, 15.f};
    } else if (!model_.showTracks && model_.showDiff) {
        const float panel2X = static_cast<float>(kControlsWidth);
        const float panel2W = std::max(170.f, lay.w - panel2X);
        const float specX = panel2X + 10.f;
        const float specW = std::max(150.f, panel2W - 20.f);
        const float chkY = lay.h - 23.f;
        const float chkW = std::floor((specW - 6.f) / 3.f);

        lay.mainPanel = {0.f, 0.f, panel2X + 2.f, lay.h};
        lay.diffPanel = {panel2X, 0.f, panel2W, lay.h};
        lay.specBox = {specX, 20.f, specW, std::max(80.f, lay.h - 46.f)};
        lay.chkOrig = {specX, chkY, chkW, 15.f};
        lay.chkFixed = {specX + chkW + 3.f, chkY, chkW, 15.f};
        lay.chkDiff = {specX + (chkW + 3.f) * 2.f, chkY, specW - (chkW + 3.f) * 2.f, 15.f};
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
        snap.rows.size() != cachedSnap_.rows.size()) {
        needsRepaint = true;
    } else {
        for (size_t i = 0; i < snap.rows.size(); ++i) {
            if (snap.rows[i].name != cachedSnap_.rows[i].name ||
                snap.rows[i].type != cachedSnap_.rows[i].type ||
                snap.rows[i].samples != cachedSnap_.rows[i].samples) {
                needsRepaint = true;
                break;
            }
        }
    }
    cachedSnap_ = snap;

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
        if (plotW != lastPlotW_) {
            lastPlotW_ = plotW;
            lastRingWp_ = MasterSpectrumRing::kForceRefresh; // re-analyse at the new width even while paused
        }
        double sr = sampleRate_;
        if (ring_->copyWindow(tmpFixed_.data(), tmpOrig_.data(), SpectrumDiffAnalyzer::kFftN, sr, lastRingWp_)) {
            sampleRate_ = sr;
            fft_.analyze(tmpOrig_.data(), tmpFixed_.data(), sampleRate_, plotW);
            needsRepaint = true;
        }
    }

    return needsRepaint;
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
                    remote_.requestSelectTrack(cachedSnap_.rows[static_cast<size_t>(rowIdx)].trackId);
                }
            }
            break;
        }
        default: break;
    }

    dirty_ = true;
    return true;
}

bool MasterUiController::onMouseMove(float x, float y) {
    if (draggingScrollbar_) return onMouseDrag(x, y);
    const float s = uiScale();
    const Layout lay = computeLayout();
    const WidgetId w = hitTest(x / s, y / s, lay);
    if (w != hoveredWidget_) {
        hoveredWidget_ = w;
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
    dirty_ = true;
    return true;
}

bool MasterUiController::onMouseLeave() {
    if (draggingScrollbar_) return false;
    if (hoveredWidget_ != kNone) {
        hoveredWidget_ = kNone;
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
                                      bool checked, UiColor accentCol, UiColor fillOnCol) const {
    ctx.fillRect(r.x, r.y, r.w, r.h, checked ? fillOnCol : kColBtnOff);
    ctx.strokeRect(r.x + 0.5f, r.y + 0.5f, r.w - 1.0f, r.h - 1.0f, accentCol, 1.0f);
    const std::string text = (checked ? "✓ " : "[ ] ") + label;
    ctx.drawText(text, r.x + 2.0f, r.y, r.w - 4.0f, r.h, 7.2f, checked,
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

    constexpr int dbs[] = {0, -20, -40, -60, -80};
    constexpr float span = SpectrumDiffAnalyzer::kDbCeil - SpectrumDiffAnalyzer::kDbFloor;
    for (int db : dbs) {
        const float gy = std::round(plotY + ((SpectrumDiffAnalyzer::kDbCeil - static_cast<float>(db)) / span) * plotH) + 0.5f;
        ctx.drawLine(plotX, gy, plotX + plotW, gy, kColGridLine, 1.0f);
        ctx.drawText(std::to_string(db), bx, gy - 5.0f, 21.0f, 10.0f, 6.8f, false, kColTextDim, TextAlign::Right);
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

    drawButton(ctx, kRcPlayhead, "LOCK TO PLAYHEAD", model_.mode == 0, false, hoveredWidget_ == kBtnPlayhead, false, false, 8.0f);
    drawButton(ctx, kRcSnapBar, "SNAP TO BAR", model_.mode == 1, false, hoveredWidget_ == kBtnSnapBar, false, false, 8.0f);
    drawButton(ctx, kRcAutoAdd, "AUTO ADD LISTENERS", false, false, hoveredWidget_ == kBtnAutoAdd, false, flashWidget_ == kBtnAutoAdd, 7.4f);
    drawButton(ctx, kRcPreFx, "ADD PRE-FX LISTENERS", model_.includeStart != 0, false, hoveredWidget_ == kBtnAddPreFx, false, false, 7.2f);
    drawButton(ctx, kRcPingAll, "PING ALL LISTENERS", false, false, hoveredWidget_ == kBtnPingAll, false, flashWidget_ == kBtnPingAll, 7.4f);
    drawButton(ctx, kRcScan, "SCAN", false, false, hoveredWidget_ == kBtnScan, false, flashWidget_ == kBtnScan, 7.6f);
    drawButton(ctx, kRcRemoveAll, "REMOVE ALL LISTENERS", false, true, hoveredWidget_ == kBtnRemoveAll, false, flashWidget_ == kBtnRemoveAll, 7.2f);
    drawButton(ctx, kRcStop, "STOP", false, true, hoveredWidget_ == kBtnStop, false, flashWidget_ == kBtnStop, 7.6f);

    // Collapsible Log / Status section
    drawCollapseToggle(ctx, lay.logHeader, "LOG", model_.showLog, hoveredWidget_ == kBtnToggleLog, true, 6.9f);
    char statsBuf[128];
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
        std::snprintf(statsBuf, sizeof(statsBuf), "On: %d (%dP)  Miss: %d  Max: %s",
                      cachedSnap_.onCount, cachedSnap_.pingCount, cachedSnap_.missCount,
                      formatLat(cachedSnap_.maxLat, sampleRate_).c_str());
    }

    if (!model_.showLog) {
        ctx.drawText(statsBuf, lay.logHeader.x + 56.f, lay.logHeader.y, lay.logHeader.w - 62.f, lay.logHeader.h,
                     6.8f, false, statsCol, TextAlign::Right);
    } else {
        ctx.fillRect(lay.statusBox.x, lay.statusBox.y, lay.statusBox.w, lay.statusBox.h, kColBgInset);
        ctx.strokeRect(lay.statusBox.x + 0.5f, lay.statusBox.y + 0.5f, lay.statusBox.w - 1.0f, lay.statusBox.h - 1.0f, kColNavyBorder, 1.0f);
        ctx.drawText(statusLine, lay.statusBox.x + 5.f, lay.statusBox.y + 1.f, lay.statusBox.w - 10.f, 12.f,
                     7.0f, false, statusCol, TextAlign::Left);
        ctx.drawText(statsBuf, lay.statusBox.x + 5.f, lay.statusBox.y + 13.f, lay.statusBox.w - 10.f, 12.f,
                     7.0f, false, statsCol, TextAlign::Left);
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
            bool varLatency = false;
            if (!oldListener && row.type == "PING" && row.channel >= 1 && row.channel <= PdcHub::kNumChannels) {
                const int conf = PdcHub::instance().channel(row.channel).pingConfidence.load(std::memory_order_relaxed);
                varLatency = (conf >= 0 && conf < 50);
            }
            const std::string typeText = oldListener ? std::string("OLD")
                                       : (varLatency ? std::string("VAR") : row.type);
            ctx.drawText(typeText, lay.table.x + lay.colTrackW, ry, lay.colTypeW, 16.f, 7.3f,
                         false, (oldListener || varLatency) ? kColOrange : rFg, TextAlign::Left);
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
        ctx.drawText("SPECTRUM  [ORIG / FIXED / DIFF]", lay.specBox.x, 4.f, lay.specBox.w, 14.f, 7.3f, false, kColTextDim, TextAlign::Center);
        drawSpectrum(ctx, lay);
        drawCheckbox(ctx, lay.chkOrig,  "ORIG",  model_.showOrig != 0,      kColTextWhite, kColWhiteFill);
        drawCheckbox(ctx, lay.chkFixed, "FIXED", model_.showFixed != 0,     kColBlue,      kColBlueFill);
        drawCheckbox(ctx, lay.chkDiff,  "DIFF",  model_.showDiffTrace != 0, kColOrange,    kColOrangeFill);
    }

    // Subtle corner resize grip lines
    ctx.drawLine(lay.w - 9.f, lay.h - 2.f, lay.w - 2.f, lay.h - 9.f, kColNavyBorder, 1.0f);
    ctx.drawLine(lay.w - 5.f, lay.h - 2.f, lay.w - 2.f, lay.h - 5.f, kColNavyBorder, 1.0f);
}

} // namespace PdcFixer
