#include "platform/pdc_view.h"
#include "public.sdk/source/common/pluginview.h"

#import <Cocoa/Cocoa.h>

#include <algorithm>
#include <cstring>
#include <memory>
#include <vector>

namespace PdcFixer {

namespace {

NSFont* pickMonoFont(float size, bool bold) {
    NSFont* f = [NSFont fontWithName:(bold ? @"JetBrainsMono-Bold" : @"JetBrainsMono-Medium") size:size];
    if (!f) f = [NSFont fontWithName:@"JetBrains Mono Medium" size:size];
    if (!f) f = [NSFont fontWithName:(bold ? @"Menlo-Bold" : @"Menlo-Regular") size:size];
    if (!f) {
        f = bold ? [NSFont monospacedSystemFontOfSize:size weight:NSFontWeightBold]
                 : [NSFont monospacedSystemFontOfSize:size weight:NSFontWeightMedium];
    }
    return f;
}

class MacDrawContext final : public IDrawContext {
public:
    explicit MacDrawContext(CGContextRef cg) : cg_(cg) {}

    void fillRect(float x, float y, float w, float h, UiColor col) override {
        CGContextSetRGBFillColor(cg_, col.r, col.g, col.b, col.a);
        CGContextFillRect(cg_, CGRectMake(x, y, w, h));
    }

    void strokeRect(float x, float y, float w, float h, UiColor col, float width) override {
        CGContextSetRGBStrokeColor(cg_, col.r, col.g, col.b, col.a);
        CGContextSetLineWidth(cg_, width);
        CGContextStrokeRect(cg_, CGRectMake(x, y, w, h));
    }

    void drawLine(float x1, float y1, float x2, float y2, UiColor col, float width) override {
        CGContextSetRGBStrokeColor(cg_, col.r, col.g, col.b, col.a);
        CGContextSetLineWidth(cg_, width);
        CGContextBeginPath(cg_);
        CGContextMoveToPoint(cg_, x1, y1);
        CGContextAddLineToPoint(cg_, x2, y2);
        CGContextStrokePath(cg_);
    }

    void fillPolygon(const UiPoint* pts, size_t count, UiColor col) override {
        if (!pts || count < 3) return;
        CGContextSetRGBFillColor(cg_, col.r, col.g, col.b, col.a);
        CGContextBeginPath(cg_);
        CGContextMoveToPoint(cg_, pts[0].x, pts[0].y);
        for (size_t i = 1; i < count; ++i) {
            CGContextAddLineToPoint(cg_, pts[i].x, pts[i].y);
        }
        CGContextClosePath(cg_);
        CGContextFillPath(cg_);
    }

    void strokePolyline(const UiPoint* pts, size_t count, UiColor col, float width) override {
        if (!pts || count < 2) return;
        CGContextSetRGBStrokeColor(cg_, col.r, col.g, col.b, col.a);
        CGContextSetLineWidth(cg_, width);
        CGContextSetLineJoin(cg_, kCGLineJoinRound);
        CGContextSetLineCap(cg_, kCGLineCapRound);
        CGContextBeginPath(cg_);
        CGContextMoveToPoint(cg_, pts[0].x, pts[0].y);
        for (size_t i = 1; i < count; ++i) {
            CGContextAddLineToPoint(cg_, pts[i].x, pts[i].y);
        }
        CGContextStrokePath(cg_);
    }

    NSDictionary* attrsFor(float fontSize, bool bold, UiColor col, TextAlign align) const {
        NSMutableParagraphStyle* ps = [[[NSMutableParagraphStyle alloc] init] autorelease];
        ps.lineBreakMode = NSLineBreakByTruncatingTail;
        if (align == TextAlign::Center) ps.alignment = NSTextAlignmentCenter;
        else if (align == TextAlign::Right) ps.alignment = NSTextAlignmentRight;
        else ps.alignment = NSTextAlignmentLeft;

        return @{
            NSFontAttributeName: pickMonoFont(fontSize, bold),
            NSForegroundColorAttributeName: [NSColor colorWithSRGBRed:col.r green:col.g blue:col.b alpha:col.a],
            NSParagraphStyleAttributeName: ps
        };
    }

    void drawText(const std::string& text, float x, float y, float w, float h,
                  float fontSize, bool bold, UiColor col, TextAlign align) override {
        if (text.empty()) return;
        NSString* str = [NSString stringWithUTF8String:text.c_str()];
        if (!str) return;
        NSDictionary* attrs = attrsFor(fontSize, bold, col, align);
        NSSize sz = [str sizeWithAttributes:attrs];
        const float ty = y + std::max(0.0f, (h - static_cast<float>(sz.height)) * 0.5f);
        [str drawInRect:NSMakeRect(x, ty, w, h) withAttributes:attrs];
    }

