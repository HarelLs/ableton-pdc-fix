#pragma once

#include "pdc_fft.h"
#include "pdc_ids.h"
#include "pdc_master_spectrum.h"
#include "pdc_remote_client.h"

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
    int mode = 0;           // 0 = Lock to Playhead, 1 = Snap to Bar
    int includeStart = 0;   // 0/1
    int bypass = 0;         // 0/1
    int showDiff = 0;       // 0/1 (expanded Diff panel)
    int showOrig = 1;       // 0/1
    int showFixed = 1;      // 0/1
    int showDiffTrace = 1;  // 0/1
    bool unitMs = false;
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

    static constexpr int kCollapsedWidth = 528;
    static constexpr int kExpandedWidth = 736;
    static constexpr int kHeight = 172;
    static constexpr int kMinCollapsedWidth = 500;
    static constexpr int kMinExpandedWidth = 680;
    static constexpr int kMinHeight = 172;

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

    int minWidth() const { return model_.showDiff ? kMinExpandedWidth : kMinCollapsedWidth; }
    int minHeight() const { return kMinHeight; }
    int currentWidth() const { return viewW_; }
    int currentHeight() const { return viewH_; }
    void setViewSize(int w, int h);

    // start()/stop() are reference counted per attached view; the IPC bridge runs while any view is open.
    void start();
    void stop();
    void shutdown(); // force-stop regardless of open views (controller terminate / destructor)

    // Called at ~30 fps when attached; returns true if visual state changed and repaint is needed.
    bool tick();
    void paint(IDrawContext& ctx);

    bool onMouseDown(float x, float y);
    bool onMouseMove(float x, float y);
    bool onMouseLeave();
    bool onMouseWheel(float deltaY);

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
        kBtnShowDiff,
        kBtnBypass,
        kChkOrig,
        kChkFixed,
        kChkDiff,
        kTableArea
    };

    struct Layout {
        float w = 528.f;
        float h = 172.f;
        Rect mainPanel{};
        Rect diffPanel{};
        Rect statusBox{};
        Rect showDiff{};
        Rect bypass{};
        Rect table{};
        Rect specBox{};
        Rect chkOrig{};
        Rect chkFixed{};
        Rect chkDiff{};
        int visibleRows = 7;
        float colTrackW = 106.f;
        float colTypeW = 42.f;
        float colLatW = 72.f;
    };

    Layout computeLayout() const;
    WidgetId hitTest(float x, float y, const Layout& lay) const;
    std::string formatLat(int samples, double sr) const;
    void drawButton(IDrawContext& ctx, Rect r, const std::string& label, bool active,
                    bool isCrimsonHover, bool hovered, bool orangeActive, bool flashActive,
                    float fontSize = 7.8f) const;
    void drawCheckbox(IDrawContext& ctx, Rect r, const std::string& label, bool checked,
                      UiColor accentCol, UiColor fillOnCol) const;
    void drawSpectrum(IDrawContext& ctx, const Layout& lay) const;

    std::shared_ptr<MasterSpectrumRing> ring_;
    RemoteBridgeClient remote_;
    SpectrumDiffAnalyzer fft_;
    MasterUiModel model_;
    RemoteSnapshot cachedSnap_;
    double sampleRate_ = 48000.0;
    uint64_t lastRingWp_ = 0;
    int lastPlotW_ = -1;

    int viewW_ = kCollapsedWidth;
    int viewH_ = kHeight;
    int scrollOffset_ = 0;
    WidgetId hoveredWidget_ = kNone;
    WidgetId flashWidget_ = kNone;
    std::chrono::steady_clock::time_point flashUntil_{};
    bool dirty_ = true;

    std::vector<float> tmpFixed_;
    std::vector<float> tmpOrig_;

    ResizeCallback onResize_;
    const void* resizeOwner_ = nullptr;
    int activeViews_ = 0;
    ParamCallback onParam_;
};

} // namespace PdcFixer
