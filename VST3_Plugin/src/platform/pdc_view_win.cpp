#include "platform/pdc_view.h"
#include "pluginterfaces/gui/iplugviewcontentscalesupport.h"
#include "public.sdk/source/common/pluginview.h"

#include <algorithm>
namespace Gdiplus {
using std::max;
using std::min;
} // namespace Gdiplus

#include <windows.h>
#include <windowsx.h>
#include <objidl.h>
#include <gdiplus.h>

#include <cmath>
#include <cstring>
#include <vector>

namespace PdcFixer {

namespace {

constexpr UINT_PTR kTickTimerId = 1;
const wchar_t* kWndClassName = L"PDCFixerMasterWnd";

// GDI+ is started/stopped by the views on the UI thread. A function-static runtime would call
// GdiplusShutdown from DllMain (loader lock), which Microsoft explicitly forbids.
int g_gdipRefs = 0;
ULONG_PTR g_gdipToken = 0;
bool g_gdipOk = false;

void acquireGdiplus() {
    if (g_gdipRefs++ == 0) {
        Gdiplus::GdiplusStartupInput input;
        g_gdipOk = (Gdiplus::GdiplusStartup(&g_gdipToken, &input, nullptr) == Gdiplus::Ok);
    }
}

void releaseGdiplus() {
    if (g_gdipRefs > 0 && --g_gdipRefs == 0 && g_gdipOk) {
        Gdiplus::GdiplusShutdown(g_gdipToken);
        g_gdipOk = false;
        g_gdipToken = 0;
    }
}

// The window procedure lives in this DLL, so the class must be registered with the DLL's module
// handle (not the host EXE's), otherwise a reloaded plug-in can inherit a dangling WndProc.
HINSTANCE moduleInstance() {
    HMODULE mod = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&moduleInstance), &mod);
    return mod ? static_cast<HINSTANCE>(mod) : GetModuleHandleW(nullptr);
}

std::wstring toWide(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return L"";
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), &w[0], n);
    return w;
}

Gdiplus::Color toGdiColor(UiColor c) {
    auto clampB = [](float v) -> BYTE {
        return static_cast<BYTE>(std::clamp(static_cast<int>(std::lround(v * 255.0f)), 0, 255));
    };
    return Gdiplus::Color(clampB(c.a), clampB(c.r), clampB(c.g), clampB(c.b));
}

class WinDrawContext final : public IDrawContext {
public:
    explicit WinDrawContext(Gdiplus::Graphics& g) : g_(g) {
        g_.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g_.SetTextRenderingHint(Gdiplus::TextRenderingHintClearTypeGridFit);
    }

    void fillRect(float x, float y, float w, float h, UiColor col) override {
        Gdiplus::SolidBrush br(toGdiColor(col));
        g_.FillRectangle(&br, x, y, w, h);
    }

    void strokeRect(float x, float y, float w, float h, UiColor col, float width) override {
        Gdiplus::Pen pen(toGdiColor(col), width);
        g_.DrawRectangle(&pen, x, y, w, h);
    }

    void drawLine(float x1, float y1, float x2, float y2, UiColor col, float width) override {
        Gdiplus::Pen pen(toGdiColor(col), width);
        g_.DrawLine(&pen, x1, y1, x2, y2);
    }

    void fillPolygon(const UiPoint* pts, size_t count, UiColor col) override {
        if (!pts || count < 3) return;
        std::vector<Gdiplus::PointF> gp(count);
        for (size_t i = 0; i < count; ++i) gp[i] = Gdiplus::PointF(pts[i].x, pts[i].y);
        Gdiplus::SolidBrush br(toGdiColor(col));
        g_.FillPolygon(&br, gp.data(), static_cast<INT>(gp.size()));
    }

    void strokePolyline(const UiPoint* pts, size_t count, UiColor col, float width) override {
        if (!pts || count < 2) return;
        std::vector<Gdiplus::PointF> gp(count);
        for (size_t i = 0; i < count; ++i) gp[i] = Gdiplus::PointF(pts[i].x, pts[i].y);
        Gdiplus::Pen pen(toGdiColor(col), width);
        pen.SetLineJoin(Gdiplus::LineJoinRound);
        pen.SetStartCap(Gdiplus::LineCapRound);
        pen.SetEndCap(Gdiplus::LineCapRound);
        g_.DrawLines(&pen, gp.data(), static_cast<INT>(gp.size()));
    }

