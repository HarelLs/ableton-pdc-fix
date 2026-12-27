#include "pdc_view.h"
#include "public.sdk/source/common/pluginview.h"

#import <Cocoa/Cocoa.h>

#include <cstring>

@interface PDCBadgeNSView : NSView {
    std::shared_ptr<std::atomic<int>> _roleState;
    int _lastRole;
    NSTimer* _timer;
}
- (instancetype)initWithFrame:(NSRect)frame roleState:(std::shared_ptr<std::atomic<int>>)state;
- (void)stopPolling;
@end

@implementation PDCBadgeNSView

- (instancetype)initWithFrame:(NSRect)frame roleState:(std::shared_ptr<std::atomic<int>>)state {
    self = [super initWithFrame:frame];
    if (self) {
        _roleState = state;
        _lastRole = _roleState ? _roleState->load(std::memory_order_relaxed) : 0;
        _timer = [[NSTimer scheduledTimerWithTimeInterval:0.20
                                                   target:self
                                                 selector:@selector(pollRole:)
                                                 userInfo:nil
                                                  repeats:YES] retain];
    }
    return self;
}

- (void)stopPolling {
    if (_timer) {
        [_timer invalidate];
        [_timer release];
        _timer = nil;
    }
}

- (void)dealloc {
    [self stopPolling];
    [super dealloc];
}

- (void)pollRole:(NSTimer*)timer {
    (void)timer;
    if (!_roleState) return;
    int r = _roleState->load(std::memory_order_relaxed);
    if (r != _lastRole) {
        _lastRole = r;
        [self setNeedsDisplay:YES];
    }
}

- (BOOL)isFlipped {
    return YES;
}

- (void)drawRect:(NSRect)dirtyRect {
    (void)dirtyRect;
    NSRect b = self.bounds;

    // Dark studio card background
    [[NSColor colorWithCalibratedRed:0.11 green:0.12 blue:0.15 alpha:1.0] setFill];
    NSRectFill(b);

    int role = _roleState ? _roleState->load(std::memory_order_relaxed) : 0;
    NSString* title = @"End of the chain";
    NSColor* accent = [NSColor colorWithCalibratedRed:0.35 green:0.65 blue:0.98 alpha:1.0]; // Blue
    if (role == 1) {
        title = @"Start of the chain";
        accent = [NSColor colorWithCalibratedRed:0.22 green:0.82 blue:0.56 alpha:1.0]; // Green
    } else if (role == 2) {
        title = @"Master Hub";
        accent = [NSColor colorWithCalibratedRed:0.96 green:0.74 blue:0.24 alpha:1.0]; // Amber
    }

    // Left accent stripe
    [accent setFill];
    NSRectFill(NSMakeRect(0, 0, 6, b.size.height));

    // Subtle border
    [[NSColor colorWithCalibratedRed:0.22 green:0.24 blue:0.30 alpha:1.0] setStroke];
    [NSBezierPath strokeRect:NSInsetRect(b, 0.5, 0.5)];

    // Role title
    NSDictionary* titleAttrs = @{
        NSFontAttributeName: [NSFont boldSystemFontOfSize:14.0],
        NSForegroundColorAttributeName: [NSColor colorWithCalibratedRed:0.95 green:0.96 blue:0.98 alpha:1.0]
    };
    [title drawAtPoint:NSMakePoint(18, 14) withAttributes:titleAttrs];

    // Subtitle
    NSDictionary* subAttrs = @{
        NSFontAttributeName: [NSFont systemFontOfSize:10.5],
        NSForegroundColorAttributeName: [NSColor colorWithCalibratedRed:0.62 green:0.66 blue:0.74 alpha:1.0]
    };
    [@"Controlled by PDCFixer Master" drawAtPoint:NSMakePoint(18, 38) withAttributes:subAttrs];
}

@end

namespace PdcFixer {

static const Steinberg::ViewRect kBadgeRect(0, 0, 240, 68);

class MacBadgePlugView : public Steinberg::CPluginView {
public:
    explicit MacBadgePlugView(std::shared_ptr<std::atomic<int>> roleState)
        : CPluginView(&kBadgeRect), roleState_(std::move(roleState)) {}

    ~MacBadgePlugView() override {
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
        NSView* parentView = static_cast<NSView*>(parent);
        NSRect frame = NSMakeRect(0, 0, 240, 68);
        badgeView_ = [[PDCBadgeNSView alloc] initWithFrame:frame roleState:roleState_];
        [parentView addSubview:badgeView_];
        return CPluginView::attached(parent, type);
    }

    Steinberg::tresult PLUGIN_API removed() override {
        cleanupView();
        return CPluginView::removed();
    }

    Steinberg::tresult PLUGIN_API canResize() override {
        return Steinberg::kResultFalse;
    }

private:
    void cleanupView() {
        if (badgeView_) {
            [badgeView_ stopPolling];
            [badgeView_ removeFromSuperview];
            [badgeView_ release];
            badgeView_ = nil;
        }
    }

    std::shared_ptr<std::atomic<int>> roleState_;
    PDCBadgeNSView* badgeView_ = nil;
};

Steinberg::IPlugView* createBadgeView(std::shared_ptr<std::atomic<int>> roleState) {
    return new MacBadgePlugView(std::move(roleState));
}

} // namespace PdcFixer
