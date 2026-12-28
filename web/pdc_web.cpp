// Web host for the plug-in's own UI code (src/master/pdc_master_ui.cpp): an HTML canvas in place of
// Cocoa/GDI+, and the calls the page makes. No layout or behaviour lives here.
#include "master/pdc_master_ui.h"

#include <emscripten.h>
#include <memory>

using namespace PdcFixer;

// Made-up audio and Remote Script replies (pdc_web_demo.cpp).
namespace PdcWeb {
std::shared_ptr<MasterSpectrumRing> ring();
void reset();
void feedAudio(double seconds);
}

// Module.ctx is the canvas 2D context, already scaled by the page.
EM_JS(void, js_rect, (float x, float y, float w, float h, float r, float g, float b, float a, float line), {
    const ctx = Module.ctx;
    const color = `rgb(${r * 255} ${g * 255} ${b * 255} / ${a})`;
    if (line > 0) { ctx.strokeStyle = color; ctx.lineWidth = line; ctx.strokeRect(x, y, w, h); }
    else { ctx.fillStyle = color; ctx.fillRect(x, y, w, h); }
});

// line == 0 fills a closed shape, otherwise strokes an open polyline.
EM_JS(void, js_path, (const float* points, int count, float r, float g, float b, float a, float line), {
    const ctx = Module.ctx;
    const color = `rgb(${r * 255} ${g * 255} ${b * 255} / ${a})`;
    ctx.beginPath();
    for (let i = 0; i < count; i++) {
        const x = HEAPF32[(points >> 2) + i * 2];
        const y = HEAPF32[(points >> 2) + i * 2 + 1];
        if (i) ctx.lineTo(x, y); else ctx.moveTo(x, y);
    }
    if (line > 0) {
        ctx.strokeStyle = color; ctx.lineWidth = line; ctx.lineJoin = ctx.lineCap = 'round'; ctx.stroke();
    } else {
        ctx.fillStyle = color; ctx.closePath(); ctx.fill();
    }
});

EM_JS(void, js_text, (const char* str, float x, float y, float w, float h, float size, int bold,
                      float r, float g, float b, float a, int align), {
    const ctx = Module.ctx;
    ctx.font = `${bold ? 700 : 500} ${size}px PDCMono, Menlo, monospace`;
    let out = UTF8ToString(str);
    if (ctx.measureText(out).width > w + 0.5) {  // truncate like NSLineBreakByTruncatingTail
        while (out && ctx.measureText(out + '…').width > w) out = out.slice(0, -1);
        out += '…';
    }
    ctx.fillStyle = `rgb(${r * 255} ${g * 255} ${b * 255} / ${a})`;
    ctx.textAlign = ['left', 'center', 'right'][align];
    ctx.textBaseline = 'middle';
    ctx.fillText(out, align === 1 ? x + w / 2 : align === 2 ? x + w : x, y + h / 2);
});

EM_JS(float, js_text_width, (const char* str, float size, int bold), {
    Module.ctx.font = `${bold ? 700 : 500} ${size}px PDCMono, Menlo, monospace`;
    return Module.ctx.measureText(UTF8ToString(str)).width;
});

namespace {

class CanvasContext final : public IDrawContext {
public:
    void fillRect(float x, float y, float w, float h, UiColor c) override { js_rect(x, y, w, h, c.r, c.g, c.b, c.a, 0); }
    void strokeRect(float x, float y, float w, float h, UiColor c, float width) override {
        js_rect(x, y, w, h, c.r, c.g, c.b, c.a, width);
    }
    void drawLine(float x1, float y1, float x2, float y2, UiColor c, float width) override {
        const UiPoint pts[2] = {{x1, y1}, {x2, y2}};
        js_path(&pts[0].x, 2, c.r, c.g, c.b, c.a, width);
    }
    void fillPolygon(const UiPoint* pts, size_t count, UiColor c) override {
        if (pts && count >= 3) js_path(&pts->x, static_cast<int>(count), c.r, c.g, c.b, c.a, 0);
    }
    void strokePolyline(const UiPoint* pts, size_t count, UiColor c, float width) override {
        if (pts && count >= 2) js_path(&pts->x, static_cast<int>(count), c.r, c.g, c.b, c.a, width);
    }
    void drawText(const std::string& s, float x, float y, float w, float h, float size, bool bold, UiColor c,
                  TextAlign align) override {
        if (!s.empty()) js_text(s.c_str(), x, y, w, h, size, bold, c.r, c.g, c.b, c.a, static_cast<int>(align));
    }
    float measureTextWidth(const std::string& s, float size, bool bold) override {
        return s.empty() ? 0.0f : js_text_width(s.c_str(), size, bold);
    }
};

std::unique_ptr<MasterUiController> ui;
bool resized = false;

} // namespace

#define EXPORT extern "C" EMSCRIPTEN_KEEPALIVE

EXPORT void pdc_create() {
    PdcWeb::reset();
    ui = std::make_unique<MasterUiController>(PdcWeb::ring());
    ui->setResizeCallback([](int, int) { resized = true; });
    // Open the way the README screenshot shows it: SNAP TO BAR with the spectrum panel.
    MasterUiModel model = ui->model();
    model.mode = 1;
    model.showDiff = 1;
    ui->setModel(model);
    ui->setViewSize(ui->baseWidth(), ui->baseHeight());
    ui->start();
    resized = false;
}

EXPORT void pdc_destroy() { ui.reset(); }

EXPORT int pdc_width() { return ui->currentWidth(); }
EXPORT int pdc_height() { return ui->currentHeight(); }
EXPORT float pdc_scale() { return ui->uiScale(); }
EXPORT void pdc_set_size(int w, int h) { ui->setViewSize(w, h); }

// True once after a panel was collapsed or expanded.
EXPORT bool pdc_take_resize() {
    const bool was = resized;
    resized = false;
    return was;
}

EXPORT void pdc_paint() {
    CanvasContext ctx;
    ui->paint(ctx);
}

// Returns true when the picture changed.
EXPORT bool pdc_tick(double audioSeconds) {
    PdcWeb::feedAudio(audioSeconds);
    return ui->tick();
}

EXPORT void pdc_mouse_down(float x, float y) { ui->onMouseDown(x, y); }
EXPORT void pdc_mouse_move(float x, float y) { ui->onMouseMove(x, y); }
EXPORT void pdc_mouse_up(float x, float y) { ui->onMouseUp(x, y); }
EXPORT void pdc_mouse_leave() { ui->onMouseLeave(); }
EXPORT bool pdc_mouse_wheel(float rows) { return ui->onMouseWheel(rows); }
