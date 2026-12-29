// macOS display link (see display_link.hpp). Built with ARC.
#import <AppKit/AppKit.h>
#import <QuartzCore/QuartzCore.h>

#include "gpu/display_link.hpp"

#include <atomic>
#include <cstdint>

// Receives the CADisplayLink callbacks on the link's own thread and publishes
// the latest vblank on SDL's clock. The pair is written under a seqlock: the
// reader is the frame loop on the main thread and must never see a vblank from
// one callback paired with a period from another.
@interface TdDisplayLinkTarget : NSObject {
@public
    std::atomic<std::uint32_t> seq;
    std::atomic<std::uint64_t> vblankNs;
    std::atomic<std::uint64_t> periodNs;
    std::atomic<bool> stop;
    std::atomic<bool> finished;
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

        seq.fetch_add(1, std::memory_order_release); // odd: a write is in progress
        vblankNs.store(ticksNow - agoNs, std::memory_order_relaxed);
        periodNs.store(static_cast<std::uint64_t>(period * 1e9 + 0.5), std::memory_order_relaxed);
        seq.fetch_add(1, std::memory_order_release); // even: readable again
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
    id link = nil;   // CADisplayLink, typed id so this builds for macOS 13 targets
    NSThread* thread = nil;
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

        // Its own thread and run loop: on the main one the callbacks only arrive
        // inside SDL_PumpEvents, which is itself paced by this timing.
        NSThread* thread = [[NSThread alloc] initWithBlock:^{
            @autoreleasepool {
                [[NSThread currentThread] setName:@"td-display-link"];
                [link addToRunLoop:[NSRunLoop currentRunLoop] forMode:NSRunLoopCommonModes];
                while (!target->stop.load(std::memory_order_acquire)) {
                    @autoreleasepool {
                        [[NSRunLoop currentRunLoop] runMode:NSDefaultRunLoopMode
                                                 beforeDate:[NSDate dateWithTimeIntervalSinceNow:0.05]];
                    }
                }
                [link invalidate];
                target->finished.store(true, std::memory_order_release);
            }
        }];
        thread.qualityOfService = NSQualityOfServiceUserInteractive;
        [thread start];
        impl_ = new Impl{target, link, thread};
        return true;
    }
    return false;
}

void DisplayLink::stop() {
    if (impl_ == nullptr) return;
    TdDisplayLinkTarget* target = impl_->target;
    target->stop.store(true, std::memory_order_release);
    // The thread owns the link, so let it invalidate on its own run loop. It
    // checks the flag at least every 50 ms; don't hang the client if it doesn't.
    const std::uint64_t deadline = SDL_GetTicksNS() + 500'000'000;
    while (!target->finished.load(std::memory_order_acquire) && SDL_GetTicksNS() < deadline)
        SDL_DelayNS(1'000'000);
    delete impl_;
    impl_ = nullptr;
}

bool DisplayLink::timing(std::uint64_t nowNs, DisplayTiming& out) const noexcept {
    if (impl_ == nullptr) return false;
    TdDisplayLinkTarget* target = impl_->target;
    std::uint64_t vblank = 0;
    std::uint64_t period = 0;
    for (int tries = 0; tries < 4; ++tries) {
        const std::uint32_t before = target->seq.load(std::memory_order_acquire);
        if ((before & 1u) != 0) continue; // a callback is mid-write
        vblank = target->vblankNs.load(std::memory_order_relaxed);
        period = target->periodNs.load(std::memory_order_relaxed);
        if (target->seq.load(std::memory_order_acquire) == before) break;
        period = 0;
    }
    if (period == 0 || (nowNs > vblank && nowNs - vblank > kStaleNs)) return false;
    out.vblankNs = vblank;
    out.periodNs = period;
    return true;
}

} // namespace td::gpu
