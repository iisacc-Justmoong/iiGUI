#import <AppKit/AppKit.h>
#import <CoreFoundation/CoreFoundation.h>
#import <CoreGraphics/CoreGraphics.h>
#import <QuartzCore/QuartzCore.h>
#include <iiGUI/Host.h>
#include "DisplayPixelsPolicy.h"
#include "InitialWindowPlacement.h"
#include <iiSDKCore/Core/Text/Utf8.h>
#include <iiGUI/DispatchState.h>
#include <iiGUI/HostCommon.h>
#include <iiGUI/HostActivity.h>
#include "HostFailure.h"
#include "HostCallback.h"
#include "HostFileRequests.h"
#include "HostDriverPolicy.h"
#include "WindowForeground.h"
#include "CocoaHostDelegate.h"
#include "CocoaBackingObserver.h"
#include <iiGUI/DesktopCommon.h>
#include <iiGUI/CanvasState.h>
#include <iiGUI/WidgetState.h>
#include <iiGUI/WidgetSurfaceNative.h>
#include <iiGUI/Image.h>
#include <cmath>
#include <cstring>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <thread>

@interface IIGUIAppCommand : NSObject {
@public std::function<void()> invoke;
}
- (void)trigger:(id)sender;
@end
@implementation IIGUIAppCommand
- (void)trigger:(id)sender { (void)sender;if(invoke)invoke(); }
@end

namespace ii::gui {
namespace {
bool valid_size(Size size) {
    return detail::valid_size(size);
}
HostOptions validate(HostOptions options) {
    if (![NSThread isMainThread])
        throw std::invalid_argument("iiGUI Host must be constructed on the process main thread");
    if(options.frame_loop) { if(@available(macOS 14.0,*)) {} else throw std::invalid_argument("Display-synchronized frames require macOS 14+"); }
    return detail::validate_options(std::move(options));
}
NSString* native_text(std::string_view text) {
    return [[NSString alloc] initWithBytes:text.data() length:text.size()
                                 encoding:NSUTF8StringEncoding];
}
std::string native_error(NSException* error) {
    const char* reason = error.reason.UTF8String;
    return reason ? reason : "AppKit exception";
}

// Rasterize the host's original artwork once, without dock overlays. AppKit is
// confined to the owner thread and no native objects escape into the widget tree.
std::shared_ptr<const RasterImage> application_artwork(NSImage* icon) {
    if(!icon)return {};
    @autoreleasepool {
        @try {
            constexpr NSInteger side=128;
            NSBitmapImageRep* bitmap=[[NSBitmapImageRep alloc] initWithBitmapDataPlanes:nullptr
                pixelsWide:side pixelsHigh:side bitsPerSample:8 samplesPerPixel:4 hasAlpha:YES
                isPlanar:NO colorSpaceName:NSDeviceRGBColorSpace bytesPerRow:side*4 bitsPerPixel:32];
            NSGraphicsContext* context=bitmap ? [NSGraphicsContext graphicsContextWithBitmapImageRep:bitmap] : nil;
            if(!context)return {};
            [NSGraphicsContext saveGraphicsState];
            @try {
                [NSGraphicsContext setCurrentContext:context];
                [icon drawInRect:NSMakeRect(0,0,side,side) fromRect:NSZeroRect
                      operation:NSCompositingOperationCopy fraction:1.0];
            } @finally { [NSGraphicsContext restoreGraphicsState]; }
            NSData* data=[bitmap representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
            if(!data.length)return {};
            return png_image({static_cast<const std::uint8_t*>(data.bytes),data.length}).value_or(nullptr);
        } @catch(NSException*) { return {}; }
    }
}

// The immutable iiGUI image remains caller-owned; the returned AppKit image
// owns its copied straight-alpha pixels and is confined to the UI thread.
NSImage* native_indicator_image(const std::shared_ptr<const RasterImage>& source) {
    if (!source) return nil;
    const auto width = source->width(), height = source->height();
    if (!width || !height || source->rgba().size() != static_cast<std::size_t>(width) * height * 4) return nil;
    auto bitmap = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:nil pixelsWide:width pixelsHigh:height
        bitsPerSample:8 samplesPerPixel:4 hasAlpha:YES isPlanar:NO colorSpaceName:NSDeviceRGBColorSpace
        bitmapFormat:NSBitmapFormatAlphaNonpremultiplied bytesPerRow:width * 4 bitsPerPixel:32];
    if (!bitmap || !bitmap.bitmapData) return nil;
    std::memcpy(bitmap.bitmapData, source->rgba().data(), source->rgba().size());
    auto image = [[NSImage alloc] initWithSize:NSMakeSize(width, height)];
    [image addRepresentation:bitmap]; return image;
}

// Posted status actions use this generation instead of retaining a host or a
// retired callback. The owner thread serializes all reads and mutations.
struct IndicatorEpoch final { std::uint64_t revision=0; bool alive=true; };

// Workers may signal while the UI removes its source. The gate holds retained CF
// references and detaches under the same mutex, without retaining the Host.
struct WakeGate final {
    std::mutex mutex;
    CFRunLoopSourceRef source = nullptr;
    CFRunLoopRef loop = nullptr;
    void attach(CFRunLoopSourceRef value) {
        std::lock_guard lock(mutex);
        source = value;
        CFRetain(source);
        loop = CFRunLoopGetMain();
        CFRetain(loop);
    }
    void signal() {
        std::lock_guard lock(mutex);
        if (source) {
            CFRunLoopSourceSignal(source);
            CFRunLoopWakeUp(loop);
        }
    }
    void detach() {
        std::lock_guard lock(mutex);
        if (source) { CFRelease(source); source = nullptr; }
        if (loop) { CFRelease(loop); loop = nullptr; }
    }
    ~WakeGate() { detach(); }
};
}

struct Host::Impl {
    detail::NativeRetirement<Impl> retirement;


    void arm_retirement() {
        retirement.arm([this] {
            auto live=retirement.pin();
            dispatch_async(dispatch_get_main_queue(), ^{
                if (!live) return;
                if (live->phase==Phase::running) live->force_close();
            });
        });
    }
    enum class Phase { created, running, closing, closed };
    explicit Impl(HostOptions value) : options(validate(std::move(value))),
        dispatch(std::make_shared<detail::DispatchState>(options.task_capacity, options.event_loop)),
        gate(std::make_shared<WakeGate>()) {

        state.size = options.size;
        state.title = options.title;
        state.text.clear();
    }

    HostOptions options;
    std::shared_ptr<detail::DispatchState> dispatch;
    std::shared_ptr<PresentationStream> presentations=std::make_shared<PresentationStream>([this](runtime::Task task){return dispatch->loop.post(std::move(task));});
    std::unique_ptr<runtime::FrameLoop> motion_frames;
    std::shared_ptr<MotionPreferences> motion_preferences=std::make_shared<MotionPreferences>();
    std::size_t motion_clients=0;
    std::shared_ptr<WakeGate> gate;
    const std::thread::id owner = std::this_thread::get_id();
    Phase phase = Phase::created;
    HostCallbacks callbacks;runtime::Task display_profile_handler;
    detail::HostActivity activity;
    detail::WindowForeground foreground;
    detail::NativeCallbacks native;
    WindowSnapshot state;
    HostStats statistics;
    detail::CanvasState canvas;
    std::shared_ptr<detail::WidgetState> widgets;
    bool mounting = false;
    detail::HostFailure failure;
    bool draining = false;
    bool opened_delivered = false;
    detail::HostFileRequests pending_files;
    CFRunLoopSourceRef source = nullptr;
    CFRunLoopTimerRef timer = nullptr;
    NSApplication* application = nil;
    NSWindow* window = nil;
    __weak NSView* embedded_parent = nil;
    id external_close_observer = nil, external_resize_observer = nil;
    std::unique_ptr<detail::CocoaBackingObserver> external_backing_observer;
    std::shared_ptr<detail::WidgetState> legacy;
    Widget legacy_text;
    IIGUIHostDelegate* delegate = nil;
    NSMenu* previous_menu = nil;
    NSMutableArray<IIGUIAppCommand*>* menu_commands=nil;
    NSStatusItem* status_item=nil;
    NSStatusItem* status_action_item=nil;
    IIGUIAppCommand* status_command=nil;
    IIGUIAppCommand* status_action_command=nil;
    NSImage* indicator_original_icon=nil;
    // Share a decoded snapshot across alerts belonging to this host only.
    std::shared_ptr<const RasterImage> alert_artwork;
    NSString* indicator_original_badge=nil;
    bool indicator_saved=false;
    std::shared_ptr<IndicatorEpoch> indicator_epoch=std::make_shared<IndicatorEpoch>();
    NSSavePanel* file_panel=nil;
    bool secondary=false, application_driver=false, external_application=false, embedded=false;
    Impl* parent=nullptr;
    std::vector<Impl*> children;
    CADisplayLink* display_link = nil;
    std::optional<runtime::TickToken> present_tick;
    std::optional<double> display_origin;
    runtime::Clock::time_point frame_origin{};
    double previous_target=0;