    Gdiplus::Font* makeFont(float fontSize, bool bold, Gdiplus::FontFamily*& outFam) const {
        const Gdiplus::FontStyle style = bold ? Gdiplus::FontStyleBold : Gdiplus::FontStyleRegular;
        outFam = new Gdiplus::FontFamily(L"JetBrains Mono");
        if (!outFam->IsAvailable()) {
            delete outFam;
            outFam = new Gdiplus::FontFamily(L"Consolas");
        }
        // Only Medium is bundled: GDI+ draws nothing at all for a style the family doesn't have
        return new Gdiplus::Font(outFam, fontSize,
                                 outFam->IsStyleAvailable(style) ? style : Gdiplus::FontStyleRegular,
                                 Gdiplus::UnitPixel);
    }

    void drawText(const std::string& text, float x, float y, float w, float h,
                  float fontSize, bool bold, UiColor col, TextAlign align) override {
        if (text.empty()) return;
        std::wstring ws = toWide(text);
        if (ws.empty()) return;

        Gdiplus::FontFamily* fam = nullptr;
        Gdiplus::Font* font = makeFont(fontSize * 1.15f, bold, fam);
        Gdiplus::StringFormat fmt;
        fmt.SetLineAlignment(Gdiplus::StringAlignmentCenter);
        fmt.SetTrimming(Gdiplus::StringTrimmingEllipsisCharacter);
        fmt.SetFormatFlags(Gdiplus::StringFormatFlagsNoWrap);
        if (align == TextAlign::Center) fmt.SetAlignment(Gdiplus::StringAlignmentCenter);
        else if (align == TextAlign::Right) fmt.SetAlignment(Gdiplus::StringAlignmentFar);
        else fmt.SetAlignment(Gdiplus::StringAlignmentNear);

        Gdiplus::SolidBrush br(toGdiColor(col));
        Gdiplus::RectF rc(x, y, w, h);
        g_.DrawString(ws.c_str(), static_cast<INT>(ws.size()), font, rc, &fmt, &br);

        delete font;
        delete fam;
    }

    float measureTextWidth(const std::string& text, float fontSize, bool bold) override {
        if (text.empty()) return 0.0f;
        std::wstring ws = toWide(text);
        if (ws.empty()) return 0.0f;

        Gdiplus::FontFamily* fam = nullptr;
        Gdiplus::Font* font = makeFont(fontSize * 1.15f, bold, fam);
        Gdiplus::RectF bounds;
        g_.MeasureString(ws.c_str(), static_cast<INT>(ws.size()), font, Gdiplus::PointF(0, 0), &bounds);
        delete font;
        delete fam;
        return bounds.Width;
    }

private:
    Gdiplus::Graphics& g_;
};

struct WinViewState {
    std::shared_ptr<MasterUiController> ui;
    float scale = 1.0f;
    bool trackingMouse = false;
};

