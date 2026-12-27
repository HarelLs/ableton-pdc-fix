#include "pdc_view.h"
#include "public.sdk/source/common/pluginview.h"

#include <windows.h>
#include <cstring>

namespace PdcFixer {

static const Steinberg::ViewRect kBadgeRect(0, 0, 240, 68);

namespace {
constexpr UINT_PTR kPollTimerId = 1;
const wchar_t* kWndClassName = L"PDCFixerBadgeWnd";

struct WinBadgeState {
    std::shared_ptr<std::atomic<int>> roleState;
    int lastRole = -1;
};

LRESULT CALLBACK BadgeWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* st = reinterpret_cast<WinBadgeState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
        case WM_TIMER:
            if (wParam == kPollTimerId && st && st->roleState) {
                int r = st->roleState->load(std::memory_order_relaxed);
                if (r != st->lastRole) {
                    st->lastRole = r;
                    InvalidateRect(hwnd, nullptr, FALSE);
                }
            }
            return 0;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            RECT rc;
            GetClientRect(hwnd, &rc);

            HBRUSH bg = CreateSolidBrush(RGB(28, 31, 38));
            FillRect(hdc, &rc, bg);
            DeleteObject(bg);

            int role = (st && st->roleState) ? st->roleState->load(std::memory_order_relaxed) : 0;
            const wchar_t* title = L"End of the chain";
            COLORREF accentCol = RGB(89, 166, 250);
            if (role == 1) {
                title = L"Start of the chain";
                accentCol = RGB(56, 209, 143);
            } else if (role == 2) {
                title = L"Master Hub";
                accentCol = RGB(245, 189, 61);
            }

            RECT stripe = {0, 0, 6, rc.bottom};
            HBRUSH ab = CreateSolidBrush(accentCol);
            FillRect(hdc, &stripe, ab);
            DeleteObject(ab);

            SetBkMode(hdc, TRANSPARENT);
            HFONT titleFont = CreateFontW(-16, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE,
                                          DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                          CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
            HFONT subFont = CreateFontW(-12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                                        CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Segoe UI");

            HGDIOBJ oldFont = SelectObject(hdc, titleFont);
            SetTextColor(hdc, RGB(242, 245, 250));
            RECT tr = {18, 12, rc.right - 8, 36};
            DrawTextW(hdc, title, -1, &tr, DT_LEFT | DT_SINGLELINE | DT_VCENTER);

            SelectObject(hdc, subFont);
            SetTextColor(hdc, RGB(158, 168, 188));
            RECT sr = {18, 36, rc.right - 8, 56};
            DrawTextW(hdc, L"Controlled by PDCFixer Master", -1, &sr, DT_LEFT | DT_SINGLELINE | DT_VCENTER);

            SelectObject(hdc, oldFont);
            DeleteObject(titleFont);
            DeleteObject(subFont);
            EndPaint(hwnd, &ps);
            return 0;
        }
        default:
            return DefWindowProcW(hwnd, msg, wParam, lParam);
    }
}
} // namespace

class WinBadgePlugView : public Steinberg::CPluginView {
public:
    explicit WinBadgePlugView(std::shared_ptr<std::atomic<int>> roleState)
        : CPluginView(&kBadgeRect), state_{std::move(roleState), -1} {}

    ~WinBadgePlugView() override {
        cleanup();
    }

    Steinberg::tresult PLUGIN_API isPlatformTypeSupported(Steinberg::FIDString type) override {
        if (type && std::strcmp(type, Steinberg::kPlatformTypeHWND) == 0) {
            return Steinberg::kResultTrue;
        }
        return Steinberg::kResultFalse;
    }

    Steinberg::tresult PLUGIN_API attached(void* parent, Steinberg::FIDString type) override {
        if (!parent || !type || std::strcmp(type, Steinberg::kPlatformTypeHWND) != 0) {
            return Steinberg::kResultFalse;
        }
        HINSTANCE hInst = GetModuleHandleW(nullptr);
        WNDCLASSW wc{};
        if (!GetClassInfoW(hInst, kWndClassName, &wc)) {
            wc.lpfnWndProc = BadgeWndProc;
            wc.hInstance = hInst;
            wc.lpszClassName = kWndClassName;
            wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
            RegisterClassW(&wc);
        }
        hwnd_ = CreateWindowExW(0, kWndClassName, L"", WS_CHILD | WS_VISIBLE,
                                0, 0, 240, 68, static_cast<HWND>(parent), nullptr, hInst, nullptr);
        if (!hwnd_) return Steinberg::kResultFalse;
        SetWindowLongPtrW(hwnd_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&state_));
        SetTimer(hwnd_, kPollTimerId, 200, nullptr);
        return CPluginView::attached(parent, type);
    }

    Steinberg::tresult PLUGIN_API removed() override {
        cleanup();
        return CPluginView::removed();
    }

    Steinberg::tresult PLUGIN_API canResize() override {
        return Steinberg::kResultFalse;
    }

private:
    void cleanup() {
        if (hwnd_) {
            KillTimer(hwnd_, kPollTimerId);
            DestroyWindow(hwnd_);
            hwnd_ = nullptr;
        }
    }

    WinBadgeState state_;
    HWND hwnd_ = nullptr;
};

Steinberg::IPlugView* createBadgeView(std::shared_ptr<std::atomic<int>> roleState) {
    return new WinBadgePlugView(std::move(roleState));
}

} // namespace PdcFixer