    float measureTextWidth(const std::string& text, float fontSize, bool bold) override {
        if (text.empty()) return 0.0f;
        NSString* str = [NSString stringWithUTF8String:text.c_str()];
        if (!str) return 0.0f;
        NSDictionary* attrs = @{ NSFontAttributeName: pickMonoFont(fontSize, bold) };
        return static_cast<float>([str sizeWithAttributes:attrs].width);
    }

private:
    CGContextRef cg_;
};

} // namespace

} // namespace PdcFixer

@interface PDCMasterNSView : NSView {
    std::shared_ptr<PdcFixer::MasterUiController> _ui;
    NSTimer* _timer;
    NSTrackingArea* _trackArea;
}
- (instancetype)initWithFrame:(NSRect)frame controller:(std::shared_ptr<PdcFixer::MasterUiController>)ui;
- (void)stopTimer;
@end

@implementation PDCMasterNSView

- (instancetype)initWithFrame:(NSRect)frame controller:(std::shared_ptr<PdcFixer::MasterUiController>)ui {
    self = [super initWithFrame:frame];
    if (self) {
        _ui = std::move(ui);
        _timer = [[NSTimer scheduledTimerWithTimeInterval:0.033
                                                   target:self
                                                 selector:@selector(onTick:)
                                                 userInfo:nil
                                                  repeats:YES] retain];
    }
    return self;
}

- (void)stopTimer {
    if (_timer) {
        [_timer invalidate];
        [_timer release];
        _timer = nil;
    }
}

- (void)dealloc {
    [self stopTimer];
    if (_trackArea) {
        [self removeTrackingArea:_trackArea];
        [_trackArea release];
        _trackArea = nil;
    }
    [super dealloc];
}

- (BOOL)isFlipped {
    return YES;
}

- (BOOL)acceptsFirstMouse:(NSEvent*)event {
    (void)event;
    return YES;
}

- (void)updateTrackingAreas {
    [super updateTrackingAreas];
    if (_trackArea) {
        [self removeTrackingArea:_trackArea];
        [_trackArea release];
        _trackArea = nil;
    }
    _trackArea = [[NSTrackingArea alloc] initWithRect:self.bounds
                                              options:(NSTrackingMouseMoved | NSTrackingMouseEnteredAndExited | NSTrackingActiveAlways)
                                                owner:self
                                             userInfo:nil];
    [self addTrackingArea:_trackArea];
}

- (void)onTick:(NSTimer*)timer {
    (void)timer;
    if (_ui && _ui->tick()) {
        [self setNeedsDisplay:YES];
    }
}

- (void)drawRect:(NSRect)dirtyRect {
    (void)dirtyRect;
    if (!_ui) return;
    CGContextRef cg = [[NSGraphicsContext currentContext] CGContext];
    if (!cg) return;
    const float s = _ui->uiScale();
    CGContextSaveGState(cg);
    if (s > 1.0001f) {
        CGContextScaleCTM(cg, s, s);
    }
    PdcFixer::MacDrawContext ctx(cg);
    _ui->paint(ctx);
    CGContextRestoreGState(cg);
}

- (void)mouseDown:(NSEvent*)event {
    if (!_ui) return;
    NSPoint pt = [self convertPoint:[event locationInWindow] fromView:nil];
    if (_ui->onMouseDown(static_cast<float>(pt.x), static_cast<float>(pt.y))) {
        [self setNeedsDisplay:YES];
    }
}

- (void)mouseDragged:(NSEvent*)event {
    if (!_ui) return;
    NSPoint pt = [self convertPoint:[event locationInWindow] fromView:nil];
    if (_ui->onMouseDrag(static_cast<float>(pt.x), static_cast<float>(pt.y))) {
        [self setNeedsDisplay:YES];
    }
}

- (void)mouseUp:(NSEvent*)event {
    if (!_ui) return;
    NSPoint pt = [self convertPoint:[event locationInWindow] fromView:nil];
    if (_ui->onMouseUp(static_cast<float>(pt.x), static_cast<float>(pt.y))) {
        [self setNeedsDisplay:YES];
    }
}

- (void)mouseMoved:(NSEvent*)event {
    if (!_ui) return;
    NSPoint pt = [self convertPoint:[event locationInWindow] fromView:nil];
    if (_ui->onMouseMove(static_cast<float>(pt.x), static_cast<float>(pt.y))) {
        [self setNeedsDisplay:YES];
    }
}