    runtime::FrameLoop* frames() const { return options.frame_loop?options.frame_loop:motion_frames.get(); }
    detail::WidgetFrameHooks frame_hooks() {
        return {
            .frames=[this]()->core::Result<runtime::FrameLoop*> {
                if(@available(macOS 14.0,*)) {} else return core::fail(core::ErrorCode::unsupported,"Native widget motion requires macOS 14+");
                if(!frames())motion_frames=std::make_unique<runtime::FrameLoop>(dispatch->loop);
                if(auto result=reserve_present();!result)return std::unexpected(result.error());
                return frames();
            },
            .activity=[this](bool active) {
                if(active)++motion_clients;else if(motion_clients)--motion_clients;
                if(!draining)guard([&]{refresh_frames();});
            },
            .preferences=motion_preferences,
            .renderer=options.renderer,
            .events=[this]()->core::Result<runtime::EventLoop*>{return &dispatch->loop;},.presentations=presentations,
            .transparent_background=embedded,
            .application_icon=[this] {
                if(!alert_artwork)alert_artwork=application_artwork(
                    indicator_saved ? indicator_original_icon : application.applicationIconImage);
                return alert_artwork;
            }
        };
    }
    void refresh_frames() {
        if(phase!=Phase::running || !opened_delivered)return;
        if(options.frame_loop || motion_clients)start_frames();
        else if(display_link)stop_frames();
    }

    core::Result<void> reserve_present() {
        if(present_tick)return {};
        auto present=frames()->add([this](const auto&) {
            if(phase!=Phase::running)return;
            canvas.flush(state.backing_scale,state.size.height);
            if(widgets)dispatch->event([&]{widgets->present();});
            if(legacy)dispatch->event([&]{legacy->present();});
        },{.phase=runtime::FramePhase::present,.clock=runtime::TickClock::unscaled,.enabled=false});
        if(!present)return std::unexpected(present.error());
        present_tick=*present;return {};
    }
    void stop_frames(bool retire=false) {
        [display_link invalidate];display_link=nil;
        if(present_tick) {
            if(retire){(void)frames()->remove(*present_tick);present_tick.reset();}
            else (void)frames()->set_enabled(*present_tick,false);
        }
        if(widgets)widgets->set_frame_paced(false);
        if(legacy)legacy->set_frame_paced(false);
        statistics.display_synced=false;
    }
    void start_frames() {
        if(!frames() || display_link) return;
        if(@available(macOS 14.0,*)) {
            if(auto result=reserve_present();!result)throw std::runtime_error("Frame loop requires a presentation callback slot: "+result.error().message);
            if(auto result=frames()->set_enabled(*present_tick,true);!result)throw std::runtime_error(result.error().message);
            if(!options.frame_loop){display_origin.reset();frames()->reset_clock();}
            display_link=[window.contentView displayLinkWithTarget:delegate selector:@selector(displayFrame:)];
            if(!display_link) throw std::runtime_error("Cannot create native display frame source");
            [display_link addToRunLoop:NSRunLoop.mainRunLoop forMode:NSRunLoopCommonModes];
            if(widgets)widgets->set_frame_paced(true);
            if(legacy)legacy->set_frame_paced(true);
            statistics.display_synced=true;
        }
    }
    void display_frame(double target,double interval) noexcept {
        if(phase!=Phase::running || !opened_delivered || draining || !frames()) return;
        guard([&] {
            struct Reset final { bool& v;~Reset(){v=false;} } reset{draining};draining=true;
            if(!std::isfinite(target) || !std::isfinite(interval) || interval<=0) throw std::runtime_error("Invalid native display timestamp");
            if(!display_origin || target<previous_target) {
                const bool rebase=display_origin.has_value();display_origin=target;frame_origin=runtime::Clock::now();
                if(rebase) frames()->reset_clock(frame_origin);
            }
            previous_target=target;
            const auto now=frame_origin+std::chrono::duration_cast<runtime::Clock::duration>(std::chrono::duration<double>(target-*display_origin));
            statistics.display_interval=std::chrono::duration_cast<runtime::Clock::duration>(std::chrono::duration<double>(interval));
            if(!secondary)dispatch->loop.poll(options.budget);
            if(phase!=Phase::running) return;
            ++statistics.display_callbacks;
            (void)frames()->step(now);
            if(phase==Phase::running && dispatch->loop.state()==runtime::LoopState::stopped) { force_close();return; }
            if(phase==Phase::running) {
                refresh_frames();
                arm_timer();
            }
        });
    }

