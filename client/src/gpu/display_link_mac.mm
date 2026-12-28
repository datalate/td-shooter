// macOS display link (see display_link.hpp). Built with ARC.
#import <AppKit/AppKit.h>
#import <QuartzCore/QuartzCore.h>

#include "gpu/display_link.hpp"

#include <cstdint>

// Receives the CADisplayLink callbacks (on the main run loop) and keeps the
// latest vblank on SDL's clock.
@interface TdDisplayLinkTarget : NSObject {
@public
    std::uint64_t vblankNs;
    std::uint64_t periodNs;
}
- (void)onDisplayLink:(CADisplayLink*)link API_AVAILABLE(macos(14.0));
@end

@implementation TdDisplayLinkTarget
- (void)onDisplayLink:(CADisplayLink*)link {
    if (@available(macOS 14.0, *)) {
        // CADisplayLink times are on CACurrentMediaTime()'s clock; map them onto
        // SDL_GetTicksNS() through the offset between the two clocks right now.
        const CFTimeInterval mediaNow = CACurrentMediaTime();
        const std::uint64_t ticksNow = SDL_GetTicksNS();
        CFTimeInterval period = link.targetTimestamp - link.timestamp;
        if (!(period > 0.0)) period = link.duration;
        if (!(period > 0.0) || period > 0.1) return;
        const CFTimeInterval ago = mediaNow > link.timestamp ? mediaNow - link.timestamp : 0.0;
        const auto agoNs = static_cast<std::uint64_t>(ago * 1e9);
        if (agoNs >= ticksNow) return;
        vblankNs = ticksNow - agoNs;
        periodNs = static_cast<std::uint64_t>(period * 1e9 + 0.5);
    }
}
@end

namespace td::gpu {

namespace {
// No callback for this long (window hidden, minimized, display asleep): stale.
constexpr std::uint64_t kStaleNs = 250'000'000;
} // namespace

struct DisplayLink::Impl {
    TdDisplayLinkTarget* target = nil;
    id link = nil; // CADisplayLink, typed id so this builds for macOS 13 targets
};

DisplayLink::~DisplayLink() { stop(); }

bool DisplayLink::start(SDL_Window* window) {
    stop();
    if (window == nullptr) return false;
    if (@available(macOS 14.0, *)) {
        void* handle = SDL_GetPointerProperty(SDL_GetWindowProperties(window),
                                              SDL_PROP_WINDOW_COCOA_WINDOW_POINTER, nullptr);
        if (handle == nullptr) return false;
        NSWindow* nsWindow = (__bridge NSWindow*)handle;
        NSView* view = nsWindow.contentView;
        if (view == nil) return false;
        TdDisplayLinkTarget* target = [[TdDisplayLinkTarget alloc] init];
        // The view's display link follows whichever display the window is on.
        CADisplayLink* link = [view displayLinkWithTarget:target selector:@selector(onDisplayLink:)];
        if (link == nil) return false;
        [link addToRunLoop:[NSRunLoop mainRunLoop] forMode:NSRunLoopCommonModes];
        impl_ = new Impl{target, link};
        return true;
    }
    return false;
}

void DisplayLink::stop() {
    if (impl_ == nullptr) return;
    [impl_->link invalidate]; // the run loop releases the link (and it its target)
    delete impl_;
    impl_ = nullptr;
}

bool DisplayLink::timing(std::uint64_t nowNs, DisplayTiming& out) const noexcept {
    if (impl_ == nullptr) return false;
    TdDisplayLinkTarget* target = impl_->target;
    const std::uint64_t vblank = target->vblankNs;
    const std::uint64_t period = target->periodNs;
    if (period == 0 || (nowNs > vblank && nowNs - vblank > kStaleNs)) return false;
    out.vblankNs = vblank;
    out.periodNs = period;
    return true;
}

} // namespace td::gpu
