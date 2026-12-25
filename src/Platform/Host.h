#pragma once

#include <iiGUI/Export.h>
#include <iiGUI/Graphics.h>
#include <iiGUI/Presentation.h>
#include <iiGUI/Desktop.h>
#include <iiGUI/WindowGeometry.h>
#include <iiSDKCore/Core/Result/Result.h>
#include <iiSDKCore/Runtime/EventLoop.h>
#include <iiSDKCore/Runtime/HostLoop.h>
#include <iiSDKCore/Runtime/FrameLoop.h>
#if defined(__ANDROID__)
#include <iiGUI/AndroidDocumentPicker.h>
#include <iiGUI/AndroidSecondaryWindowHost.h>
#endif
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#define IIGUI_HOST_APPLICATION_ACTIVITY_API 1
#define IIGUI_HOST_APPLICATION_FOREGROUND_API 1
#define IIGUI_HOST_FAILURE_HANDLER_API 1
#define IIGUI_HOST_APPLICATION_DRIVER_API 1
#define IIGUI_HOST_DISPLAY_PIXELS_API 1
#define IIGUI_HOST_DISPLAY_PHYSICAL_API 1
#define IIGUI_HOST_DISPLAY_COLOR_PROFILE_API 1
#define IIGUI_HOST_DESKTOP_INDICATOR_API 1