    bool on_owner() const noexcept { return owner == std::this_thread::get_id(); }
    void clear_legacy() { if(legacy) { legacy->close(); legacy.reset(); legacy_text={}; } }
    core::Result<void> show_legacy_text() {
        if(!legacy) {
            auto replacement=std::make_shared<detail::WidgetState>([this](runtime::Task task) { guard([&] { if(phase==Phase::running) dispatch->event(task); }); },WidgetAppearance{},frame_hooks());
            auto root=replacement->add(WidgetKind::vertical_stack,{},"iiGUI.legacy.root",{.padding=28},{},{},{});
            if(!root) return std::unexpected(root.error());
            auto text=replacement->add(WidgetKind::label,*root,"iiGUI.legacy.text",{},{.text=state.text,.font_size=17},{},{});
            if(!text) return std::unexpected(text.error());
            if(auto r=replacement->attach((__bridge void*)native_parent(), detail::make_native_widget_surface);!r) return r;
            replacement->set_frame_paced(display_link!=nil || options.frame_loop!=nullptr);
            legacy_text=*text; legacy=std::move(replacement);
        }
        return legacy_text.set_text(state.text);
    }
    core::Result<void> ready() const {
        if (!on_owner()) return core::fail(core::ErrorCode::wrong_executor, "GUI access requires the owning main thread");
        if (phase != Phase::running) return core::fail(core::ErrorCode::closed, "GUI window is not open");
        return {};
    }
    void remember_failure(std::string message, std::exception_ptr cause = {}) {
        if (!failure) failure = core::Error{core::ErrorCode::failed, std::move(message), cause};
    }
    NSView* native_parent() const { return embedded ? embedded_parent : window.contentView; }
    void update_snapshot() {
        if (!window) return;
        NSView* parent=native_parent();if(!parent)return;
        auto size = parent.bounds.size;
        state.size = {size.width, size.height};
        state.backing_scale = window.backingScaleFactor;
        state.visible = window.visible;
    }
    void stop_application() {
        if(secondary || external_application)return;
        [application stop:nil];
        // stop: is observed by NSApplication after nextEvent returns.
        NSEvent* wake = [NSEvent otherEventWithType:NSEventTypeApplicationDefined
            location:NSZeroPoint modifierFlags:0 timestamp:0 windowNumber:0
            context:nil subtype:0 data1:0 data2:0];
        [application postEvent:wake atStart:YES];
        CFRunLoopWakeUp(CFRunLoopGetMain());
    }
    void force_close() noexcept {
        @try {
            if (phase == Phase::running) {
                if(embedded){did_close();return;}
                [window close];
                // An unmapped driver has no visible window-close transition to
                // rely on. Complete its teardown if AppKit did not notify it.
                if (application_driver && phase == Phase::running) did_close();
            }
            else if (phase == Phase::closed) stop_application();
        } @catch (NSException* error) {
            remember_failure(native_error(error));
            phase = Phase::closed;
            dispatch->retire();
            if(!secondary)dispatch->loop.request_stop();
            stop_application();
        }
    }
    template<class Work> void guard(Work&& work) noexcept {
        @try {
            try { work(); }
            catch (...) {
                remember_failure("iiGUI callback failed", std::current_exception());
                force_close();
            }
        } @catch (NSException* error) {
            remember_failure(native_error(error));
            force_close();
        }
    }
    Impl* primary_host() noexcept {
        auto* host = this;
        while (host->parent) host = host->parent;
        return host;
    }
    void forget_foreground_window() noexcept {
        if (!secondary || !parent) return;
        auto* primary = primary_host();
        if (primary->phase != Phase::running) return;
        primary->guard([&] { primary->foreground.remove_window(this); primary->gate->signal(); });
    }
    void did_close() noexcept {
        if (phase == Phase::closed || phase == Phase::closing) return;
        phase = Phase::closing;
        activity.close();
        if (secondary) forget_foreground_window();
        else foreground.close();
        pending_files.clear();
        auto descendants=children;for(auto* child:descendants)child->force_close();children.clear();
        if(file_panel){[file_panel cancel:nil];file_panel=nil;}
        stop_frames(true);
        dispatch->retire();
        if(!secondary)dispatch->loop.request_stop();
        canvas.clear();
        clear_legacy();
        if (widgets) { widgets->close(); widgets.reset(); }
        if(!embedded)[window orderOut:nil];
        update_snapshot();
        state.visible = false;
        state.closed = true;presentations->close();
        phase = Phase::closed;
        if(external_application){
            auto callback=std::move(callbacks.closed);
            auto failure_handler=failure.handler_snapshot();
            // A close can arrive from a task currently executing in our own
            // Core pump. HostLoop must not be destroyed until that task exits.
            // Keep the host in closing state until the deferred teardown.
            phase=Phase::closing;
            auto keep=retirement.pin();
            dispatch_async(dispatch_get_main_queue(), ^{
                keep->cleanup();
                try { if(callback)callback(); }
                catch (...) {
                    try { if(failure_handler)failure_handler({core::ErrorCode::failed,"External host close callback failed",std::current_exception()}); }
                    catch (...) {}
                }
            });
            return;
        }
        if(secondary){
            auto notify=std::move(callbacks.closed);
            cleanup();
            if(notify)notify(); // Only signals the reserved parent task.
            return;
        }
        guard([&] { if (callbacks.closed) callbacks.closed(); });
        stop_application();
    }
    bool may_close() noexcept {
        if (phase != Phase::running) return true;
        bool accepted = true;
        @try {
            try { accepted = !callbacks.close_requested || callbacks.close_requested(); }
            catch (...) { remember_failure("iiGUI close callback failed", std::current_exception()); }
        } @catch (NSException* error) { remember_failure(native_error(error)); }
        return accepted;
    }
    void close_by_request() noexcept {
        if (phase != Phase::running) return;
        if (embedded) {
            if(may_close())did_close();
        } else if (application_driver) {
            if (may_close()) force_close();
        } else guard([&] { [window performClose:nil]; });
    }
    void discard_timer() {
        if (timer) { CFRunLoopTimerInvalidate(timer); CFRelease(timer); timer = nullptr; }
    }
    void arm_timer() {
        discard_timer();
        if (phase != Phase::running || secondary) return;
        const auto next = dispatch->loop.next_deadline();
        if (!next) return;
        const auto remaining = *next - runtime::Clock::now();
        if (remaining <= runtime::Clock::duration::zero()) {
            gate->signal();
            return;
        }
        CFRunLoopTimerContext context{};
        context.info = this;
        const double seconds = std::chrono::duration<double>(remaining).count();
        timer = CFRunLoopTimerCreate(kCFAllocatorDefault, CFAbsoluteTimeGetCurrent()+seconds,
            0, 0, 0, [](CFRunLoopTimerRef fired, void* info) {
                auto& host = *static_cast<Impl*>(info);
                ++host.statistics.timer_wakes;
                if (host.timer == fired) { host.timer = nullptr; CFRelease(fired); }
                host.drain();
            }, &context);
        if (!timer) throw std::runtime_error("Cannot create GUI deadline timer");
        CFRunLoopAddTimer(CFRunLoopGetMain(), timer, kCFRunLoopCommonModes);
    }
    void drain() noexcept {
        if (phase != Phase::running || draining) return;
        guard([&] {
            struct Reset final { bool& value; ~Reset() { value = false; } } reset{draining};
            draining = true;
            ++statistics.dispatches;
            if (!opened_delivered) {
                opened_delivered = true;
                detail::deliver_host_opened(callbacks.opened);
                if (phase == Phase::running) { activity.open(); if (!secondary) foreground.open(); }
            }
            if (phase == Phase::running) dispatch->event([&]{activity.deliver();});
            if (phase == Phase::running && !secondary) dispatch->event([&]{foreground.deliver();});
            if(phase==Phase::running&&!pending_files.empty()){
                if(callbacks.files_opened){
                    auto failure=pending_files.deliver(callbacks.files_opened,[this]{if(phase==Phase::running)gate->signal();});
                    if(failure)(void)dispatch->producer.report_failure(std::move(failure));
                }
                else pending_files.clear();
            }
            if (phase == Phase::running&&!secondary) dispatch->loop.poll(options.budget);
            if (phase == Phase::running && dispatch->loop.state()==runtime::LoopState::stopped) force_close();
            if (phase == Phase::running) {
                refresh_frames();
                if(!display_link) canvas.flush(state.backing_scale, state.size.height);
            }
            arm_timer();
        });
    }
    void open_native() {
        native.resize = [this] {
            if (phase != Phase::running) return;
            guard([&] {
                const auto previous_size=state.size;
                const auto previous_scale=state.backing_scale;
                update_snapshot();
                if(state.size==previous_size&&state.backing_scale==previous_scale)return;
                canvas.dirty = true;
                gate->signal();
                if (opened_delivered && callbacks.resized) callbacks.resized(state.size);
            });
        };
        native.backing_changed = [this] {
            if (phase != Phase::running) return;
            guard([&] {
                const auto previous_size=state.size;
                const auto previous_scale=state.backing_scale;
                update_snapshot();
                canvas.dirty=true;gate->signal();
                if (opened_delivered && callbacks.resized &&
                    (state.size!=previous_size || state.backing_scale!=previous_scale)) callbacks.resized(state.size);
                if (opened_delivered && display_profile_handler) dispatch->event(display_profile_handler);
            });
        };
        native.display_profile_changed = [this] {
            if (phase==Phase::running && opened_delivered) guard([&] {
                if (display_profile_handler) dispatch->event(display_profile_handler);
            });
        };
        native.may_close = [this] { return may_close(); };
        native.did_close = [this] { guard([&] { did_close(); }); };
        native.request_close = [this] { close_by_request(); };
        native.frame = [this](double target,double interval) { display_frame(target,interval); };
        native.files = [this](std::vector<std::string> paths){bool accepted=false;guard([&]{if(phase==Phase::running&&callbacks.files_opened&&pending_files.admit(std::move(paths))){accepted=true;gate->signal();}});return accepted;};
        native.activity = [this](bool value){guard([&]{if(!secondary && phase==Phase::running){activity.observe(value);gate->signal();}});};
        native.application_hidden = [this](bool value){guard([&]{if(!secondary && phase==Phase::running){foreground.set_hidden(value);gate->signal();}});};
        native.window_visible = [this](bool value){
            if(phase!=Phase::running)return;
            auto* primary=primary_host();
            primary->guard([&]{if(primary->phase==Phase::running){primary->foreground.set_window_visible(this,value);primary->gate->signal();}});
        };
        delegate = [IIGUIHostDelegate new];
        delegate->callbacks = &native;
        if(!secondary && !external_application){
        application.delegate = delegate;
        [application setActivationPolicy:NSApplicationActivationPolicyRegular];

        previous_menu = application.mainMenu;
        NSMenu* menu = [NSMenu new];
        NSMenuItem* root = [NSMenuItem new];
        NSMenu* app_menu = [NSMenu new];
        NSString* app_name = [NSBundle.mainBundle objectForInfoDictionaryKey:@"CFBundleName"];
        if (!app_name.length) app_name = NSProcessInfo.processInfo.processName;
        NSMenuItem* quit = [[NSMenuItem alloc] initWithTitle:[@"Quit " stringByAppendingString:app_name]
            action:@selector(requestQuit:) keyEquivalent:@"q"];
        quit.target = delegate;
        [app_menu addItem:quit];
        root.submenu = app_menu;
        [menu addItem:root];
        application.mainMenu = menu;
        }

        if(embedded){
            NSView* parent=embedded_parent;
            if(!parent || !parent.window)throw std::runtime_error("External parent view is detached");
            window=parent.window;
            auto* owner=this;auto center=NSNotificationCenter.defaultCenter;
            external_close_observer=[center addObserverForName:NSWindowWillCloseNotification object:window queue:nil usingBlock:^(NSNotification*) {
                owner->guard([&]{owner->did_close();});
            }];
            external_resize_observer=[center addObserverForName:NSWindowDidResizeNotification object:window queue:nil usingBlock:^(NSNotification*) {
                if(owner->native.resize)owner->native.resize();
            }];
            if(!external_close_observer || !external_resize_observer)throw std::runtime_error("Cannot observe the external window");
            external_backing_observer=std::make_unique<detail::CocoaBackingObserver>(center,window,[owner] {
                if(owner->native.backing_changed)owner->native.backing_changed();
            });
        } else {
        const auto style=NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                         NSWindowStyleMaskResizable | NSWindowStyleMaskMiniaturizable |
                         (options.chrome==WindowChrome::custom ? NSWindowStyleMaskFullSizeContentView : 0);
        window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, options.size.width, options.size.height)
            styleMask:style
            backing:NSBackingStoreBuffered defer:NO];
        window.releasedWhenClosed = NO;
        window.title = native_text(state.title);
        if(options.chrome==WindowChrome::custom) {
            window.titleVisibility=NSWindowTitleHidden;
            window.titlebarAppearsTransparent=YES;
        }
        window.contentMinSize = NSMakeSize(options.minimum_size.width, options.minimum_size.height);
        window.delegate = delegate;
        // AppKit's implicit centering follows the window's initial screen,
        // which may be a secondary display. Only the primary host selects
        // the menu-bar display; child windows keep their existing behavior.
        NSScreen* primary = !secondary ? NSScreen.screens.firstObject : nil;
        if (primary) {
            const auto area = primary.visibleFrame;
            const auto size = window.frame.size;
            const auto origin = detail::initial_window_origin(
                {area.origin.x, area.origin.y, area.size.width, area.size.height},
                {size.width, size.height});
            [window setFrameOrigin:NSMakePoint(origin.x, origin.y)];
        } else {
            [window center];
        }
        }

