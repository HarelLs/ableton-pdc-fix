#pragma once

#include "master/pdc_fft.h"
#include "core/pdc_ids.h"
#include "master/pdc_master_spectrum.h"
#include "master/pdc_remote_client.h"

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace PdcFixer {

struct UiColor {
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
    float a = 1.0f;
};

struct UiPoint {
    float x = 0.0f;
    float y = 0.0f;
};

enum class TextAlign {
    Left,
    Center,
    Right
};

// Minimal cross-platform 2D drawing interface implemented natively in Cocoa/CoreGraphics (macOS)
// and Win32 GDI+ (Windows), keeping 100% of layout and rendering logic shared with zero external UI deps.
class IDrawContext {
public:
    virtual ~IDrawContext() = default;
    virtual void fillRect(float x, float y, float w, float h, UiColor col) = 0;
    virtual void strokeRect(float x, float y, float w, float h, UiColor col, float width = 1.0f) = 0;
    virtual void drawLine(float x1, float y1, float x2, float y2, UiColor col, float width = 1.0f) = 0;
    virtual void fillPolygon(const UiPoint* pts, size_t count, UiColor col) = 0;
    virtual void strokePolyline(const UiPoint* pts, size_t count, UiColor col, float width = 1.25f) = 0;
    virtual void drawText(const std::string& text, float x, float y, float w, float h,
                          float fontSize, bool bold, UiColor col, TextAlign align) = 0;
    virtual float measureTextWidth(const std::string& text, float fontSize, bool bold) = 0;
};

struct MasterUiModel {
    int mode = 0;           // 0 = Min Latency, 1 = Max Latency
    int includeStart = 1;   // 0/1
    int bypass = 0;         // 0/1
    int showDiff = 0;       // 0/1 (expanded Diff panel)
    int showOrig = 1;       // 0/1
    int showFixed = 1;      // 0/1
    int showDiffTrace = 1;  // 0/1
    int meterMode = 0;      // 0 = RMS, 1 = True Peak, 2 = LUFS
    bool unitMs = false;
    bool showTracks = true; // collapsible Channels sidebar (UI-only)
    bool showLog = true;    // collapsible Log/Status box (UI-only)
};

// Platform-independent, dynamically resizable controller & renderer for the PDCFixer Control VST3 editor.
class MasterUiController {
public:
    struct Rect {
        float x, y, w, h;
        bool contains(float px, float py) const {
            return px >= x && px < x + w && py >= y && py < y + h;
        }
    };

    static constexpr int kControlsWidth = 288;
    static constexpr int kTracksDefaultW = 240;
    static constexpr int kTracksMinW = 212;
    static constexpr int kDiffDefaultW = 208;
    static constexpr int kDiffMinW = 180;
    static constexpr int kCollapsedWidth = kControlsWidth + kTracksDefaultW;                // 528
    static constexpr int kExpandedWidth = kControlsWidth + kTracksDefaultW + kDiffDefaultW; // 736
    static constexpr int kHeight = 172;
    static constexpr int kLogBodyHeight = 24;
    static constexpr int kMinLogCollapsedHeight = kHeight - kLogBodyHeight;                 // 148
    static constexpr int kMinCollapsedWidth = kControlsWidth + kTracksMinW;                 // 500
    static constexpr int kMinExpandedWidth = kControlsWidth + kTracksMinW + kDiffMinW;      // 680
    static constexpr float kDefaultScale = 1.5f;
    static constexpr int kDefaultCollapsedWidth = static_cast<int>(kCollapsedWidth * kDefaultScale); // 792
    static constexpr int kDefaultExpandedWidth = static_cast<int>(kExpandedWidth * kDefaultScale);   // 1104
    static constexpr int kDefaultHeight = static_cast<int>(kHeight * kDefaultScale);                 // 258
    static constexpr int kMinHeight = kHeight;
    static constexpr int kMinBufferSize = 256;
    static constexpr int kRecBufferSize = 512;
    static void recommendedBufferSizes(double sr, int& outMin, int& outRec) {
        const int mult = (sr > 200000.0) ? 8 : (sr > 100000.0) ? 4 : (sr > 52000.0) ? 2 : 1;
        outMin = kMinBufferSize * mult;
        outRec = kRecBufferSize * mult;
    }

    using ResizeCallback = std::function<void(int newWidth, int newHeight)>;
    using ParamCallback = std::function<void(Steinberg::Vst::ParamID id, double normValue)>;

    explicit MasterUiController(std::shared_ptr<MasterSpectrumRing> ring);
    ~MasterUiController();

    // The callback belongs to one view; a stale view must not clear a newer view's callback.
    void setResizeCallback(ResizeCallback cb, const void* owner = nullptr) {
        onResize_ = std::move(cb);
        resizeOwner_ = owner;
    }
    void clearResizeCallback(const void* owner) {
        if (resizeOwner_ == owner) {
            onResize_ = nullptr;
            resizeOwner_ = nullptr;
        }
    }
    void setParamCallback(ParamCallback cb) { onParam_ = std::move(cb); }

    void setModel(const MasterUiModel& m);
    MasterUiModel model() const { return model_; }

    int minWidth() const;
    int minHeight() const;
    int baseWidth() const;
    int baseHeight() const;
    float uiScale() const;
    int currentWidth() const { return viewW_; }
    int currentHeight() const { return viewH_; }
    int scrollOffset() const { return scrollOffset_; }
    bool isDraggingScrollbar() const { return draggingScrollbar_; }
    void setViewSize(int w, int h);
    void setRowsForTest(std::vector<TrackLatencyRow> rows);
    void setReadSetForTest(bool connected, int readSet) {
        cachedSnap_.connected = connected;
        cachedSnap_.readSet = readSet;
    }
    void setScriptVersionForTest(const std::string& v) { cachedSnap_.scriptVersion = v; }

    // Version check (this Control's own build is the reference): listeners on another version, and the
    // footer label next to the credits ("v0.3.2", or orange with what doesn't match).
    static bool rowListenerOutdated(const TrackLatencyRow& row) {
        return row.listenerVersion >= 0 && row.listenerVersion != kVersionCode;
    }
    int outdatedListenerRows() const;
    std::string versionLabel(bool& warn) const;

    // start()/stop() are reference counted per attached view; the IPC bridge runs while any view is open.
    void start();
    void stop();
    // Tells the Remote Script Bypass / Delay Mode while no window is open (automation, a set being opened).
    void postStateWithoutView();
    void shutdown(); // force-stop regardless of open views (controller terminate / destructor)
    void syncNullAnalysis();  // tracks emit the NULL residual for the DIFF panel while it is open

    // Called at ~30 fps when attached; returns true if visual state changed and repaint is needed.
    bool tick();
    void paint(IDrawContext& ctx);

    bool onMouseDown(float x, float y);
    bool onMouseMove(float x, float y);
    bool onMouseDrag(float x, float y);
    bool onMouseUp(float x, float y);
    bool onMouseLeave();
    bool onMouseWheel(float deltaRows);

private:
    enum WidgetId {
        kNone = 0,
        kBtnPlayhead,
        kBtnSnapBar,
        kBtnAutoAdd,
        kBtnAddPreFx,
        kBtnPingAll,
        kBtnScan,
        kBtnRemoveAll,
        kBtnStop,
        kBtnToggleLog,
        kChkReadSet,
        kBtnToggleTracks,
        kBtnShowDiff,
        kBtnNull,
        kBtnBypass,
        kChkOrig,
        kChkFixed,
        kChkDiff,
        kBtnMeterTarget,
        kBtnMeterRms,
        kBtnMeterTp,
        kBtnMeterLufs,
        kScrollbar,
        kTableArea
    };

    struct Layout {
        float w = 528.f;
        float h = 172.f;
        Rect mainPanel{};
        Rect diffPanel{};
        Rect logHeader{};
        Rect readSet{};
        Rect statusBox{};
        Rect toggleTracks{};
        Rect showDiff{};
        Rect nullBtn{};
        Rect bypass{};
        Rect table{};
        Rect scrollbar{};
        Rect specBox{};
        Rect fftPlot{};
        Rect chkOrig{};
        Rect chkFixed{};
        Rect chkDiff{};
        Rect meterTitle{};
        Rect meterLabel{};
        Rect btnMeterRms{};
        Rect btnMeterTp{};
        Rect btnMeterLufs{};
        int visibleRows = 8;
        float colTrackW = 106.f;
        float colTypeW = 42.f;
        float colLatW = 70.f;
    };

    Layout computeLayout() const;
    MasterSpectrumRing::MeterTarget desiredMeterTarget() const;
    void syncMeterTarget();
    bool scrollbarThumb(const Layout& lay, float& outY, float& outH) const;
    void setScrollFromTrackY(const Layout& lay, float y);
    bool readSetKnown() const { return cachedSnap_.connected && cachedSnap_.readSet >= 0; }
    WidgetId hitTest(float x, float y, const Layout& lay) const;
    std::string formatLat(int samples, double sr) const;
    void drawButton(IDrawContext& ctx, Rect r, const std::string& label, bool active,
                    bool isCrimsonHover, bool hovered, bool orangeActive, bool flashActive,
                    float fontSize = 7.8f) const;
    void drawCollapseToggle(IDrawContext& ctx, Rect r, const std::string& title,
                            bool expanded, bool hovered, bool leftAligned, float fontSize = 7.1f) const;
    void drawCheckbox(IDrawContext& ctx, Rect r, const std::string& label, bool checked, bool known,
                      UiColor accentCol, UiColor fillOnCol, float fontSize = 7.2f) const;
    void drawSpectrum(IDrawContext& ctx, const Layout& lay) const;

    std::shared_ptr<MasterSpectrumRing> ring_;
    RemoteBridgeClient remote_;
    SpectrumDiffAnalyzer fft_;
    MasterUiModel model_;
    RemoteSnapshot cachedSnap_;
    double sampleRate_ = 48000.0;
    int bufferSize_ = 0;
    uint64_t lastRingWp_ = 0;
    uint64_t lastMeterWp_ = 0;
    int lastPlotW_ = -1;
    int lastMeterMode_ = 0;
    uint32_t lastMeterCtxKey_ = 0;
    SpectrumDiffAnalyzer::MeterValues diffMeters_{};

    int viewW_ = kDefaultCollapsedWidth;
    int viewH_ = kDefaultHeight;
    int scrollOffset_ = 0;
    float wheelAccum_ = 0.0f;
    bool draggingScrollbar_ = false;
    float scrollDragGrabY_ = 0.0f;
    WidgetId hoveredWidget_ = kNone;
    int hoveredRow_ = -1;
    uint64_t lastPhaseSig_ = 0;
    int64_t pendingFixTrack_ = 0;  // clicked VAR / FIX, waiting for the script to measure
    bool pendingFixOn_ = false;
    bool pendingIsLong_ = false;   // the click was on LONG, not on VAR / FIX
    std::chrono::steady_clock::time_point pendingFixUntil_{};
    WidgetId flashWidget_ = kNone;
    std::chrono::steady_clock::time_point flashUntil_{};
    bool liveNull_ = false;
    bool preferDiffMeter_ = false;
    bool meterFixedEqOrig_ = true;
    MasterSpectrumRing::MeterTarget meterTarget_ = MasterSpectrumRing::MeterTarget::Orig;
    int lastNullDispDb_ = -120;
    int lastNullFixedCh_ = -1;
    bool dirty_ = true;

    std::vector<float> tmpFixed_;
    std::vector<float> tmpOrig_;
    std::vector<float> tmpDiffL_;
    std::vector<float> tmpDiffR_;

    ResizeCallback onResize_;
    const void* resizeOwner_ = nullptr;
    int activeViews_ = 0;
    ParamCallback onParam_;
};

} // namespace PdcFixer