namespace ii::gui {
// New headers must not silently link to a library without driver support.
IIGUI_EXPORT void require_application_driver_abi_v1() noexcept;
class WidgetBuilder;
class WidgetMount;
struct WidgetAppearance;
namespace detail { struct DispatchState; }

// Current full display mode in pixels, oriented to the window's display.
struct DisplayPixels final {
    int width = 0, height = 0;
    friend bool operator==(const DisplayPixels&, const DisplayPixels&) = default;
};
// Physical panel dimensions in millimetres, oriented like DisplayPixels.
// These are reported by the OS/monitor, can be inaccurate, and are not a
// substitute for a user-calibrated measurement. No state is retained here.
struct DisplayPhysicalSize final {
    double width_mm = 0, height_mm = 0;
    friend bool operator==(const DisplayPhysicalSize&, const DisplayPhysicalSize&) = default;
};
// Detached ICC bytes for the output on which this Host is presented. The
// caller validates their color model and owns the returned copy.
struct DisplayColorProfile final {
    std::vector<std::uint8_t> bytes;
    // A compositor can instead report the exact standard-sRGB encoding as
    // colorimetric parameters without providing an ICC byte stream.
    bool standard_srgb=false;
};
// Custom chrome extends the application content into the native titlebar.
// Platforms that cannot do so retain their system chrome.
enum class WindowChrome { system, custom };
struct HostOptions final {
    std::string title = "iiGUI";
    Size size{640, 420};
    Size minimum_size{320, 220};
    std::size_t task_capacity = 1024;
    runtime::PumpBudget budget{};
    // Borrowed for this Host's entire lifetime. Null keeps a standalone loop.
    runtime::EventLoop* event_loop = nullptr;
    // Opt-in display cadence; borrows the same EventLoop and outlives Host.
    // macOS 14+ uses the window's CADisplayLink, never a nominal 16 ms timer.
    runtime::FrameLoop* frame_loop = nullptr;
    Renderer renderer=Renderer::automatic;
    WindowChrome chrome=WindowChrome::system;
};
struct HostCallbacks final {
    runtime::Task opened;
    std::function<void(Size)> resized;
    std::function<bool()> close_requested;
    runtime::Task closed;
    std::function<void(std::vector<std::string>)> files_opened;
};
struct WindowSnapshot final {
    Size size;
    double backing_scale = 1;
    bool visible = false;
    bool closed = false;
    std::string title;
    std::string text;
};
// Reports the compiled host contract; OS permissions/session services may still
// deny an individual request. Core targets without a window system have no GUI host.
enum class HostBackend { cocoa, win32, x11, wayland, android, uikit, web, none };
struct WindowChromePresentation final {
    bool titlebar=false, native_controls=false, client_controls=false;
};
// Presentation when an application requests custom chrome. UIKit/Android
// expose application content but do not own desktop window controls.
[[nodiscard]] constexpr WindowChromePresentation window_chrome_presentation(HostBackend backend) noexcept {
    switch(backend) {
    case HostBackend::cocoa:return {true,true,false};
    case HostBackend::win32:case HostBackend::x11:case HostBackend::wayland:return {true,false,true};
    case HostBackend::uikit:case HostBackend::android:return {true,false,false};
    case HostBackend::web:case HostBackend::none:return {};
    }
    return {};
}
struct HostCapabilities final {
    HostBackend backend=HostBackend::none;
    bool clipboard_text=false,external_urls=false,file_dialogs=false;
    bool secondary_windows=false,display_frames=false;
    bool shaped_text=false,text_input=false,accessibility=false;
};
[[nodiscard]] IIGUI_EXPORT HostCapabilities host_capabilities() noexcept;
[[nodiscard]] IIGUI_EXPORT bool supports_application_driver() noexcept;
// Whether the compiled host has a distinct application foreground signal.
[[nodiscard]] IIGUI_EXPORT bool supports_application_foreground() noexcept;
[[nodiscard]] IIGUI_EXPORT bool supports_custom_window_chrome() noexcept;

// Independent OS capabilities. A compiled backend may still reject an
// individual request if its desktop session cannot provide the service.
struct DesktopIndicatorCapabilities final {
    bool icon_overlay=false, badge=false, status_icon=false, status_text=false, action_icon=false;
};
[[nodiscard]] IIGUI_EXPORT DesktopIndicatorCapabilities desktop_indicator_capabilities(HostBackend) noexcept;

// Immutable presentation supplied by the application. The image is an
// overlay on the original app artwork, positioned in normalized top-left
// coordinates; a null image restores the artwork. The OS badge is separate.
// Status callbacks execute on the Host's event loop and retire on close.
struct DesktopIndicatorState final {
    std::shared_ptr<const RasterImage> icon_overlay;
    Rect icon_overlay_bounds{0,0,1,.2f};
    std::string badge;
    // Windows receives an application-rendered icon and accessible label;
    // macOS uses the platform's numeric badge presentation instead.
    std::shared_ptr<const RasterImage> badge_image;
    std::string badge_accessibility;
    bool status_visible=false;
    std::string status_text, status_accessibility;
    std::shared_ptr<const RasterImage> action_icon;
    std::string action_accessibility;
    runtime::Task activated, action_activated;
    // An asynchronous OS service may fail after publication was accepted.
    runtime::Task failed;
};
// Validates all text and normalized geometry without touching system state.
[[nodiscard]] IIGUI_EXPORT bool valid_desktop_indicator(const DesktopIndicatorState&) noexcept;

struct HostStats final {
    std::uint64_t dispatches = 0;
    std::uint64_t timer_wakes = 0;
    runtime::LoopStats loop;
    runtime::HostLoopStats host;
    std::uint64_t display_callbacks=0;
    runtime::Clock::duration display_interval{};
    bool display_synced=false;
};

// Copyable weak endpoint. Submissions wake the native UI host. It never owns a window.
class IIGUI_EXPORT UiExecutor final {
public:
    UiExecutor() = default;
    [[nodiscard]] runtime::Submission post(runtime::Task task,
        runtime::Priority priority = runtime::Priority::normal) const;
    [[nodiscard]] runtime::Submission at(runtime::Clock::time_point time, runtime::Task task,
        runtime::Priority priority = runtime::Priority::normal) const;
    [[nodiscard]] runtime::Submission after(runtime::Clock::duration delay, runtime::Task task,
        runtime::Priority priority = runtime::Priority::normal) const;
    [[nodiscard]] runtime::Submission every(runtime::Clock::duration interval, runtime::Task task,
        runtime::Priority priority = runtime::Priority::normal) const;
    bool cancel(runtime::TaskToken token) const;
    [[nodiscard]] runtime::Submission watch(io::Channel channel, io::Interest interest,
        runtime::IOReady ready, runtime::IOWatchOptions options = {}) const;
    [[nodiscard]] runtime::Submission read(io::Channel channel, io::Read request,
        runtime::IOCompletion completion, runtime::Priority priority = runtime::Priority::normal) const;
    [[nodiscard]] runtime::Submission write(io::Channel channel, io::Write request,
        runtime::IOCompletion completion, runtime::Priority priority = runtime::Priority::normal) const;
private:
    friend class Host;
    explicit UiExecutor(const std::shared_ptr<detail::DispatchState>& state) : state_(state) {}
    std::weak_ptr<detail::DispatchState> state_;
};

// One native desktop window. Construct/run/destroy on the same UI thread;
// use the process main thread for portable applications (required by AppKit).
// run() is single use. Sizes are logical content units, not framebuffer pixels.
// Runtime workers own background work; UiExecutor delivers its results here.
class IIGUI_EXPORT Host final {
public:
    explicit Host(HostOptions options = {});
    ~Host();
    Host(const Host&) = delete;
    Host& operator=(const Host&) = delete;
    Host(Host&&) = delete;
    Host& operator=(Host&&) = delete;