LRESULT CALLBACK MasterWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* st = reinterpret_cast<WinViewState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
        case WM_TIMER:
            if (wParam == kTickTimerId && st && st->ui && st->ui->tick()) {
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        case WM_LBUTTONDOWN:
            if (st && st->ui) {
                const float x = static_cast<float>(GET_X_LPARAM(lParam)) / st->scale;
                const float y = static_cast<float>(GET_Y_LPARAM(lParam)) / st->scale;
                if (st->ui->onMouseDown(x, y)) {
                    if (st->ui->isDraggingScrollbar()) SetCapture(hwnd);
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
            }
            return 0;
        case WM_LBUTTONUP:
            if (st && st->ui) {
                if (GetCapture() == hwnd) ReleaseCapture();
                const float x = static_cast<float>(GET_X_LPARAM(lParam)) / st->scale;
                const float y = static_cast<float>(GET_Y_LPARAM(lParam)) / st->scale;
                if (st->ui->onMouseUp(x, y)) {
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
            }
            return 0;
        case WM_CAPTURECHANGED:
            if (st && st->ui && st->ui->onMouseUp(-1.0f, -1.0f)) {
                InvalidateRect(hwnd, nullptr, FALSE);
            }
            return 0;
        case WM_MOUSEMOVE:
            if (st && st->ui) {
                if (!st->trackingMouse) {
                    TRACKMOUSEEVENT tme{sizeof(TRACKMOUSEEVENT), TME_LEAVE, hwnd, 0};
                    TrackMouseEvent(&tme);
                    st->trackingMouse = true;
                }
                const float x = static_cast<float>(GET_X_LPARAM(lParam)) / st->scale;
                const float y = static_cast<float>(GET_Y_LPARAM(lParam)) / st->scale;
                const bool changed = ((wParam & MK_LBUTTON) && st->ui->isDraggingScrollbar())
                                         ? st->ui->onMouseDrag(x, y)
                                         : st->ui->onMouseMove(x, y);
                if (changed) {
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
            }
            return 0;
        case WM_MOUSELEAVE:
            if (st) {
                st->trackingMouse = false;
                if (st->ui && st->ui->onMouseLeave()) {
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
            }
            return 0;
        case WM_MOUSEWHEEL:
            if (st && st->ui) {
                const float delta = static_cast<float>(GET_WHEEL_DELTA_WPARAM(wParam)) / 120.0f;
                if (st->ui->onMouseWheel(delta)) {
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
            }
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT rc{};
            GetClientRect(hwnd, &rc);
            const int cw = std::max(1, static_cast<int>(rc.right - rc.left));
            const int ch = std::max(1, static_cast<int>(rc.bottom - rc.top));

            HDC memDc = CreateCompatibleDC(hdc);
            HBITMAP bmp = CreateCompatibleBitmap(hdc, cw, ch);
            HGDIOBJ oldBmp = SelectObject(memDc, bmp);
            // A new bitmap holds garbage, which fractional DPI scaling can leave showing at the edges
            PatBlt(memDc, 0, 0, cw, ch, BLACKNESS);

            if (st && st->ui) {
                Gdiplus::Graphics g(memDc);
                const float totalScale = st->scale * st->ui->uiScale();
                g.ScaleTransform(totalScale, totalScale);
                WinDrawContext ctx(g);
                st->ui->paint(ctx);
            }

            BitBlt(hdc, 0, 0, cw, ch, memDc, 0, 0, SRCCOPY);
            SelectObject(memDc, oldBmp);
            DeleteObject(bmp);
            DeleteDC(memDc);
            EndPaint(hwnd, &ps);
            return 0;
        }
        default:
            return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}

} // namespace

class WinMasterPlugView final : public Steinberg::CPluginView,
                                public Steinberg::IPlugViewContentScaleSupport {
public:
    explicit WinMasterPlugView(std::shared_ptr<MasterUiController> ui)
        : CPluginView(), state_{std::move(ui), 1.0f, false} {
        acquireGdiplus();
        rect = Steinberg::ViewRect(0, 0, state_.ui->currentWidth(), state_.ui->currentHeight());
    }

    ~WinMasterPlugView() override {
        cleanup();
        releaseGdiplus();
    }

    OBJ_METHODS(WinMasterPlugView, CPluginView)
    DEFINE_INTERFACES
        DEF_INTERFACE(IPlugViewContentScaleSupport)
    END_DEFINE_INTERFACES(CPluginView)
    REFCOUNT_METHODS(CPluginView)

    Steinberg::tresult PLUGIN_API isPlatformTypeSupported(Steinberg::FIDString type) override {
        if (type && std::strcmp(type, Steinberg::kPlatformTypeHWND) == 0) {
            return Steinberg::kResultTrue;
        }
        return Steinberg::kResultFalse;
    }

    Steinberg::tresult PLUGIN_API setContentScaleFactor(ScaleFactor factor) override {
        if (factor > 0.25f && factor < 8.0f) {
            state_.scale = factor;
            requestHostResize(state_.ui->currentWidth(), state_.ui->currentHeight());
            return Steinberg::kResultTrue;
        }
        return Steinberg::kResultFalse;
    }

    Steinberg::tresult PLUGIN_API attached(void* parent, Steinberg::FIDString type) override {
        if (!parent || !type || std::strcmp(type, Steinberg::kPlatformTypeHWND) != 0) {
            return Steinberg::kResultFalse;
        }
        if (attached_) cleanup(); // re-attach without removed(): release the previous attachment first
        state_.ui->setResizeCallback([this](int newW, int newH) {
            requestHostResize(newW, newH);
        }, this);
        state_.ui->start();
        attached_ = true;

        const int pw = static_cast<int>(std::lround(state_.ui->currentWidth() * state_.scale));
        const int ph = static_cast<int>(std::lround(state_.ui->currentHeight() * state_.scale));
        rect = Steinberg::ViewRect(0, 0, pw, ph);

        HINSTANCE hInst = moduleInstance();
        WNDCLASSW wc{};
        if (!GetClassInfoW(hInst, kWndClassName, &wc)) {
            wc.lpfnWndProc = MasterWndProc;
            wc.hInstance = hInst;
            wc.lpszClassName = kWndClassName;
            wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
            RegisterClassW(&wc);
        }
        hwnd_ = CreateWindowExW(0, kWndClassName, L"", WS_CHILD | WS_VISIBLE,
                                0, 0, pw, ph, static_cast<HWND>(parent), nullptr, hInst, nullptr);
        if (!hwnd_) return Steinberg::kResultFalse;
        SetWindowLongPtrW(hwnd_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&state_));
        SetTimer(hwnd_, kTickTimerId, 33, nullptr);
        return CPluginView::attached(parent, type);
    }

    Steinberg::tresult PLUGIN_API removed() override {
        cleanup();
        return CPluginView::removed();
    }

    Steinberg::tresult PLUGIN_API canResize() override {
        return Steinberg::kResultTrue;
    }

    Steinberg::tresult PLUGIN_API checkSizeConstraint(Steinberg::ViewRect* r) override {
        if (!r) return Steinberg::kResultFalse;
        const int minPw = static_cast<int>(std::lround(state_.ui->minWidth() * state_.scale));
        const int minPh = static_cast<int>(std::lround(state_.ui->minHeight() * state_.scale));
        if (r->getWidth() < minPw) r->right = r->left + minPw;
        if (r->getHeight() < minPh) r->bottom = r->top + minPh;
        return Steinberg::kResultTrue;
    }

    Steinberg::tresult PLUGIN_API onSize(Steinberg::ViewRect* newSize) override {
        if (newSize && state_.ui) {
            const int pw = std::max(1, static_cast<int>(newSize->getWidth()));
            const int ph = std::max(1, static_cast<int>(newSize->getHeight()));
            const int lw = static_cast<int>(std::lround(static_cast<float>(pw) / state_.scale));
            const int lh = static_cast<int>(std::lround(static_cast<float>(ph) / state_.scale));
            state_.ui->setViewSize(lw, lh);
            if (hwnd_) {
                SetWindowPos(hwnd_, nullptr, 0, 0, pw, ph, SWP_NOZORDER | SWP_NOMOVE | SWP_NOACTIVATE);
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
        }
        return CPluginView::onSize(newSize);
    }

private:
    void requestHostResize(int logicalW, int logicalH) {
        const int pw = static_cast<int>(std::lround(logicalW * state_.scale));
        const int ph = static_cast<int>(std::lround(logicalH * state_.scale));
        Steinberg::ViewRect nr(0, 0, pw, ph);
        rect = nr;
        if (hwnd_) {
            SetWindowPos(hwnd_, nullptr, 0, 0, pw, ph, SWP_NOZORDER | SWP_NOMOVE | SWP_NOACTIVATE);
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
        if (plugFrame) {
            plugFrame->resizeView(this, &nr);
        }
    }

    void cleanup() {
        if (state_.ui && attached_) {
            state_.ui->clearResizeCallback(this);
            state_.ui->stop();
        }
        attached_ = false;
        if (hwnd_) {
            KillTimer(hwnd_, kTickTimerId);
            SetWindowLongPtrW(hwnd_, GWLP_USERDATA, 0);
            DestroyWindow(hwnd_);
            hwnd_ = nullptr;
            // Fails harmlessly (ERROR_CLASS_HAS_WINDOWS) while another editor window is open.
            UnregisterClassW(kWndClassName, moduleInstance());
        }
    }

    WinViewState state_;
    HWND hwnd_ = nullptr;
    bool attached_ = false;
};

Steinberg::IPlugView* createMasterView(std::shared_ptr<MasterUiController> uiController) {
    return new WinMasterPlugView(std::move(uiController));
}

} // namespace PdcFixer