- (void)mouseExited:(NSEvent*)event {
    (void)event;
    if (_ui && _ui->onMouseLeave()) {
        [self setNeedsDisplay:YES];
    }
}

- (void)scrollWheel:(NSEvent*)event {
    if (!_ui) return;
    const float raw = static_cast<float>([event scrollingDeltaY]);
    float deltaRows = 0.0f;
    if ([event hasPreciseScrollingDeltas]) {
        deltaRows = raw / 14.0f;
    } else if (raw != 0.0f) {
        deltaRows = (raw > 0.0f) ? std::max(1.0f, raw) : std::min(-1.0f, raw);
    }
    if (_ui->onMouseWheel(deltaRows)) {
        [self setNeedsDisplay:YES];
    }
}

@end

namespace PdcFixer {

class MacMasterPlugView final : public Steinberg::CPluginView {
public:
    explicit MacMasterPlugView(std::shared_ptr<MasterUiController> ui)
        : CPluginView(), ui_(std::move(ui)) {
        rect = Steinberg::ViewRect(0, 0, ui_->currentWidth(), ui_->currentHeight());
    }

    ~MacMasterPlugView() override {
        cleanupView();
    }

    Steinberg::tresult PLUGIN_API isPlatformTypeSupported(Steinberg::FIDString type) override {
        if (type && std::strcmp(type, Steinberg::kPlatformTypeNSView) == 0) {
            return Steinberg::kResultTrue;
        }
        return Steinberg::kResultFalse;
    }

    Steinberg::tresult PLUGIN_API attached(void* parent, Steinberg::FIDString type) override {
        if (!parent || !type || std::strcmp(type, Steinberg::kPlatformTypeNSView) != 0) {
            return Steinberg::kResultFalse;
        }
        if (attached_) cleanupView(); // re-attach without removed(): release the previous attachment first
        ui_->setResizeCallback([this](int newW, int newH) {
            requestHostResize(newW, newH);
        }, this);
        ui_->start();
        attached_ = true;

        const int w = ui_->currentWidth();
        const int h = ui_->currentHeight();
        rect = Steinberg::ViewRect(0, 0, w, h);

        NSView* parentView = static_cast<NSView*>(parent);
        nsView_ = [[PDCMasterNSView alloc] initWithFrame:NSMakeRect(0, 0, w, h) controller:ui_];
        [parentView addSubview:nsView_];
        return CPluginView::attached(parent, type);
    }

    Steinberg::tresult PLUGIN_API removed() override {
        cleanupView();
        return CPluginView::removed();
    }

    Steinberg::tresult PLUGIN_API canResize() override {
        return Steinberg::kResultTrue;
    }

    Steinberg::tresult PLUGIN_API checkSizeConstraint(Steinberg::ViewRect* r) override {
        if (!r) return Steinberg::kResultFalse;
        const int minW = ui_->minWidth();
        const int minH = ui_->minHeight();
        if (r->getWidth() < minW) r->right = r->left + minW;
        if (r->getHeight() < minH) r->bottom = r->top + minH;
        return Steinberg::kResultTrue;
    }

    Steinberg::tresult PLUGIN_API onSize(Steinberg::ViewRect* newSize) override {
        if (newSize && ui_) {
            const int w = std::max(ui_->minWidth(), static_cast<int>(newSize->getWidth()));
            const int h = std::max(ui_->minHeight(), static_cast<int>(newSize->getHeight()));
            ui_->setViewSize(w, h);
            if (nsView_) {
                [nsView_ setFrameSize:NSMakeSize(w, h)];
                [nsView_ setNeedsDisplay:YES];
            }
        }
        return CPluginView::onSize(newSize);
    }

private:
    void requestHostResize(int newW, int newH) {
        Steinberg::ViewRect nr(0, 0, newW, newH);
        rect = nr;
        if (nsView_) {
            [nsView_ setFrameSize:NSMakeSize(newW, newH)];
            [nsView_ setNeedsDisplay:YES];
        }
        if (plugFrame) {
            plugFrame->resizeView(this, &nr);
        }
    }

    void cleanupView() {
        if (ui_ && attached_) {
            ui_->clearResizeCallback(this);
            ui_->stop();
        }
        attached_ = false;
        if (nsView_) {
            [nsView_ stopTimer];
            [nsView_ removeFromSuperview];
            [nsView_ release];
            nsView_ = nil;
        }
    }

    std::shared_ptr<MasterUiController> ui_;
    PDCMasterNSView* nsView_ = nil;
    bool attached_ = false;
};

Steinberg::IPlugView* createMasterView(std::shared_ptr<MasterUiController> uiController) {
    return new MacMasterPlugView(std::move(uiController));
}

} // namespace PdcFixer