    [[nodiscard]] UiExecutor executor() const noexcept;
    [[nodiscard]] bool is_ui_thread() const noexcept;
    // Configure a hidden top-level event-pump owner before run. It cannot be
    // shown as a secondary window. Unsupported backends return an error.
    [[nodiscard]] core::Result<void> set_application_driver(bool enabled = true);
    // Configure before run(). The primary host delivers the last known native
    // activity after opened(), coalesces duplicates, and stops at close().
    [[nodiscard]] core::Result<void> set_application_activity_handler(std::function<void(bool)>);
    // Separate from focus/activity. Unsupported hosts reject a nonempty handler.
    [[nodiscard]] core::Result<void> set_application_foreground_handler(std::function<void(bool)>);
    // Configure before run/show. The first internally recorded host failure is
    // delivered once on the owner thread; returned API errors remain separate.
    [[nodiscard]] core::Result<void> set_failure_handler(std::function<void(const core::Error&)>);
    [[nodiscard]] core::Result<void> run(HostCallbacks callbacks = {});
    // Attach a separate iiGUI window to an already-running native event loop.
    // This does not replace the application's delegate or menu. Currently
    // supported on macOS and Windows; close the Host before the external loop
    // exits and retain it until the deferred closed callback. The callback
    // may release the host after the host has finished its own cleanup.
    [[nodiscard]] core::Result<void> show_external(HostCallbacks callbacks = {});
    // Attach a widget surface to a borrowed native parent: a live NSView on
    // macOS, a live UIView on iOS, or an HWND owned by the current process and
    // thread on Windows. On iOS the application owns the document picker.
    // Parent destruction initiates close; the owner retains this Host and its
    // event loop until the deferred closed callback. Windows requires a free
    // topmost DirectComposition target.
    [[nodiscard]] core::Result<void> attach_external(void* native_parent, HostCallbacks callbacks = {});
    // Notify an attached host after the borrowed parent's bounds change.
    // Unchanged bounds do not request another frame or resize notification.
    [[nodiscard]] core::Result<void> external_parent_resized();
    // Nonblocking secondary window. It shares the parent's Core pump and closes
    // with its parent; callbacks/UiExecutor retire independently of that parent.
    [[nodiscard]] core::Result<void> show(Host& parent,HostCallbacks callbacks = {});
#if defined(__ANDROID__)
    // Opens a Dialog or a Presentation on an explicitly selected display.
    // Surface and input callbacks are serialized on the parent's Host thread.
    [[nodiscard]] core::Result<void> show(Host& parent,AndroidSecondaryWindowKind kind,int display_id,
                                          HostCallbacks callbacks = {});
#endif
    [[nodiscard]] core::Result<void> choose_file(FileDialogOptions,FileDialogCompletion);
#if (defined(__linux__) && !defined(__ANDROID__)) || defined(_WIN32) || defined(__APPLE__)
    // Borrowed native clipboard endpoint for read/write_multiformat_pasteboard.
    // It is confined to this thread and expires when the owning Host closes.
    [[nodiscard]] core::Result<void*> clipboard_endpoint();
#endif
#if defined(__ANDROID__)
    // Uses this Host's Activity and delivers URI, temporary copy and grants on
    // the Host thread. The supplied VM/Activity fields are replaced by Host.
    // Closing the Host completes outstanding requests as canceled.
    [[nodiscard]] core::Result<void> choose_file(AndroidDocumentRequest,AndroidDocumentCompletion);
#endif
    [[nodiscard]] core::Result<void> window_action(WindowAction);
    // Call synchronously from a primary-button press in a custom drag region.
    [[nodiscard]] core::Result<void> begin_window_drag();
    [[nodiscard]] core::Result<void> set_app_menu(std::vector<AppMenuItem>);
    // Replace the primary application's indicators on the owner thread. An
    // unsupported platform or failed preparation leaves its old state intact.
    [[nodiscard]] core::Result<void> set_desktop_indicator(DesktopIndicatorState);
    [[nodiscard]] core::Result<void> set_title(std::string_view title);
    [[nodiscard]] core::Result<void> set_text(std::string_view text);
    [[nodiscard]] core::Result<void> set_content_size(Size size);
    [[nodiscard]] core::Result<void> set_window_geometry(const WindowGeometry&);
    [[nodiscard]] core::Result<void> request_close();
    // Borrow only while Host is alive. Core enforces the bound UI dispatch
    // thread; use executor() for lifetime-safe cross-thread delivery.
    [[nodiscard]] core::Result<std::reference_wrapper<runtime::EventLoop>> event_loop();
    [[nodiscard]] core::Result<void> set_canvas(CanvasFrame frame);
    // Include NativeWidgets.h for self-rendered C++ widgets. Failed factories
    // preserve previous content. The OS adapter provides one input/GPU surface.
    [[nodiscard]] core::Result<WidgetMount> mount_widgets(std::function<core::Result<void>(WidgetBuilder&)> factory);
    [[nodiscard]] core::Result<WidgetMount> mount_widgets(std::function<core::Result<void>(WidgetBuilder&)> factory, const WidgetAppearance&);
    [[nodiscard]] core::Result<void> unmount_widgets();
    [[nodiscard]] core::Result<void> unmount_widgets(const WidgetMount& expected);
    // A higher-level view supplies render_view(host, view, renderer) through
    // argument-dependent lookup. The host does not depend on that view type.
    template<class View>
        requires requires(Host& host, const View& view, Renderer renderer) {
            { render_view(host, view, renderer) } -> std::same_as<core::Result<void>>;
        }
    [[nodiscard]] core::Result<void> set_view(const View& view, Renderer renderer = Renderer::automatic) {
        return render_view(*this, view, renderer);
    }
    [[nodiscard]] core::Result<void> clear_canvas();
    [[nodiscard]] core::Result<GraphicsInfo> graphics_info() const;
    // Explicit synchronous GPU readback; normal presentation never reads back.
    [[nodiscard]] core::Result<PixelBuffer> capture_canvas();
    [[nodiscard]] core::Result<WindowSnapshot> snapshot() const;
    // Requires an open window and its owner thread. Returns busy while the
    // compositor has not identified an output; never returns the window size.
    [[nodiscard]] core::Result<DisplayPixels> display_pixels() const;
    // Requires the same open window and owner thread as display_pixels().
    // Reports unsupported when the selected output has no reliable physical
    // dimensions; this operation never estimates a size from a logical DPI.
    [[nodiscard]] core::Result<DisplayPhysicalSize> display_physical_size() const;
    // Owner-thread query for this window's output only. No fallback to another
    // monitor is permitted. The caller supplies an explicit byte limit;
    // unsupported, ambiguous, pending or oversized output returns an error.
    [[nodiscard]] core::Result<DisplayColorProfile> display_color_profile(std::size_t maximum_bytes) const;
    // Replaces the owner-thread notification for output/profile changes. The
    // callback is retained until replacement or Host destruction; it owns no
    // display data and may re-query the current window's profile.
    [[nodiscard]] core::Result<void> set_display_profile_handler(runtime::Task);
    [[nodiscard]] core::Result<HostStats> stats() const;
    [[nodiscard]] core::Result<std::shared_ptr<PresentationSource>> presentation_source() const;
private:
    struct Impl;
    // Keep the handle one pointer wide. Native run and callback frames
    // retain implementation data independently of the public Host object.
    struct Storage final {
        explicit Storage(std::shared_ptr<Impl> state)
            : value(std::make_unique<std::shared_ptr<Impl>>(std::move(state))) {}
        Impl* get() const noexcept { return value->get(); }
        Impl* operator->() const noexcept { return get(); }
        Impl& operator*() const noexcept { return *get(); }
        std::shared_ptr<Impl> pin() const noexcept { return *value; }
        std::unique_ptr<std::shared_ptr<Impl>> value;
    };
    Storage impl_;
};
} // namespace ii::gui