        CFRunLoopSourceContext context{};
        context.info = this;
        context.perform = [](void* info) { static_cast<Impl*>(info)->drain(); };
        source = CFRunLoopSourceCreate(kCFAllocatorDefault, 0, &context);
        if (!source) throw std::runtime_error("Cannot create native UI wake source");
        CFRunLoopAddSource(CFRunLoopGetMain(), source, kCFRunLoopCommonModes);
        gate->attach(source);
        if(!secondary)dispatch->connect([wake=gate]() noexcept { wake->signal(); });
        phase=Phase::running;arm_retirement();
        const bool show_window = !embedded && detail::show_native_window(application_driver);
        if (show_window) {
            [window makeKeyAndOrderFront:nil];
            [application activateIgnoringOtherApps:YES];
        }
        if(!secondary){activity.observe(application.active);foreground.set_hidden(application.hidden);}
        if(show_window){auto* primary=primary_host();primary->foreground.open_window(this,!window.miniaturized);primary->gate->signal();}
        update_snapshot();
        gate->signal();
    }
    void cleanup() {
        const auto keep=retirement.finish();
        indicator_epoch->alive=false; ++indicator_epoch->revision;
        if(status_item){[NSStatusBar.systemStatusBar removeStatusItem:status_item];status_item=nil;}
        if(status_action_item){[NSStatusBar.systemStatusBar removeStatusItem:status_action_item];status_action_item=nil;}
        status_command=nil; status_action_command=nil;
        if(indicator_saved && application){application.applicationIconImage=indicator_original_icon;application.dockTile.badgeLabel=indicator_original_badge;}
        indicator_original_icon=nil; indicator_original_badge=nil; indicator_saved=false;
        activity.close();
        if (secondary) forget_foreground_window();
        else foreground.close();
        pending_files.clear();
        auto descendants=children;for(auto* child:descendants)child->force_close();children.clear();
        if(file_panel){[file_panel cancel:nil];file_panel=nil;}
        external_backing_observer.reset();
        if(external_close_observer){[NSNotificationCenter.defaultCenter removeObserver:external_close_observer];external_close_observer=nil;}
        if(external_resize_observer){[NSNotificationCenter.defaultCenter removeObserver:external_resize_observer];external_resize_observer=nil;}
        stop_frames(true);
        dispatch->retire();
        if(!secondary)dispatch->loop.request_stop();
        if (auto detached=dispatch->disconnect(); !detached)
            remember_failure(detached.error().message,detached.error().cause);
        gate->detach();
        discard_timer();
        canvas.clear();
        if (widgets) { widgets->close(); widgets.reset(); }
        if (source) {
            CFRunLoopSourceInvalidate(source);
            CFRelease(source);
            source = nullptr;
        }
        if (window && !embedded) {
            window.delegate = nil;
            [window orderOut:nil];
            [window close];
        }
        if (application.delegate == delegate) application.delegate = nil;
        if(!secondary && !external_application)application.mainMenu = previous_menu;
        menu_commands=nil;
        if(parent){std::erase(parent->children,this);parent=nullptr;}
        if (delegate) delegate->callbacks = nullptr;
        callbacks = {};
        native = {};
        clear_legacy();
        window = nil;
        delegate = nil;
        previous_menu = nil;
        application = nil;
        state.visible = false;
        state.closed = true;presentations->close();
        phase = Phase::closed;
    }
};

core::Result<std::shared_ptr<PresentationSource>> Host::presentation_source() const {
    if(!is_ui_thread())return core::fail(core::ErrorCode::wrong_executor,"Presentation source requires host owner");
    return std::static_pointer_cast<PresentationSource>(impl_->presentations);
}
Host::Host(HostOptions options) : impl_(std::make_shared<Impl>(std::move(options))) {impl_->retirement.bind(impl_.pin());}
Host::~Host() {
    impl_->dispatch->retire();
    if(impl_->retirement.request())return;
    // Idle or already detached. No native operation is permitted on a
    // foreign thread and a borrowed event loop belongs to its caller.
    impl_->presentations->close();
    if(impl_->dispatch->owned_loop)impl_->dispatch->loop.request_stop();
    impl_->gate->detach();
}
UiExecutor Host::executor() const noexcept { return UiExecutor(impl_->dispatch); }
bool Host::is_ui_thread() const noexcept { return impl_->on_owner(); }
core::Result<void> Host::set_application_driver(bool enabled) {
    if (!is_ui_thread()) return core::fail(core::ErrorCode::wrong_executor, "Application driver requires the owner thread");
    if (impl_->phase != Impl::Phase::created) return core::fail(core::ErrorCode::busy, "Application driver must be configured before run");
    if (enabled && impl_->options.frame_loop) return core::fail(core::ErrorCode::invalid_argument, "A hidden application driver cannot own a window frame loop");
    impl_->application_driver = enabled;
    return {};
}
core::Result<void> Host::set_application_activity_handler(std::function<void(bool)> handler) {
    if (!is_ui_thread()) return core::fail(core::ErrorCode::wrong_executor,"Application activity requires the host owner thread");
    if (impl_->phase != Impl::Phase::created) return core::fail(core::ErrorCode::busy,"Application activity must be configured before run");
    impl_->activity.set_handler(std::move(handler)); return {};
}
core::Result<void> Host::set_application_foreground_handler(std::function<void(bool)> handler) {
    if (!is_ui_thread()) return core::fail(core::ErrorCode::wrong_executor, "Application foreground requires the host owner thread");
    if (impl_->phase != Impl::Phase::created) return core::fail(core::ErrorCode::busy, "Application foreground must be configured before run");
    impl_->foreground.set_handler(std::move(handler)); return {};
}
core::Result<void> Host::set_display_profile_handler(runtime::Task handler) {
    if (!is_ui_thread()) return core::fail(core::ErrorCode::wrong_executor,"Display profile notifications require the host owner thread");
    if (impl_->phase==Impl::Phase::closed) return core::fail(core::ErrorCode::closed,"The host is closed");
    impl_->display_profile_handler=std::move(handler);
    return {};
}
core::Result<void> Host::set_failure_handler(std::function<void(const core::Error&)> handler) {
    if (!is_ui_thread()) return core::fail(core::ErrorCode::wrong_executor, "Host failure handling requires the owner thread");
    if (impl_->phase != Impl::Phase::created) return core::fail(core::ErrorCode::busy, "Host failure handling must be configured before run or show");
    impl_->failure.set_handler(std::move(handler));
    return {};
}
core::Result<void> Host::run(HostCallbacks callbacks) {
    const auto impl_=this->impl_.pin();
    if (!is_ui_thread()) return core::fail(core::ErrorCode::wrong_executor, "Host::run requires the main thread");
    if (impl_->phase != Impl::Phase::created)
        return core::fail(impl_->phase == Impl::Phase::running ? core::ErrorCode::busy : core::ErrorCode::closed,
                          "Host::run is single use and cannot reenter");
    @autoreleasepool {
        NSApplication* application = NSApplication.sharedApplication;
        if (application.running || application.delegate)
            return core::fail(core::ErrorCode::busy, "iiGUI requires ownership of the standalone application host");
        impl_->application = application;
        impl_->callbacks=impl_->dispatch->protect(std::move(callbacks));
        @try {
            try {
                impl_->open_native();
                [application run];
                if (impl_->phase == Impl::Phase::running) {
                    impl_->remember_failure("Native application loop stopped before its window closed");
                    impl_->force_close();
                }
            } catch (...) {
                impl_->remember_failure("Cannot run native GUI host", std::current_exception());
                impl_->force_close();
            }
        } @catch (NSException* error) {
            impl_->remember_failure(native_error(error));
            impl_->force_close();
        }
        impl_->cleanup();
    }
    if (impl_->failure) return std::unexpected(*impl_->failure);
    return {};
}
core::Result<void> Host::show_external(HostCallbacks callbacks) {
    if(!is_ui_thread())return core::fail(core::ErrorCode::wrong_executor,"External host requires the main thread");
    if(impl_->phase!=Impl::Phase::created)return core::fail(core::ErrorCode::busy,"External host is single use");
    if(impl_->options.event_loop || impl_->options.frame_loop)
        return core::fail(core::ErrorCode::invalid_argument,"External host requires its own event pump");
    if(impl_->activity.has_handler() || impl_->foreground.has_handler())
        return core::fail(core::ErrorCode::invalid_argument,"The external application owns lifecycle notifications");
    @autoreleasepool {
        NSApplication* application=NSApplication.sharedApplication;
        if(!application.running)return core::fail(core::ErrorCode::closed,"The external application event loop is not running");
        impl_->external_application=true;
        impl_->application=application;
        impl_->callbacks=impl_->dispatch->protect(std::move(callbacks));
        @try {
            try { impl_->open_native(); }
            catch (...) { impl_->cleanup(); return core::fail(core::ErrorCode::failed,"Cannot open external host window",std::current_exception()); }
        } @catch(NSException* error) {
            const auto message=native_error(error);impl_->cleanup();return core::fail(core::ErrorCode::failed,message);
        }
    }
    return {};
}
core::Result<void> Host::attach_external(void* native_parent,HostCallbacks callbacks) {
    if(!is_ui_thread())return core::fail(core::ErrorCode::wrong_executor,"External surface requires the main thread");
    if(impl_->phase!=Impl::Phase::created)return core::fail(core::ErrorCode::busy,"External host is single use");
    if(!native_parent)return core::fail(core::ErrorCode::invalid_argument,"External parent view is required");
    if(impl_->application_driver || impl_->options.event_loop || impl_->options.frame_loop)
        return core::fail(core::ErrorCode::invalid_argument,"External surface requires its own event pump");
    if(impl_->options.renderer==Renderer::vulkan)
        return core::fail(core::ErrorCode::unsupported,"Embedded surfaces require the transparent native renderer");
    if(impl_->activity.has_handler() || impl_->foreground.has_handler())
        return core::fail(core::ErrorCode::invalid_argument,"The external application owns lifecycle notifications");
    @autoreleasepool {
        NSApplication* application=NSApplication.sharedApplication;
        if(!application.running)return core::fail(core::ErrorCode::closed,"The external application event loop is not running");
        NSView* parent=(__bridge NSView*)native_parent;
        if(![parent isKindOfClass:NSView.class] || !parent.window)
            return core::fail(core::ErrorCode::invalid_argument,"External parent must be a view attached to a window");
        impl_->external_application=true;impl_->embedded=true;impl_->embedded_parent=parent;
        // Vulkan swapchains can select opaque composition. Use Metal for the
        // borrowed window and let the owner fall back if it is unavailable.
        impl_->options.renderer=Renderer::native;
        impl_->application=application;impl_->callbacks=impl_->dispatch->protect(std::move(callbacks));
        @try {
            try { impl_->open_native(); }
            catch (...) { impl_->cleanup(); return core::fail(core::ErrorCode::failed,"Cannot attach external host surface",std::current_exception()); }
        } @catch(NSException* error) {
            const auto message=native_error(error);impl_->cleanup();return core::fail(core::ErrorCode::failed,message);
        }
    }
    return {};
}
core::Result<void> Host::external_parent_resized() {
    if (auto ready=impl_->ready();!ready) return ready;
    if (!impl_->embedded) return core::fail(core::ErrorCode::invalid_argument,"An attached external surface is required");
    if (!impl_->embedded_parent || !impl_->embedded_parent.window)
        return core::fail(core::ErrorCode::closed,"The external parent view is detached");
    if (impl_->native.resize) impl_->native.resize();
    return {};
}
core::Result<void> Host::show(Host& parent,HostCallbacks callbacks){
    if(!is_ui_thread()||!parent.is_ui_thread())return core::fail(core::ErrorCode::wrong_executor,"Secondary windows require the owning main thread");
    if(impl_->application_driver)return core::fail(core::ErrorCode::invalid_argument,"An application driver cannot be a secondary window");
    if(this==&parent||impl_->phase!=Impl::Phase::created)return core::fail(core::ErrorCode::busy,"Secondary windows are single use");
    if(impl_->activity.has_handler()||impl_->foreground.has_handler())return core::fail(core::ErrorCode::invalid_argument,"Application lifecycle belongs to the primary host");
    if(auto ready=parent.impl_->ready();!ready)return ready;
    if(impl_->options.event_loop&&impl_->options.event_loop!=&parent.impl_->dispatch->loop)return core::fail(core::ErrorCode::invalid_argument,"Secondary windows must share their parent's EventLoop");
    if(impl_->options.frame_loop)return core::fail(core::ErrorCode::invalid_argument,"A secondary window manages its own display cadence");
    if(auto reserved=detail::reserve_child_close(parent.impl_->dispatch,callbacks.closed);!reserved)return reserved;
    impl_->dispatch->retire();impl_->dispatch=std::make_shared<detail::DispatchState>(impl_->options.task_capacity,&parent.impl_->dispatch->loop);
    impl_->options.event_loop=&parent.impl_->dispatch->loop;impl_->secondary=true;impl_->parent=parent.impl_.get();
    impl_->application=parent.impl_->application;impl_->callbacks=impl_->dispatch->protect(std::move(callbacks));parent.impl_->children.push_back(impl_.get());
    try{impl_->open_native();}catch(...){impl_->cleanup();return core::fail(core::ErrorCode::failed,"Cannot open secondary window",std::current_exception());}
    return {};
}
core::Result<void> Host::choose_file(FileDialogOptions options,FileDialogCompletion completion){
    if(auto ready=impl_->ready();!ready)return ready;
    if(!completion||!detail::valid_dialog(options))return core::fail(core::ErrorCode::invalid_argument,"Invalid file dialog options");
    if(impl_->file_panel&&impl_->file_panel.sheetParent)return core::fail(core::ErrorCode::busy,"A file dialog is already open");
    auto delivery=detail::reserve_file_dialog(impl_->dispatch,std::move(completion));
    if(!delivery)return std::unexpected(delivery.error());
    NSSavePanel* panel=options.mode==FileDialogMode::save?NSSavePanel.savePanel:NSOpenPanel.openPanel;
    if(!panel)return core::fail(core::ErrorCode::failed,"Cannot create file panel");
    if(options.mode!=FileDialogMode::save){auto open=(NSOpenPanel*)panel;open.canChooseFiles=options.mode==FileDialogMode::open;open.canChooseDirectories=options.mode==FileDialogMode::directory;open.allowsMultipleSelection=options.multiple;}
    panel.title=native_text(options.title);panel.nameFieldStringValue=native_text(options.filename);panel.canCreateDirectories=YES;
    if(!options.initial_directory.empty())panel.directoryURL=[NSURL fileURLWithPath:native_text(options.initial_directory)];
    NSMutableArray<NSString*>* types=[NSMutableArray new];for(const auto& filter:options.filters)for(const auto& ext:filter.extensions)[types addObject:native_text(ext)];
    if(types.count)panel.allowedFileTypes=types;
    impl_->file_panel=panel;
    const auto weak=std::weak_ptr(impl_.pin());
    const auto reply=std::move(*delivery);
    @try {
        [panel beginSheetModalForWindow:impl_->window completionHandler:^(NSModalResponse response){
            auto owner=weak.lock();
            if(!owner||!owner->dispatch->accepting.load())return;
            owner->file_panel=nil;
            try {
                FileDialogSelection result{.canceled=response!=NSModalResponseOK};
                if(!result.canceled){
                    NSArray<NSURL*>* urls=[panel isKindOfClass:NSOpenPanel.class]
                        ? ((NSOpenPanel*)panel).URLs : (panel.URL ? @[panel.URL] : @[]);
                    for(NSURL* url in urls) {
                        const auto* path=url.isFileURL ? url.path.UTF8String : nullptr;
                        if(!path || !*path) {
                            reply(core::fail(core::ErrorCode::invalid_argument,"Invalid file panel path"));
                            return;
                        }
                        result.paths.emplace_back(path);
                    }
                }
                reply(std::move(result));
            } catch (...) {
                reply(core::fail(core::ErrorCode::failed,"File panel result failed",std::current_exception()));
            }
        }];
    } @catch(NSException* error) {
        impl_->file_panel=nil;
        return core::fail(core::ErrorCode::failed,native_error(error));
    }
    return {};
}
core::Result<void> Host::window_action(WindowAction action){
    if(auto ready=impl_->ready();!ready)return ready;
    if(impl_->embedded)return core::fail(core::ErrorCode::invalid_argument,"The owning application controls its window");
    switch(action){
    case WindowAction::restore:[impl_->window deminiaturize:nil];if(impl_->window.zoomed)[impl_->window zoom:nil];[impl_->window makeKeyAndOrderFront:nil];break;
    case WindowAction::minimize:[impl_->window miniaturize:nil];break;
    case WindowAction::maximize:if(!impl_->window.zoomed)[impl_->window zoom:nil];break;
    case WindowAction::toggle_maximize:[impl_->window zoom:nil];break;
    case WindowAction::toggle_fullscreen:[impl_->window toggleFullScreen:nil];break;
    case WindowAction::raise:[impl_->window deminiaturize:nil];[impl_->window makeKeyAndOrderFront:nil];[impl_->application activateIgnoringOtherApps:YES];break;
    default:return core::fail(core::ErrorCode::invalid_argument,"Invalid window action");}
    return {};
}
core::Result<void> Host::begin_window_drag(){
    if(auto ready=impl_->ready();!ready)return ready;
    if(impl_->embedded || impl_->options.chrome!=WindowChrome::custom)
        return core::fail(core::ErrorCode::unsupported,"Window drag requires owned custom chrome");
    NSEvent* event=impl_->application.currentEvent;
    if(!event || event.type!=NSEventTypeLeftMouseDown || event.window!=impl_->window)
        return core::fail(core::ErrorCode::invalid_argument,"Window drag requires the current primary mouse-down event");
    [impl_->window performWindowDragWithEvent:event];
    // AppKit hands this gesture to the window server and may never send the
    // surface a mouse-up. Release the widget capture before the next click.
    if(auto widgets=impl_->widgets) {
        if(auto cancelled=widgets->input({.kind=WidgetInputKind::pointer_cancel});!cancelled)
            return cancelled;
    }
    return {};
}
core::Result<void> Host::set_app_menu(std::vector<AppMenuItem> items){
    if(auto ready=impl_->ready();!ready)return ready;
    if(impl_->secondary || impl_->external_application)return core::fail(core::ErrorCode::invalid_argument,"The owning application controls the application menu");
    if(!detail::valid_menu(items))return core::fail(core::ErrorCode::invalid_argument,"Invalid application menu");
    auto ui=executor();NSMutableArray<IIGUIAppCommand*>* commands=[NSMutableArray new];
    const auto build=[&](auto&& self,const std::vector<AppMenuItem>& rows)->NSMenu*{
        NSMenu* menu=[NSMenu new];menu.autoenablesItems=NO;
        for(const auto& row:rows){if(row.separator){[menu addItem:NSMenuItem.separatorItem];continue;}
            auto item=[[NSMenuItem alloc] initWithTitle:native_text(row.title) action:nil keyEquivalent:row.shortcut?native_text(row.shortcut->key):@""];
            item.identifier=native_text(row.id);item.enabled=row.enabled;item.state=row.checked?NSControlStateValueOn:NSControlStateValueOff;
            if(row.shortcut){auto key=*row.shortcut;item.keyEquivalentModifierMask=(key.meta?NSEventModifierFlagCommand:0)|(key.control?NSEventModifierFlagControl:0)|(key.alt?NSEventModifierFlagOption:0)|(key.shift?NSEventModifierFlagShift:0);}
            if(!row.children.empty())item.submenu=self(self,row.children);
            else if(row.triggered){auto target=[IIGUIAppCommand new];auto callback=row.triggered;target->invoke=[ui,callback]{(void)ui.post(callback);};item.target=target;item.action=@selector(trigger:);[commands addObject:target];}
            [menu addItem:item];
        }return menu;
    };
    NSMenu* menu=build(build,items);auto app=impl_->application.mainMenu.itemArray.firstObject;
    if(app){[impl_->application.mainMenu removeItem:app];[menu insertItem:app atIndex:0];}
    impl_->application.mainMenu=menu;impl_->menu_commands=commands;return {};
}
// All native objects are prepared before replacing the published status. The
// host retains the original image/badge and revokes posted actions on update.
core::Result<void> Host::set_desktop_indicator(DesktopIndicatorState value) {
    if(auto ready=impl_->ready();!ready)return ready;
    if(impl_->secondary || impl_->external_application || impl_->embedded)
        return core::fail(core::ErrorCode::invalid_argument,"Desktop indicators belong to the primary application host");
    if(!valid_desktop_indicator(value))return core::fail(core::ErrorCode::invalid_argument,"Invalid desktop indicator state");
    @try {
      try {
        NSImage* original=impl_->indicator_saved ? impl_->indicator_original_icon : impl_->application.applicationIconImage;
        if(!original)return core::fail(core::ErrorCode::failed,"Application icon is unavailable");
        NSImage* overlay=native_indicator_image(value.icon_overlay);
        NSImage* action=native_indicator_image(value.action_icon);
        if((value.icon_overlay && !overlay)||(value.action_icon && !action))
            return core::fail(core::ErrorCode::failed,"Cannot prepare desktop indicator image");
        NSImage* appIcon=original;
        if(overlay) {
            const auto rect=value.icon_overlay_bounds; const NSSize size=original.size;
            appIcon=[NSImage imageWithSize:size flipped:NO drawingHandler:^BOOL(NSRect bounds) {
                [original drawInRect:bounds];
                const NSRect dest=NSMakeRect(rect.x*size.width,(1-rect.y-rect.height)*size.height,rect.width*size.width,rect.height*size.height);
                [overlay drawInRect:dest]; return YES;
            }];
            if(!appIcon)return core::fail(core::ErrorCode::failed,"Cannot compose application icon");
        }
        const bool wantAction=value.status_visible && action && static_cast<bool>(value.action_activated);
        NSStatusItem* newStatus=nil; NSStatusItem* newAction=nil;
        if(value.status_visible && !impl_->status_item) newStatus=[NSStatusBar.systemStatusBar statusItemWithLength:NSVariableStatusItemLength];
        if(wantAction && !impl_->status_action_item) newAction=[NSStatusBar.systemStatusBar statusItemWithLength:NSVariableStatusItemLength];
        if((value.status_visible && !impl_->status_item && !newStatus)||(wantAction && !impl_->status_action_item && !newAction)) {
            if(newStatus)[NSStatusBar.systemStatusBar removeStatusItem:newStatus];
            if(newAction)[NSStatusBar.systemStatusBar removeStatusItem:newAction];
            return core::fail(core::ErrorCode::failed,"Cannot create system status item");
        }
        if(!impl_->indicator_saved){impl_->indicator_original_icon=original;impl_->indicator_original_badge=[impl_->application.dockTile.badgeLabel copy];impl_->indicator_saved=true;}
        if(newStatus)impl_->status_item=newStatus;
        if(newAction)impl_->status_action_item=newAction;
        const auto revision=++impl_->indicator_epoch->revision; const auto weak=std::weak_ptr(impl_->indicator_epoch); const auto ui=executor();
        const auto makeCommand=[&](runtime::Task callback) {
            IIGUIAppCommand* command=[IIGUIAppCommand new];
            command->invoke=[ui,weak,revision,callback=std::move(callback)] {
                if(!callback)return;
                (void)ui.post([weak,revision,callback] {if(const auto epoch=weak.lock();epoch&&epoch->alive&&epoch->revision==revision)callback();});
            };
            return command;
        };
        if(value.status_visible) {
            auto button=impl_->status_item.button; NSImage* icon=[original copy]; icon.size=NSMakeSize(18,18);
            button.image=icon; button.imagePosition=NSImageLeft; button.title=native_text(value.status_text);
            button.toolTip=native_text(value.status_accessibility); [button setAccessibilityLabel:native_text(value.status_accessibility)];
            impl_->status_command=makeCommand(std::move(value.activated)); button.target=impl_->status_command;button.action=@selector(trigger:);
        } else if(impl_->status_item) {
            [NSStatusBar.systemStatusBar removeStatusItem:impl_->status_item];impl_->status_item=nil;impl_->status_command=nil;
        }
        if(wantAction) {
            auto button=impl_->status_action_item.button; action.size=NSMakeSize(18,18);[action setTemplate:YES];
            button.image=action; button.imagePosition=NSImageOnly; button.toolTip=native_text(value.action_accessibility);
            [button setAccessibilityLabel:native_text(value.action_accessibility)];
            impl_->status_action_command=makeCommand(std::move(value.action_activated));button.target=impl_->status_action_command;button.action=@selector(trigger:);
        } else if(impl_->status_action_item) {
            [NSStatusBar.systemStatusBar removeStatusItem:impl_->status_action_item];impl_->status_action_item=nil;impl_->status_action_command=nil;
        }
        impl_->application.applicationIconImage=appIcon;
        impl_->application.dockTile.badgeLabel=value.badge.empty()?nil:native_text(value.badge);
        return {};
      } catch (...) { return core::fail(core::ErrorCode::failed,"Cannot apply desktop indicators",std::current_exception()); }
    } @catch(NSException* error) { return core::fail(core::ErrorCode::failed,native_error(error)); }
}
core::Result<void> Host::set_title(std::string_view title) {
    if (auto ready = impl_->ready(); !ready) return ready;
    if(impl_->embedded)return core::fail(core::ErrorCode::invalid_argument,"The owning application controls its window");
    if (!detail::valid_title(title)) return core::fail(core::ErrorCode::invalid_argument, "Title must be UTF-8 without embedded NUL");
    std::string value(title);
    impl_->window.title = native_text(value);
    impl_->state.title = std::move(value);
    return {};
}
core::Result<void> Host::set_text(std::string_view text) {
    if (auto ready = impl_->ready(); !ready) return ready;
    if (impl_->widgets) return core::fail(core::ErrorCode::busy, "Use the mounted widget's text property");
    if (!detail::valid_title(text) || text.size()>65536) return core::fail(core::ErrorCode::invalid_argument, "Display text must be valid UTF-8 without NUL, up to 64 KiB");
    std::string value(text);
    if (value == impl_->state.text && impl_->legacy) return {};
    auto previous=std::exchange(impl_->state.text,std::move(value));
    if (auto result=impl_->show_legacy_text(); !result) { impl_->state.text=std::move(previous); return result; }
    return {};
}
core::Result<void> Host::set_content_size(Size size) {
    if (auto ready = impl_->ready(); !ready) return ready;
    if(impl_->embedded)return core::fail(core::ErrorCode::invalid_argument,"The owning application controls its window");
    if (!valid_size(size) || size.width < impl_->options.minimum_size.width ||
        size.height < impl_->options.minimum_size.height)
        return core::fail(core::ErrorCode::invalid_argument, "Content size must be finite and at least the window minimum");
    [impl_->window setContentSize:NSMakeSize(size.width, size.height)];
    impl_->update_snapshot();
    return {};
}
core::Result<void> Host::set_window_geometry(const WindowGeometry& update) {
    if(auto ready=impl_->ready();!ready)return ready;
    if(impl_->embedded)return core::fail(core::ErrorCode::invalid_argument,"The owning application controls its window");
    impl_->update_snapshot();
    const WindowGeometryValue previous{impl_->state.title,impl_->state.size,impl_->options.minimum_size};
    auto next=resolve_window_geometry(previous,update);if(!next)return std::unexpected(next.error());
    @try {
        impl_->options.minimum_size=next->minimum_size;
        impl_->window.contentMinSize=NSMakeSize(next->minimum_size.width,next->minimum_size.height);
        if(next->title!=previous.title)impl_->window.title=native_text(next->title);
        if(next->size!=previous.size)[impl_->window setContentSize:NSMakeSize(next->size.width,next->size.height)];
        impl_->state.title=next->title;impl_->update_snapshot();return {};
    } @catch(NSException* error) {
        impl_->options.minimum_size=previous.minimum_size;
        impl_->window.contentMinSize=NSMakeSize(previous.minimum_size.width,previous.minimum_size.height);
        impl_->window.title=native_text(previous.title);
        [impl_->window setContentSize:NSMakeSize(previous.size.width,previous.size.height)];
        return core::fail(core::ErrorCode::failed,native_error(error));
    }
}
core::Result<void> Host::request_close() {
    if (auto ready = impl_->ready(); !ready) return ready;
    impl_->close_by_request();
    return {};
}
core::Result<void> Host::set_canvas(CanvasFrame frame) {
    if(frame.renderer==Renderer::automatic)frame.renderer=impl_->options.renderer;
    if (auto ready = impl_->ready(); !ready) return ready;
    if (impl_->mounting) return core::fail(core::ErrorCode::busy, "A widget factory is active");
    auto result = impl_->canvas.set(std::move(frame), (__bridge void*)impl_->native_parent(),
                                   nullptr, impl_->state.backing_scale,impl_->presentations);
    if (result) {
        if (impl_->widgets) { impl_->widgets->close(); impl_->widgets.reset(); }
        impl_->clear_legacy();
        impl_->gate->signal();
    }
    return result;
}
core::Result<WidgetMount> Host::mount_widgets(WidgetFactory factory) {
    return mount_widgets(std::move(factory), WidgetAppearance{});
}
core::Result<WidgetMount> Host::mount_widgets(WidgetFactory factory, const WidgetAppearance& appearance) {
    if (auto ready = impl_->ready(); !ready) return std::unexpected(ready.error());
    if (!factory) return core::fail(core::ErrorCode::invalid_argument, "Native widget factory is empty");
    if (impl_->mounting) return core::fail(core::ErrorCode::busy, "A widget factory is already active");
    struct Reset final { bool& value; ~Reset() { value = false; } } reset{impl_->mounting};
    impl_->mounting = true;
    @try {
            auto hooks=impl_->frame_hooks();hooks.window_geometry=[this](const WindowGeometry& value){return set_window_geometry(value);};
        try {
            auto replacement = std::make_shared<detail::WidgetState>([host=impl_.get()](runtime::Task work) {
                host->guard([&] { if (host->phase == Impl::Phase::running) host->dispatch->event(work); });
            }, appearance,std::move(hooks));
            if (auto built = replacement->construct(std::move(factory)); !built) return std::unexpected(built.error());
            if (auto ready = impl_->ready(); !ready) return std::unexpected(ready.error());
            if (auto attached = replacement->attach((__bridge void*)impl_->native_parent(), detail::make_native_widget_surface); !attached)
                return std::unexpected(attached.error());
            if(auto committed=replacement->commit_window_properties();!committed)return std::unexpected(committed.error());
            impl_->canvas.clear();
            if (impl_->widgets) impl_->widgets->close();
            impl_->widgets = std::move(replacement);
            impl_->clear_legacy();
            impl_->widgets->set_frame_paced(impl_->display_link!=nil || impl_->options.frame_loop!=nullptr);
            auto published=impl_->widgets;published->commit_publication();
            if(auto alive=published->ready();!alive)return std::unexpected(alive.error());
            return WidgetMount(published);
        } catch (...) {
            return core::fail(core::ErrorCode::failed, "Native widget factory failed", std::current_exception());
        }
    } @catch (NSException* error) {
        return core::fail(core::ErrorCode::failed, native_error(error));
    }
}
core::Result<void> Host::unmount_widgets() {
    if (auto ready = impl_->ready(); !ready) return ready;
    if (impl_->mounting) return core::fail(core::ErrorCode::busy, "A widget factory is active");
    if (impl_->widgets) { impl_->widgets->close(); impl_->widgets.reset(); }
    return {};
}
core::Result<void> Host::unmount_widgets(const WidgetMount& expected) {
    if (auto ready=impl_->ready(); !ready) return ready;
    auto owner=expected.state_.lock();
    if (!owner) return core::fail(core::ErrorCode::closed,"Native widget generation is closed");
    if (owner!=impl_->widgets) return core::fail(core::ErrorCode::invalid_argument,"Native widget belongs to another host or generation");
    return unmount_widgets();
}
core::Result<void> Host::clear_canvas() {
    if (auto ready = impl_->ready(); !ready) return ready;
    impl_->canvas.clear();
    return {};
}
core::Result<GraphicsInfo> Host::graphics_info() const {
    if (auto ready = impl_->ready(); !ready) return std::unexpected(ready.error());
    if (impl_->widgets) return impl_->widgets->graphics_info();
    if (impl_->legacy) return impl_->legacy->graphics_info();
    return impl_->canvas.info();
}
core::Result<PixelBuffer> Host::capture_canvas() {
    if (auto ready = impl_->ready(); !ready) return std::unexpected(ready.error());
    if (impl_->widgets) return impl_->widgets->capture();
    if (impl_->legacy) return impl_->legacy->capture();
    return impl_->canvas.capture(impl_->state.backing_scale, impl_->state.size.height);
}
core::Result<std::reference_wrapper<runtime::EventLoop>> Host::event_loop() {
    if (auto ready=impl_->ready(); !ready) return std::unexpected(ready.error());
    return std::ref(impl_->dispatch->loop);
}
core::Result<WindowSnapshot> Host::snapshot() const {
    if (!is_ui_thread()) return core::fail(core::ErrorCode::wrong_executor, "Snapshot requires the main thread");
    if (impl_->phase == Impl::Phase::created) return core::fail(core::ErrorCode::closed, "Window has not opened");
    impl_->update_snapshot();
    return impl_->state;
}
core::Result<DisplayPixels> Host::display_pixels() const {
    if (auto ready=impl_->ready(); !ready) return std::unexpected(ready.error());
    NSScreen* screen=impl_->window.screen;
    if (!screen) return core::fail(core::ErrorCode::busy,"The window display is not yet available");
    NSNumber* number=screen.deviceDescription[@"NSScreenNumber"];
    if (!number) return core::fail(core::ErrorCode::busy,"The window display identifier is unavailable");
    CGDisplayModeRef mode=CGDisplayCopyDisplayMode(CGDirectDisplayID(number.unsignedIntValue));
    if (!mode) return core::fail(core::ErrorCode::busy,"The window display mode is unavailable");
    const auto width=CGDisplayModeGetPixelWidth(mode),height=CGDisplayModeGetPixelHeight(mode);
    CGDisplayModeRelease(mode);
    const auto frame=screen.frame.size;
    const auto pixels=detail::oriented_display_pixels(width,height,frame.width,frame.height);
    if (!pixels) return core::fail(core::ErrorCode::failed,"The window display mode has invalid dimensions");
    return *pixels;
}
core::Result<DisplayPhysicalSize> Host::display_physical_size() const {
    if (auto ready=impl_->ready(); !ready) return std::unexpected(ready.error());
    NSScreen* screen=impl_->window.screen;
    if (!screen) return core::fail(core::ErrorCode::busy,"The window display is not yet available");
    NSNumber* number=screen.deviceDescription[@"NSScreenNumber"];
    if (!number) return core::fail(core::ErrorCode::busy,"The window display identifier is unavailable");
    const auto native=CGDisplayScreenSize(CGDirectDisplayID(number.unsignedIntValue));
    if (!std::isfinite(native.width) || !std::isfinite(native.height) || native.width<=0 || native.height<=0)
        return core::fail(core::ErrorCode::unsupported,"The display does not report its physical dimensions");
    auto width=native.width,height=native.height;
    const auto frame=screen.frame.size;
    // CoreGraphics can describe the panel in its native orientation. Match
    // the current screen orientation, as the pixel-mode query also does.
    if (width!=height && frame.width!=frame.height && (width>height)!=(frame.width>frame.height))
        std::swap(width,height);
    return DisplayPhysicalSize{width,height};
}
core::Result<DisplayColorProfile> Host::display_color_profile(std::size_t maximum_bytes) const {
    if (auto ready=impl_->ready(); !ready) return std::unexpected(ready.error());
    if (!maximum_bytes) return core::fail(core::ErrorCode::invalid_argument,"A display profile byte limit is required");
    NSScreen* screen=impl_->window.screen;
    if (!screen) return core::fail(core::ErrorCode::busy,"The window display is not yet available");
    NSData* profile=screen.colorSpace.ICCProfileData;
    if (!profile || !profile.length) return core::fail(core::ErrorCode::unsupported,"The window display has no ICC profile");
    if (profile.length>maximum_bytes) return core::fail(core::ErrorCode::out_of_range,"The display ICC profile exceeds its byte limit");
    try {
        const auto* begin=static_cast<const std::uint8_t*>(profile.bytes);
        return DisplayColorProfile{std::vector<std::uint8_t>(begin,begin+profile.length)};
    } catch (...) { return core::fail(core::ErrorCode::failed,"Cannot copy the display ICC profile",std::current_exception()); }
}
core::Result<void*> Host::clipboard_endpoint() {
    if (auto ready=impl_->ready();!ready) return std::unexpected(ready.error());
    // The system pasteboard is borrowed; the host owns neither its contents
    // nor the global object and performs no read or write in this query.
    return (__bridge void*)NSPasteboard.generalPasteboard;
}
core::Result<HostStats> Host::stats() const {
    if (!is_ui_thread()) return core::fail(core::ErrorCode::wrong_executor, "Stats require the main thread");
    auto result = impl_->statistics;
    result.loop = impl_->dispatch->loop.stats();
    result.host = impl_->dispatch->host_stats();
    return result;
}
} // namespace ii::gui
