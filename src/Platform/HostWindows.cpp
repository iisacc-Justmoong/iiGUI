#include <windows.h>
#include <windowsx.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <iiGUI/Host.h>
#include <iiGUI/Image.h>
#include "IndicatorRasterPolicy.h"
#include "DesktopFunctionKeys.h"
#include "Win32IndicatorPolicy.h"
#include "DisplayPixelsPolicy.h"
#include <iiGUI/DispatchState.h>
#include <iiGUI/HostCommon.h>
#include <iiGUI/HostActivity.h>
#include "HostFailure.h"
#include "HostLegacyText.h"
#include "HostCallback.h"
#include "HostDriverPolicy.h"
#include "Win32DeferredClose.h"
#include "Win32Wake.h"
#include "ExternalCloseBarrier.h"
#include "Win32ParentHook.h"
#include "FrameDemand.h"
#include "WindowForeground.h"
#include "Win32Foreground.h"
#include "WindowChromeGeometry.h"
#include <iiGUI/CanvasState.h>
#include <iiGUI/NativeCanvas.h>
#include <iiGUI/WidgetState.h>
#include <iiGUI/WidgetSurfaceNative.h>
#include <iiGUI/WidgetSurface.h>
#include <iiGUI/DesktopCommon.h>
#include <iiGUI/NativeDesktop_p.hpp>
#include <algorithm>
#include <atomic>
#include <limits>
#include <mutex>
#include <optional>
#include <thread>
#include <map>

namespace ii::gui {
namespace {
constexpr UINT wake_message = WM_APP + 0x149;
constexpr UINT indicator_message = WM_APP + 0x14a;
constexpr UINT_PTR deadline_timer = 0x49494755;
constexpr UINT_PTR wake_retry_timer = 0x4949574b;
std::atomic_flag active_host = ATOMIC_FLAG_INIT;
std::runtime_error native_error(const char* operation) {
    return std::runtime_error(std::string(operation)+" (Win32 error "+std::to_string(GetLastError())+")");
}
std::wstring native_text(std::string_view text) {
    if (text.empty()) return {};
    if (text.size() > INT_MAX) throw std::invalid_argument("Native display text is too large");
    const int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
                                       static_cast<int>(text.size()), nullptr, 0);
    if (!size) throw native_error("Cannot convert UTF-8 text");
    std::wstring result(static_cast<std::size_t>(size), L'\0');
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
                            static_cast<int>(text.size()), result.data(), size))
        throw native_error("Cannot convert UTF-8 text");
    return result;
}

// Read the same executable icon resource as the window class. Render on
// black and white to recover straight alpha for both masked and RGBA icons.
// LR_SHARED keeps the icon with the module. The temporary DC and DIB never
// leave the host thread and are released before creating the immutable raster.
std::shared_ptr<const RasterImage> application_artwork(HINSTANCE instance) {
    constexpr int side=128;
    auto icon=static_cast<HICON>(LoadImageW(instance,MAKEINTRESOURCEW(1),IMAGE_ICON,side,side,LR_SHARED));
    if(!icon)return {};
    std::vector<std::uint8_t> rgba(side*side*4);
    BITMAPINFO info{};
    info.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth=side;info.bmiHeader.biHeight=-side;
    info.bmiHeader.biPlanes=1;info.bmiHeader.biBitCount=32;info.bmiHeader.biCompression=BI_RGB;
    void* pixels=nullptr;
    auto bitmap=CreateDIBSection(nullptr,&info,DIB_RGB_COLORS,&pixels,nullptr,0);
    if(!bitmap)return {};
    auto dc=CreateCompatibleDC(nullptr);
    auto old=dc?SelectObject(dc,bitmap):nullptr;
    const bool selected=old && old!=HGDI_ERROR;
    const auto render=[&](std::uint8_t base){
        auto* bytes=static_cast<std::uint8_t*>(pixels);
        std::fill_n(bytes,rgba.size(),base);
        return DrawIconEx(dc,0,0,icon,side,side,0,nullptr,DI_NORMAL)&&GdiFlush();
    };
    bool success=selected&&pixels&&render(0);
    if(success){
        auto* bytes=static_cast<std::uint8_t*>(pixels);
        std::copy_n(bytes,rgba.size(),rgba.begin());
        success=render(255);
        if(success)for(std::size_t i=0;i<rgba.size();i+=4){
            const int alpha=std::clamp(255+int(rgba[i])-int(bytes[i]),0,255);
            std::swap(rgba[i],rgba[i+2]);
            for(int c=0;c<3;++c)rgba[i+c]=alpha?static_cast<std::uint8_t>((std::min)(255,(rgba[i+c]*255+alpha/2)/alpha)):0;
            rgba[i+3]=static_cast<std::uint8_t>(alpha);
        }
    }
    if(selected)SelectObject(dc,old);
    if(dc)DeleteDC(dc);
    DeleteObject(bitmap);
    if(!success)return {};
    return rgba_image(side,side,std::move(rgba)).value_or(nullptr);
}

// The supplied RGBA raster remains caller-owned. The returned HICON is an
// independent native copy and must be destroyed by its owner on the UI thread.
HICON indicator_icon(const RasterImage& image) {
    // A monochrome AND mask uses word-aligned rows. Supplying zeroed bits
    // avoids depending on uninitialized native bitmap contents.
    std::vector<std::uint8_t> maskBits(((std::size_t(image.width())+15)/16)*2*image.height(),0);
    BITMAPV5HEADER info{}; info.bV5Size=sizeof(info); info.bV5Width=static_cast<LONG>(image.width());
    info.bV5Height=-static_cast<LONG>(image.height()); info.bV5Planes=1; info.bV5BitCount=32;
    info.bV5Compression=BI_BITFIELDS; info.bV5RedMask=0x00ff0000; info.bV5GreenMask=0x0000ff00;
    info.bV5BlueMask=0x000000ff; info.bV5AlphaMask=0xff000000;
    void* pixels=nullptr;
    HBITMAP color=CreateDIBSection(nullptr,reinterpret_cast<BITMAPINFO*>(&info),DIB_RGB_COLORS,&pixels,nullptr,0);
    if(!color || !pixels){if(color)DeleteObject(color);return nullptr;}
    const auto rgba=image.rgba(); auto* bgra=static_cast<unsigned char*>(pixels);
    for(std::size_t i=0;i<rgba.size();i+=4){
        const auto alpha=static_cast<unsigned>(rgba[i+3]);
        bgra[i]=static_cast<unsigned char>(rgba[i+2]*alpha/255); bgra[i+1]=static_cast<unsigned char>(rgba[i+1]*alpha/255);
        bgra[i+2]=static_cast<unsigned char>(rgba[i]*alpha/255); bgra[i+3]=rgba[i+3];
    }
    HBITMAP mask=CreateBitmap(static_cast<int>(image.width()),static_cast<int>(image.height()),1,1,maskBits.data());
    if(!mask){DeleteObject(color);return nullptr;}
    ICONINFO icon{};icon.fIcon=TRUE;icon.hbmColor=color;icon.hbmMask=mask;
    const auto result=CreateIconIndirect(&icon);DeleteObject(mask);DeleteObject(color);return result;
}

// Copy the executable artwork into a top-down native bitmap, then apply the
// supplied overlay. The original shared resource is never mutated or freed.
HICON indicator_icon_with_overlay(HICON original,const RasterImage& overlay,Rect bounds,unsigned size) {
    std::vector<std::uint8_t> maskBits(((std::size_t(size)+15)/16)*2*size,0);
    BITMAPV5HEADER info{};info.bV5Size=sizeof(info);info.bV5Width=static_cast<LONG>(size);info.bV5Height=-static_cast<LONG>(size);
    info.bV5Planes=1;info.bV5BitCount=32;info.bV5Compression=BI_BITFIELDS;
    info.bV5RedMask=0x00ff0000;info.bV5GreenMask=0x0000ff00;info.bV5BlueMask=0x000000ff;info.bV5AlphaMask=0xff000000;
    void* bits=nullptr;HBITMAP color=CreateDIBSection(nullptr,reinterpret_cast<BITMAPINFO*>(&info),DIB_RGB_COLORS,&bits,nullptr,0);
    if(!color || !bits){if(color)DeleteObject(color);return nullptr;}
    std::span pixels(static_cast<std::uint8_t*>(bits),std::size_t(size)*size*4);std::ranges::fill(pixels,0);
    HDC dc=CreateCompatibleDC(nullptr);if(!dc){DeleteObject(color);return nullptr;}
    const auto previous=SelectObject(dc,color);
    const bool rendered=previous && previous!=HGDI_ERROR && DrawIconEx(dc,0,0,original,size,size,0,nullptr,DI_NORMAL);
    if(previous && previous!=HGDI_ERROR)SelectObject(dc,previous);
    DeleteDC(dc);
    if(!rendered || !detail::composite_indicator_overlay(pixels,size,size,overlay.rgba(),overlay.width(),overlay.height(),bounds)){
        DeleteObject(color);return nullptr;
    }
    HBITMAP mask=CreateBitmap(static_cast<int>(size),static_cast<int>(size),1,1,maskBits.data());
    if(!mask){DeleteObject(color);return nullptr;}
    ICONINFO data{};data.fIcon=TRUE;data.hbmColor=color;data.hbmMask=mask;
    const auto result=CreateIconIndirect(&data);DeleteObject(mask);DeleteObject(color);return result;
}

// Shell-owned notification entries copy their image, while the retained icon
// handles allow entries to be restored after the Explorer process restarts.
NOTIFYICONDATAW indicator_record(HWND window,UINT id,HICON icon,std::wstring_view description) {
    NOTIFYICONDATAW value{};value.cbSize=sizeof(value);value.hWnd=window;value.uID=id;
    value.uFlags=NIF_MESSAGE|NIF_ICON|NIF_TIP|NIF_SHOWTIP;value.uCallbackMessage=indicator_message;value.hIcon=icon;
    const auto tip=detail::win32_indicator_tooltip(description);std::copy(tip.begin(),tip.end(),value.szTip);
    value.uVersion=NOTIFYICON_VERSION_4;return value;
}
bool add_indicator(NOTIFYICONDATAW& value) noexcept {
    if(!Shell_NotifyIconW(NIM_ADD,&value))return false;
    if(Shell_NotifyIconW(NIM_SETVERSION,&value))return true;
    Shell_NotifyIconW(NIM_DELETE,&value);return false;
}

// Explorer owns the displayed copy. COM apartment ownership is balanced even
// when the embedding thread has already selected a different apartment model.
bool set_taskbar_overlay(HWND window,HICON icon,const wchar_t* description) noexcept {
    const auto apartment=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    if(FAILED(apartment) && apartment!=RPC_E_CHANGED_MODE)return false;
    ITaskbarList3* taskbar=nullptr;
    auto status=CoCreateInstance(CLSID_TaskbarList,nullptr,CLSCTX_INPROC_SERVER,IID_ITaskbarList3,reinterpret_cast<void**>(&taskbar));
    if(SUCCEEDED(status)){
        status=taskbar->HrInit();
        if(SUCCEEDED(status))status=taskbar->SetOverlayIcon(window,icon,description);
        taskbar->Release();
    }
    if(SUCCEEDED(apartment))CoUninitialize();
    return SUCCEEDED(status);
}

// Workers signal an event, plus a coalesced window message for Win32's nested
// move/size loops. Detach and signal share the same lock: no recycled HWND or
// closed event handle can be used by a producer racing native teardown.
struct WakeGate final {
    std::mutex mutex;
    HANDLE event = nullptr;
    HWND window = nullptr;
    bool queued = false;
    void attach(HWND value) {
        std::lock_guard lock(mutex);
        event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!event) throw native_error("Cannot create GUI wake event");
        window = value;
    }
    void signal() {
        std::lock_guard lock(mutex);
        if (!event) return;
        SetEvent(event);
        if (window && !queued) queued=detail::post_win32_wake(window,wake_message,wake_retry_timer);
    }
    void consumed() {
        std::lock_guard lock(mutex);
        queued = false;
    }
    void retire_window() {
        std::lock_guard lock(mutex);
        window = nullptr;
        queued = false;
    }
    void detach() {
        std::lock_guard lock(mutex);
        window = nullptr;
        queued = false;
        if (event) { CloseHandle(event); event = nullptr; }
    }
    ~WakeGate() { detach(); }
};
}

struct Host::Impl {
    detail::NativeRetirement<Impl> retirement;

    enum class Phase { created, running, closing, closed };
    explicit Impl(HostOptions value) : options(detail::validate_options(std::move(value))),
        dispatch(std::make_shared<detail::DispatchState>(options.task_capacity, options.event_loop)),
        gate(std::make_shared<WakeGate>()) {

        state.size = options.size;
        state.title = options.title;
        state.text = "HelloGUI\n\nNative C++23 desktop host\niiSDKCore + iiSDKBuilder";
    }
    std::shared_ptr<detail::WidgetState> widgets;
    Widget legacy_text;
    bool mounting=false, application_driver=false, external_application=false, external_close_scheduled=false, embedded=false;
    Impl* parent=nullptr;
    std::vector<Impl*> children;
    std::shared_ptr<detail::NativeDialog> dialog;
    std::shared_ptr<MotionPreferences> motion_preferences=std::make_shared<MotionPreferences>();
    std::unique_ptr<runtime::FrameLoop> motion_frames;
    runtime::TaskToken cadence;
    detail::FrameDemand frame_demand;
    HMENU app_menu=nullptr;HACCEL shortcuts=nullptr;std::map<UINT,runtime::Task> menu_actions;bool fullscreen=false;LONG_PTR saved_style=0;RECT saved_bounds{};
    HostOptions options;
    std::shared_ptr<detail::DispatchState> dispatch;
    std::shared_ptr<PresentationStream> presentations=std::make_shared<PresentationStream>([this](runtime::Task task){return dispatch->loop.post(std::move(task));});
    std::shared_ptr<WakeGate> gate;
    std::unique_ptr<detail::Win32DeferredClose> external_close;
    std::unique_ptr<detail::Win32ParentHook> external_parent_hook;
    std::shared_ptr<detail::NativeCanvas> embedded_canvas;
    detail::ExternalCloseBarrier external_callback_barrier;
    const std::thread::id owner = std::this_thread::get_id();
    Phase phase = Phase::created;
    HostCallbacks callbacks;runtime::Task display_profile_handler;
    detail::HostActivity activity;
    detail::WindowForeground foreground;
    detail::Win32WindowVisibility window_visibility;
    WindowSnapshot state;
    HostStats statistics;
    detail::CanvasState canvas;
    detail::HostFailure failure;
    bool draining = false, opened_delivered = false;
    HWND window = nullptr;
    // Only the primary host owns notification entries and their callbacks.
    // A revision revokes already-posted actions whenever a presentation changes.
    struct IndicatorEpoch final { std::uint64_t revision=0; bool alive=true; };
    std::shared_ptr<IndicatorEpoch> indicator_epoch=std::make_shared<IndicatorEpoch>();
    NOTIFYICONDATAW indicator_main{}, indicator_action{};
    bool indicator_main_present=false, indicator_action_present=false;
    // Cache one immutable icon per executable host, independent of badges.
    std::shared_ptr<const RasterImage> alert_artwork;
    HICON indicator_action_image=nullptr;
    HICON indicator_badge_image=nullptr;
    std::shared_ptr<const RasterImage> indicator_badge_source;
    std::wstring indicator_badge_description;
    HICON indicator_icon_large=nullptr, indicator_icon_small=nullptr;
    HICON indicator_original_large=nullptr, indicator_original_small=nullptr;
    bool indicator_original_saved=false;
    std::shared_ptr<const RasterImage> indicator_overlay;
    Rect indicator_overlay_bounds{};
    runtime::Task indicator_main_callback, indicator_action_callback, indicator_failed_callback;
    UINT indicator_taskbar_created=0, indicator_button_created=0;
    bool indicator_button_ready=false, indicator_badge_pending=false;
    HWND external_parent = nullptr, external_previous_focus = nullptr;
    bool external_drop_registration=false;
    HINSTANCE instance = GetModuleHandleW(nullptr);
    std::wstring class_name;
    bool registered = false;
    UINT dpi = 96;
    DPI_AWARENESS_CONTEXT previous_dpi = nullptr;

    bool on_owner() const noexcept { return owner == std::this_thread::get_id(); }
    core::Result<void> ready() const {
        if (!on_owner()) return core::fail(core::ErrorCode::wrong_executor, "GUI access requires its owning UI thread");
        if (phase != Phase::running) return core::fail(core::ErrorCode::closed, "GUI window is not open");
        return {};
    }
    // Invoked before the HWND is destroyed; also invalidates queued callbacks.
    void remove_indicators() noexcept {
        indicator_epoch->alive=false;++indicator_epoch->revision;
        if(indicator_action_present)Shell_NotifyIconW(NIM_DELETE,&indicator_action);
        if(indicator_main_present)Shell_NotifyIconW(NIM_DELETE,&indicator_main);
        indicator_action_present=indicator_main_present=false;
        if(indicator_action_image){DestroyIcon(indicator_action_image);indicator_action_image=nullptr;}
        if(indicator_badge_image && indicator_button_ready && window)(void)set_taskbar_overlay(window,nullptr,L"");
        if(indicator_badge_image){DestroyIcon(indicator_badge_image);indicator_badge_image=nullptr;}
        indicator_badge_source.reset();indicator_badge_description.clear();indicator_button_ready=false;indicator_badge_pending=false;
        if(indicator_original_saved && window){
            SendMessageW(window,WM_SETICON,ICON_BIG,reinterpret_cast<LPARAM>(indicator_original_large));
            SendMessageW(window,WM_SETICON,ICON_SMALL,reinterpret_cast<LPARAM>(indicator_original_small));
        }
        if(indicator_icon_large)DestroyIcon(indicator_icon_large);
        if(indicator_icon_small)DestroyIcon(indicator_icon_small);
        indicator_icon_large=indicator_icon_small=nullptr;indicator_original_saved=false;indicator_overlay.reset();
        indicator_main_callback={};indicator_action_callback={};indicator_failed_callback={};
    }
    // Late failures are delivered through the same owner loop and revision
    // guard as clicks, so an app can retry without retaining a retired view.
    void report_indicator_failure() {
        auto callback=indicator_failed_callback;if(!callback)return;
        const auto revision=indicator_epoch->revision;auto epoch=std::weak_ptr(indicator_epoch);
        auto endpoint=std::weak_ptr<detail::DispatchState>(dispatch);
        (void)dispatch->track(dispatch->loop.post([endpoint,epoch,revision,callback=std::move(callback)] {
            const auto current=epoch.lock();const auto target=endpoint.lock();
            if(current&&current->alive&&current->revision==revision&&target&&target->accepting.load())
                (void)target->tasks.run(callback);
        }));
    }
    // Explorer may restart independently of the application. Re-register only
    // the latest entries; failure leaves the ordinary window fully usable.
    void restore_indicators() {
        indicator_button_ready=false;
        indicator_badge_pending=indicator_badge_image!=nullptr;
        const bool mainRestored=!indicator_main_present || add_indicator(indicator_main);
        const bool actionRestored=!indicator_action_present || add_indicator(indicator_action);
        if(!mainRestored || !actionRestored)report_indicator_failure();
    }
    // The shell creates taskbar buttons asynchronously, including after an
    // Explorer restart. Never call ITaskbarList3 before its readiness message.
    void restore_badge() {
        indicator_button_ready=true;
        if(!indicator_badge_image || set_taskbar_overlay(window,indicator_badge_image,indicator_badge_description.c_str())){
            indicator_badge_pending=false;return;
        }
        indicator_badge_pending=true;report_indicator_failure();
    }
    void activate_indicator(unsigned id,unsigned event) {
        const auto selection=detail::win32_indicator_activation(id,event);
        auto callback=selection==1&&indicator_main_present?indicator_main_callback:
                      selection==2&&indicator_action_present?indicator_action_callback:runtime::Task{};
        if(!callback)return;
        const auto revision=indicator_epoch->revision;auto epoch=std::weak_ptr(indicator_epoch);
        auto endpoint=std::weak_ptr<detail::DispatchState>(dispatch);
        (void)dispatch->track(dispatch->loop.post([endpoint,epoch,revision,callback=std::move(callback)] {
            const auto current=epoch.lock();const auto target=endpoint.lock();
            if(current&&current->alive&&current->revision==revision&&target&&target->accepting.load())
                (void)target->tasks.run(callback);
        }));
    }
    void remember_failure(std::string message, std::exception_ptr cause = {}) {
        if (!failure) failure = core::Error{core::ErrorCode::failed, std::move(message), cause};
    }
    int pixels(double value) const { return static_cast<int>(std::lround(value*dpi/96.0)); }
    RECT frame(Size size) const {
        RECT rectangle{0, 0, pixels(size.width), pixels(size.height)};
        if(options.chrome==WindowChrome::custom)return rectangle;
        if (!AdjustWindowRectExForDpi(&rectangle, WS_OVERLAPPEDWINDOW, FALSE, 0, dpi))
            throw native_error("Cannot calculate window frame");
        return rectangle;
    }
    void update_snapshot() {
        const auto target=embedded?external_parent:window;
        if (!target || phase == Phase::closed) return;
        RECT content{};
        if (!GetClientRect(target, &content)) throw native_error("Cannot read window size");
        const UINT current = GetDpiForWindow(target);
        if (current) dpi = current;
        state.backing_scale = dpi/96.0;
        state.size = {(content.right-content.left)/state.backing_scale,
                      (content.bottom-content.top)/state.backing_scale};
        state.visible = IsWindowVisible(target) != FALSE;
    }
    Impl* primary_host() noexcept {
        auto* host=this;
        while(host->parent)host=host->parent;
        return host;
    }
    void forget_foreground_window() noexcept {
        if(!parent)return;
        auto* primary=primary_host();
        if(primary->phase!=Phase::running)return;
        primary->guard([&]{primary->foreground.remove_window(this);primary->gate->signal();});
    }
    void did_close() noexcept {
        if (phase != Phase::running) return;
        phase = Phase::closing;
        activity.close();
        if(parent)forget_foreground_window();else foreground.close();
        dispatch->retire();
        if(!parent)dispatch->loop.request_stop();
        if (external_application) {
            // A native input or Core task may still be on the stack. Keep its
            // widget surface and pump alive until the foreign loop dispatches
            // our independent close endpoint.
            state.visible=false; state.closed=true; presentations->close();
            if(!schedule_external_close()) remember_failure("Cannot schedule external host close");
            return;
        }
        if(widgets){widgets->close();widgets.reset();}
        dialog.reset();auto closing=children;for(auto* child:closing){child->force_close();child->cleanup();}
        canvas.clear();
        state.visible = false;
        state.closed = true;presentations->close();
        phase = Phase::closed;
        if (parent) {
            if(auto notify=std::move(callbacks.closed))notify(); // Reserved parent task.
            return;
        }
        guard([&] { if (callbacks.closed) callbacks.closed(); });
    }
    bool schedule_external_close() noexcept {
        if(external_close_scheduled) return true;
        if(!external_close) return false;
        try {
            const auto scheduled=external_close->schedule([this,keep=retirement.pin()] {
                external_close_scheduled=false;
                if(!external_callback_barrier.admit()) return;
                auto callback=std::move(callbacks.closed);
                detail::HostFailure::Handler handler;
                try { handler=failure.handler_snapshot(); } catch (...) {}
                cleanup();
                try { if(callback) callback(); }
                catch (...) {
                    try { if(handler) handler({core::ErrorCode::failed,"External host close callback failed",std::current_exception()}); }
                    catch (...) {}
                }
            });
            external_close_scheduled=scheduled;
            return scheduled;
        } catch (...) { return false; }
    }
    void force_close() noexcept {
        if (phase == Phase::running) {
            canvas.clear();
            if (window) DestroyWindow(window);
            did_close();
        }
    }
    template<class Work> void guard(Work&& work) noexcept {
        try { work(); }
        catch (...) {
            remember_failure("iiGUI native callback failed", std::current_exception());
            force_close();
        }
    }
    bool may_close() noexcept {
        bool accepted = true;
        try { accepted = !callbacks.close_requested || callbacks.close_requested(); }
        catch (...) { remember_failure("iiGUI close callback failed", std::current_exception()); }
        return accepted;
    }
    void arm_timer() {
        if (window) KillTimer(window, deadline_timer);
        if (phase != Phase::running) return;
        const auto delay = detail::deadline_timeout(dispatch->loop.next_deadline());
        if (delay < 0) return;
        if (!delay) { gate->signal(); return; }
        if (!SetTimer(window, deadline_timer, static_cast<UINT>(delay), nullptr))
            throw native_error("Cannot arm GUI deadline timer");
    }
    runtime::FrameLoop* frames(){return options.frame_loop?options.frame_loop:motion_frames.get();}
    void frame_tick(){
        if(phase!=Phase::running)return;
        if(frames())(void)frames()->step();
        if(phase!=Phase::running)return;
        if(parent)drain();else if(widgets)dispatch->event([&]{widgets->present();});
        auto active=children;
        for(auto* child:active)
            if(std::ranges::find(children,child)!=children.end()&&child->phase==Phase::running)
                child->frame_tick();
    }
    void ensure_cadence(){
        if(parent){parent->ensure_cadence();return;}
        frame_demand.foreground(phase==Phase::running);
        frame_demand.continuous(options.frame_loop!=nullptr);
        if(!frame_demand.needed()){
            (void)cadence.cancel();cadence={};return;
        }
        if(cadence.pending())return;
        auto weak=std::weak_ptr<detail::DispatchState>(dispatch);
        auto scheduled=dispatch->track(dispatch->loop.every(std::chrono::milliseconds(16),[this,weak]{auto endpoint=weak.lock();if(!endpoint||!endpoint->accepting.load())return;(void)endpoint->tasks.run([&]{guard([&]{frame_tick();});});}));
        if(!scheduled)throw std::runtime_error("Cannot admit native frame cadence");cadence=scheduled.token;
    }
    detail::WidgetFrameHooks frame_hooks(){return {.frames=[this]()->core::Result<runtime::FrameLoop*>{if(!frames())motion_frames=std::make_unique<runtime::FrameLoop>(dispatch->loop);return frames();},.activity=[this](bool active){auto* primary=primary_host();primary->frame_demand.motion(active);primary->ensure_cadence();},.preferences=motion_preferences,.renderer=options.renderer,.events=[this]()->core::Result<runtime::EventLoop*>{return &dispatch->loop;},.presentations=presentations,.transparent_background=embedded,
        .application_icon=[this]{
            if(!alert_artwork)alert_artwork=application_artwork(instance);
            return alert_artwork;
        }};}
    void drain() noexcept {
        const auto keep=retirement.pin();
        if (retirement.requested()) {
            if(phase==Phase::running)force_close();
            if(parent && phase==Phase::closed)cleanup();
            return;
        }
        // A child uses its parent's native wake, even when the normal
        // shared event queue could not admit a close task.
        for(std::size_t i=0;i<children.size();){
            auto* child=children[i];
            if(child->retirement.requested())child->drain();
            if(i<children.size()&&children[i]==child)++i;
        }
        if (phase != Phase::running || draining) return;
        if(parent){guard([&]{if(!opened_delivered){opened_delivered=true;detail::deliver_host_opened(callbacks.opened);}if(widgets)dispatch->event([&]{widgets->present();});});return;}
        guard([&] {
            struct Reset final { bool& value; ~Reset() { value = false; } } reset{draining};
            draining = true;
            ++statistics.dispatches;
            if (!opened_delivered) {
                opened_delivered = true;
                detail::deliver_host_opened(callbacks.opened);
                if (phase == Phase::running) { activity.open(); foreground.open(); }
            }
            if (phase == Phase::running) dispatch->event([&]{activity.deliver();});
            if (phase == Phase::running) dispatch->event([&]{foreground.deliver();});
            if (phase == Phase::running) dispatch->loop.poll(options.budget);
            if (phase == Phase::running && dispatch->loop.state()==runtime::LoopState::stopped) force_close();
            if(phase==Phase::running&&widgets)dispatch->event([&]{widgets->present();});
            if (phase == Phase::running) canvas.flush(state.backing_scale, state.size.height);
            arm_timer();
        });
    }
    void paint() {
        PAINTSTRUCT paint_state{};
        if (!BeginPaint(window, &paint_state)) return;
        struct End final { HWND window; PAINTSTRUCT& state; ~End() { EndPaint(window,&state); } } end{window,paint_state};
        if (widgets) dispatch->event([&]{widgets->present();});
    }
    void leave_native_callback() noexcept {
        if(external_callback_barrier.leave() && !schedule_external_close())
            remember_failure("Cannot reschedule external host close");
    }
    struct CallbackScope final {
        Impl* owner;
        explicit CallbackScope(Impl* value):owner(value){owner->external_callback_barrier.enter();}
        ~CallbackScope(){owner->leave_native_callback();}
    };
    void synchronize_external_parent() {
        if(!external_parent || !IsWindow(external_parent))throw std::runtime_error("External parent is closed");
        const auto old_size=state.size;const auto old_scale=state.backing_scale;
        update_snapshot();
        if(old_size==state.size && old_scale==state.backing_scale)return;
        if(auto current=widgets){
            MSG event{external_parent,WM_SIZE,0,0,static_cast<DWORD>(GetMessageTime()),{}};
            (void)current->native_event(&event);
        }
        gate->signal();
        if(phase==Phase::running && opened_delivered && callbacks.resized)callbacks.resized(state.size);
    }
    std::optional<LRESULT> external_parent_event(HWND handle,UINT message,WPARAM w,LPARAM l) noexcept {
        if(phase!=Phase::running || handle!=external_parent)return {};
        if(message==WM_DESTROY || message==WM_NCDESTROY){force_close();return {};}
        if(message==WM_SIZE || message==WM_DPICHANGED){guard([&]{synchronize_external_parent();});return {};}
        // The external app owns paint validation and all non-input messages.
        if(message==WM_PAINT || message==WM_ERASEBKGND)return {};
        std::optional<LRESULT> result;
        guard([&]{
            if(auto current=widgets){
                MSG event{handle,message,w,l,static_cast<DWORD>(GetMessageTime()),{}};
                if(auto native=current->native_result(&event)){result=static_cast<LRESULT>(*native);return;}
                if(current->native_event(&event))result=0;
            }
        });
        return result;
    }
    static LRESULT CALLBACK procedure(HWND handle, UINT message, WPARAM wparam, LPARAM lparam) noexcept {
        auto* self = reinterpret_cast<Impl*>(GetWindowLongPtrW(handle, GWLP_USERDATA));
        if (message == WM_NCCREATE) {
            self = static_cast<Impl*>(reinterpret_cast<CREATESTRUCTW*>(lparam)->lpCreateParams);
            SetWindowLongPtrW(handle, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
            self->window = handle;
        }
        if (!self) return DefWindowProcW(handle, message, wparam, lparam);
        CallbackScope scope{self};
        if(self->indicator_taskbar_created && message==self->indicator_taskbar_created && self->phase==Phase::running){
            self->guard([&]{self->restore_indicators();});return 0;
        }
        if(self->indicator_button_created && message==self->indicator_button_created){
            if(self->phase==Phase::running)self->guard([&]{self->restore_badge();});
            else self->indicator_button_ready=true;
            return 0;
        }
        if(message==indicator_message && self->phase==Phase::running){
            self->guard([&]{self->activate_indicator(HIWORD(lparam),LOWORD(lparam));});return 0;
        }
        if(message==WM_ACTIVATEAPP && !self->parent && self->phase==Phase::running)
            self->guard([&]{self->activity.observe(wparam!=0);self->gate->signal();});
        if(self->phase==Phase::running && !self->application_driver &&
           (message==WM_SHOWWINDOW || message==WM_SIZE || message==WM_WINDOWPOSCHANGED))
            self->guard([&]{
                if(!self->window_visibility.update(message,wparam,lparam))return;
                auto* primary=self->primary_host();
                if(primary->phase==Phase::running){primary->foreground.set_window_visible(self,self->window_visibility.visible());primary->gate->signal();}
            });
        if(auto widgets=self->phase==Phase::running?self->widgets:nullptr){MSG event{handle,message,wparam,lparam,static_cast<DWORD>(GetMessageTime()),{}};
            if(auto result=widgets->native_result(&event))return static_cast<LRESULT>(*result);
            if(widgets->native_event(&event))return 0;}
        if(message==WM_COMMAND){auto found=self->menu_actions.find(LOWORD(wparam));if(found!=self->menu_actions.end()){self->guard([&]{if(found->second){auto task=found->second;(void)self->dispatch->track(self->dispatch->loop.post([weak=std::weak_ptr<detail::DispatchState>(self->dispatch),task=std::move(task)]{if(auto endpoint=weak.lock();endpoint&&endpoint->accepting.load())(void)endpoint->tasks.run(task);}));}});return 0;}}
        bool handled = true;
        LRESULT result = 0;
        self->guard([&] {
            switch (message) {
            case WM_NCCALCSIZE:
                if(self->options.chrome==WindowChrome::custom && wparam){
                    if(IsZoomed(handle)){
                        MONITORINFO monitor{sizeof(monitor)};
                        if(GetMonitorInfoW(MonitorFromWindow(handle,MONITOR_DEFAULTTONEAREST),&monitor)){
                            auto& content=reinterpret_cast<NCCALCSIZE_PARAMS*>(lparam)->rgrc[0];
                            content.left=std::max(content.left,monitor.rcWork.left);content.top=std::max(content.top,monitor.rcWork.top);
                            content.right=std::min(content.right,monitor.rcWork.right);content.bottom=std::min(content.bottom,monitor.rcWork.bottom);
                        }
                    }
                    result=0;break;
                }
                handled=false;break;
            case WM_NCHITTEST:
                if(self->options.chrome==WindowChrome::custom){
                    if(IsZoomed(handle)){result=HTCLIENT;break;}
                    RECT rect{};if(!GetWindowRect(handle,&rect)){handled=false;break;}
                    const auto border_x=GetSystemMetricsForDpi(SM_CXSIZEFRAME,self->dpi)+GetSystemMetricsForDpi(SM_CXPADDEDBORDER,self->dpi);
                    const auto border_y=GetSystemMetricsForDpi(SM_CYSIZEFRAME,self->dpi)+GetSystemMetricsForDpi(SM_CXPADDEDBORDER,self->dpi);
                    using E=detail::WindowResizeEdge;
                    const auto edge=detail::window_resize_edge(GET_X_LPARAM(lparam)-rect.left,GET_Y_LPARAM(lparam)-rect.top,
                        rect.right-rect.left,rect.bottom-rect.top,border_x,border_y);
                    switch(edge){case E::top_left:result=HTTOPLEFT;break;case E::top:result=HTTOP;break;case E::top_right:result=HTTOPRIGHT;break;
                    case E::right:result=HTRIGHT;break;case E::bottom_right:result=HTBOTTOMRIGHT;break;case E::bottom:result=HTBOTTOM;break;
                    case E::bottom_left:result=HTBOTTOMLEFT;break;case E::left:result=HTLEFT;break;case E::none:result=HTCLIENT;break;}
                    break;
                }
                handled=false;break;
            case wake_message: self->gate->consumed(); self->drain(); break;
            case WM_TIMER:
                if (wparam == wake_retry_timer) {
                    KillTimer(handle,wake_retry_timer);
                    self->gate->consumed(); self->drain(); break;
                }
                if (wparam != deadline_timer) { handled = false; break; }
                KillTimer(handle, deadline_timer);
                ++self->statistics.timer_wakes;
                self->drain(); break;
            case WM_PAINT: self->paint(); break;
            case WM_MOVE:
            case WM_DISPLAYCHANGE:
            case WM_SETTINGCHANGE:
                if (self->phase==Phase::running && self->opened_delivered && self->display_profile_handler)
                    self->display_profile_handler();
                handled=false;break;
            case WM_SIZE:
                if (self->phase == Phase::running) {
                    self->update_snapshot();
                    self->canvas.dirty = true;
                    self->gate->signal();
                    InvalidateRect(handle,nullptr,FALSE);
                    if (self->opened_delivered && self->callbacks.resized)
                        self->callbacks.resized(self->state.size);
                }
                break;
            case WM_GETMINMAXINFO: {
                const auto rectangle = self->frame(self->options.minimum_size);
                auto& limits = *reinterpret_cast<MINMAXINFO*>(lparam);
                limits.ptMinTrackSize = {rectangle.right-rectangle.left, rectangle.bottom-rectangle.top};
                break;
            }
            case WM_DPICHANGED: {
                self->dpi = HIWORD(wparam);
                const auto& rectangle = *reinterpret_cast<RECT*>(lparam);
                if (!SetWindowPos(handle, nullptr, rectangle.left, rectangle.top,
                    rectangle.right-rectangle.left, rectangle.bottom-rectangle.top,
                    SWP_NOZORDER | SWP_NOACTIVATE)) throw native_error("Cannot update DPI frame");
                if(self->phase!=Phase::running || self->window!=handle)break;
                // WM_SIZE may already have delivered the new metrics reentrantly.
                // If it did not, publish the scale-only transition exactly once.
                const auto before_size=self->state.size;
                const auto before_scale=self->state.backing_scale;
                self->update_snapshot();
                self->canvas.dirty=true;
                self->gate->signal();
                InvalidateRect(handle, nullptr, FALSE);
                if(self->opened_delivered && self->callbacks.resized &&
                   (before_size!=self->state.size || before_scale!=self->state.backing_scale))
                    self->callbacks.resized(self->state.size);
                break;
            }
            case WM_CLOSE: if (self->may_close()) self->force_close(); break;
            case WM_DESTROY: self->remove_indicators();self->gate->retire_window(); self->did_close(); break;
            case WM_NCDESTROY:
                SetWindowLongPtrW(handle, GWLP_USERDATA, 0);
                self->window = nullptr;
                handled = false; break;
            default: handled = false; break;
            }
        });
        return handled ? result : DefWindowProcW(handle, message, wparam, lparam);
    }
    void open_native() {
        if(!embedded){
            previous_dpi = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
            if (!previous_dpi) throw native_error("Cannot set UI thread DPI awareness");
        }
        dpi = GetDpiForSystem();
        if (!dpi) dpi = 96;
        class_name = L"iiGUI.Host."+std::to_wstring(reinterpret_cast<std::uintptr_t>(this));
        WNDCLASSEXW type{};
        type.cbSize = sizeof(type);
        type.style = CS_HREDRAW | CS_VREDRAW | CS_DBLCLKS;
        type.lpfnWndProc = procedure;
        type.hInstance = instance;
        type.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        // Resource 1 is the executable's conventional application icon. A
        // host without an icon resource keeps the operating system fallback.
        type.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
        if(!type.hIcon)type.hIcon=LoadIconW(nullptr, IDI_APPLICATION);
        type.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
        type.lpszClassName = class_name.c_str();
        if (!RegisterClassExW(&type)) throw native_error("Cannot register native window class");
        registered = true;
        indicator_taskbar_created=RegisterWindowMessageW(L"TaskbarCreated");
        indicator_button_created=RegisterWindowMessageW(L"TaskbarButtonCreated");
        if(embedded){
            window=CreateWindowExW(0,class_name.c_str(),L"",0,0,0,0,0,HWND_MESSAGE,nullptr,instance,this);
            if(!window)throw native_error("Cannot create embedded host wake endpoint");
            gate->attach(window);
            dispatch->connect([wake=gate]() noexcept {wake->signal();});
            phase=Phase::running;
        retirement.arm([wake=primary_host()->gate]{wake->signal();});
            external_previous_focus=GetFocus();
            external_parent_hook=std::make_unique<detail::Win32ParentHook>(external_parent,
                [this](HWND h,UINT message,WPARAM w,LPARAM l){return external_parent_event(h,message,w,l);},this,
                [](void* value)noexcept{static_cast<Impl*>(value)->external_callback_barrier.enter();},
                [](void* value)noexcept{static_cast<Impl*>(value)->leave_native_callback();});
            if(!(GetWindowLongPtrW(external_parent,GWL_EXSTYLE)&WS_EX_ACCEPTFILES)){
                DragAcceptFiles(external_parent,TRUE);external_drop_registration=true;
            }
            update_snapshot();ensure_cadence();gate->signal();return;
        }
        const auto rectangle = frame(options.size);
        const auto title = native_text(state.title);
        window = CreateWindowExW(0, class_name.c_str(), title.c_str(), WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
            CW_USEDEFAULT, CW_USEDEFAULT, rectangle.right-rectangle.left, rectangle.bottom-rectangle.top,
            nullptr, nullptr, instance, this);
        if (!window) throw native_error("Cannot create native GUI window");
        if (failure) throw std::runtime_error(failure->message);
        dpi = GetDpiForWindow(window);
        if (!dpi) dpi = 96;
        const auto actual_frame = frame(options.size);
        if (!SetWindowPos(window, nullptr, 0, 0, actual_frame.right-actual_frame.left,
            actual_frame.bottom-actual_frame.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED))
            throw native_error("Cannot size native GUI window");
        gate->attach(window);
        if(!parent)dispatch->connect([wake=gate]() noexcept { wake->signal(); });
        phase=Phase::running;
        retirement.arm([wake=primary_host()->gate]{wake->signal();});
        const bool show_window=detail::show_native_window(application_driver);
        if (show_window) {
            ShowWindow(window, SW_SHOWNORMAL);
            UpdateWindow(window);
        }
        if(show_window){
            window_visibility.seed(IsWindowVisible(window)!=FALSE,IsIconic(window)!=FALSE);
            auto* primary=primary_host();primary->foreground.open_window(this,window_visibility.visible());primary->gate->signal();
        }
        if(!parent)if(auto foreground=GetForegroundWindow()){
            DWORD process=0;GetWindowThreadProcessId(foreground,&process);
            if(process)activity.observe(process==GetCurrentProcessId());
        }
        update_snapshot();
        if(!parent)ensure_cadence();
        gate->signal();
    }
    void execute() {
        while (phase == Phase::running) {
            const HANDLE event = gate->event; // Only the owner detaches, after this loop.
            const auto wake = MsgWaitForMultipleObjectsEx(1, &event, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
            if (wake == WAIT_FAILED) throw native_error("Cannot wait for native GUI events");
            // Bound each native turn, so an input flood cannot starve Core tasks.
            MSG message{};
            for (int count = 0; count < 64 && phase == Phase::running &&
                 PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE); ++count) {
                if (message.message == WM_QUIT) {
                    remember_failure("Native thread quit before its iiGUI window closed");
                    force_close();
                    break;
                }
                if(shortcuts&&TranslateAcceleratorW(window,shortcuts,&message))continue;
                TranslateMessage(&message);
                DispatchMessageW(&message);
            }
            if (wake == WAIT_OBJECT_0) drain();
        }
    }
    void cleanup() {
        const auto keep=retirement.finish();
        remove_indicators();
        activity.close();
        if(parent)forget_foreground_window();else foreground.close();
        dispatch->retire();
        if(!parent)dispatch->loop.request_stop();
        external_parent_hook.reset();
        if(widgets){widgets->close();widgets.reset();}dialog.reset();(void)cadence.cancel();
        embedded_canvas.reset();
        if(embedded && external_parent && IsWindow(external_parent)){
            if(external_drop_registration)DragAcceptFiles(external_parent,FALSE);
            if(external_previous_focus && external_previous_focus!=external_parent &&
               IsWindow(external_previous_focus) && GetFocus()==external_parent)
                SetFocus(external_previous_focus);
        }
        external_parent=nullptr;external_previous_focus=nullptr;external_drop_registration=false;
        if(parent){std::erase(parent->children,this);parent=nullptr;}
        if (auto detached=dispatch->disconnect(); !detached)
            remember_failure(detached.error().message,detached.error().cause);
        gate->detach();
        canvas.clear();
        if (window) {
            KillTimer(window, deadline_timer);
            SetWindowLongPtrW(window, GWLP_USERDATA, 0);
            DestroyWindow(window);
            window = nullptr;
        }
        if (registered) { UnregisterClassW(class_name.c_str(), instance); registered = false; }
        if (previous_dpi) { SetThreadDpiAwarenessContext(previous_dpi); previous_dpi = nullptr; }
        if(shortcuts){DestroyAcceleratorTable(shortcuts);shortcuts=nullptr;}if(app_menu){DestroyMenu(app_menu);app_menu=nullptr;}menu_actions.clear();
        external_close.reset();
        callbacks = {};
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
    if (!is_ui_thread()) return core::fail(core::ErrorCode::wrong_executor, "Host::run requires its owning UI thread");
    if (impl_->phase != Impl::Phase::created)
        return core::fail(impl_->phase == Impl::Phase::running ? core::ErrorCode::busy : core::ErrorCode::closed,
                          "Host::run is single use and cannot reenter");
    if (active_host.test_and_set()) return core::fail(core::ErrorCode::busy, "iiGUI requires a standalone application host");
    struct Release final { ~Release() { active_host.clear(); } } release;
    impl_->callbacks=impl_->dispatch->protect(std::move(callbacks));
    try { impl_->open_native(); impl_->execute(); }
    catch (const std::exception& error) {
        impl_->remember_failure(std::string("Cannot run Win32 GUI host: ")+error.what(), std::current_exception());
        impl_->force_close();
    } catch (...) {
        impl_->remember_failure("Cannot run Win32 GUI host", std::current_exception());
        impl_->force_close();
    }
    impl_->cleanup();
    if (impl_->failure) return std::unexpected(*impl_->failure);
    return {};
}
core::Result<void> Host::set_title(std::string_view title) {
    if (auto ready = impl_->ready(); !ready) return ready;
    if (impl_->embedded) return core::fail(core::ErrorCode::invalid_argument,"The external application controls its window");
    if (!detail::valid_title(title) || title.size() > INT_MAX)
        return core::fail(core::ErrorCode::invalid_argument, "Title must be UTF-8 without NUL and fit native text limits");
    const auto native = native_text(title);
    if (!SetWindowTextW(impl_->window, native.c_str())) return core::fail(core::ErrorCode::failed, "Cannot set native window title");
    impl_->state.title = title;
    return {};
}
core::Result<void> Host::set_text(std::string_view text) {
    if (auto ready = impl_->ready(); !ready) return ready;
    if (!detail::valid_title(text) || text.size()>65536)
        return core::fail(core::ErrorCode::invalid_argument, "Display text must be valid UTF-8 without NUL, up to 64 KiB");
    if (impl_->widgets && !impl_->legacy_text.snapshot())
        return core::fail(core::ErrorCode::busy, "Use the mounted widget's text property");
    if (impl_->widgets) {
        if (impl_->state.text == text) return {};
        auto changed = impl_->legacy_text.set_text(std::string(text));
        if (!changed) return changed;
        impl_->state.text = text;
        return {};
    }
    Widget label;
    auto mounted = mount_widgets([&](WidgetBuilder& builder)->core::Result<void> {
        return detail::build_legacy_text(builder, text, label);
    });
    if (!mounted) return std::unexpected(mounted.error());
    impl_->legacy_text=label;
    impl_->state.text=text;
    return {};
}
core::Result<void> Host::set_content_size(Size size) {
    if (auto ready = impl_->ready(); !ready) return ready;
    if (impl_->embedded) return core::fail(core::ErrorCode::invalid_argument,"The external application controls its window");
    if (!detail::valid_content_size(size, impl_->options))
        return core::fail(core::ErrorCode::invalid_argument, "Content size is outside native/minimum bounds");
    const auto rectangle = impl_->frame(size);
    if (!SetWindowPos(impl_->window, nullptr, 0, 0, rectangle.right-rectangle.left,
        rectangle.bottom-rectangle.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE))
        return core::fail(core::ErrorCode::failed, "Cannot resize native content");
    impl_->update_snapshot();
    return {};
}
core::Result<void> Host::set_window_geometry(const WindowGeometry& update) {
    if(auto ready=impl_->ready();!ready)return ready;
    if(impl_->embedded)return core::fail(core::ErrorCode::invalid_argument,"The external application controls its window");
    impl_->update_snapshot();
    const WindowGeometryValue previous{impl_->state.title,impl_->state.size,impl_->options.minimum_size};
    auto next=resolve_window_geometry(previous,update);if(!next)return std::unexpected(next.error());
    const auto title=native_text(next->title),old_title=native_text(previous.title);
    const auto rectangle=impl_->frame(next->size);
    if(next->title!=previous.title&&!SetWindowTextW(impl_->window,title.c_str()))
        return core::fail(core::ErrorCode::failed,"Cannot set native window title");
    impl_->options.minimum_size=next->minimum_size;
    if(next->size!=previous.size&&!SetWindowPos(impl_->window,nullptr,0,0,rectangle.right-rectangle.left,rectangle.bottom-rectangle.top,SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE)){
        impl_->options.minimum_size=previous.minimum_size;
        if(next->title!=previous.title)SetWindowTextW(impl_->window,old_title.c_str());
        return core::fail(core::ErrorCode::failed,"Cannot resize native window");
    }
    impl_->state.title=next->title;impl_->update_snapshot();return {};
}
core::Result<void> Host::request_close() {
    if(is_ui_thread() && impl_->external_application && impl_->phase==Impl::Phase::closing) {
        if(impl_->schedule_external_close()) return {};
        return core::fail(core::ErrorCode::failed,"Cannot schedule external host close");
    }
    if (auto ready = impl_->ready(); !ready) return ready;
    SendMessageW(impl_->window, WM_CLOSE, 0, 0);
    return {};
}
core::Result<void> Host::set_canvas(CanvasFrame frame) {
    if (auto ready = impl_->ready(); !ready) return ready;
    if (impl_->embedded) return core::fail(core::ErrorCode::unsupported,"Use mounted widgets for an external composition surface");
    if(frame.renderer==Renderer::automatic)frame.renderer=impl_->options.renderer;
    if(impl_->mounting)return core::fail(core::ErrorCode::busy,"A widget factory is active");
    if(impl_->widgets){impl_->widgets->close();impl_->widgets.reset();}
    auto result = impl_->canvas.set(std::move(frame), impl_->window, nullptr, impl_->state.backing_scale,impl_->presentations);
    if (result) impl_->gate->signal();
    return result;
}
core::Result<void> Host::clear_canvas() {
    if (auto ready = impl_->ready(); !ready) return ready;
    impl_->canvas.clear();
    InvalidateRect(impl_->window,nullptr,FALSE);
    return {};
}
core::Result<GraphicsInfo> Host::graphics_info() const {
    if (auto ready = impl_->ready(); !ready) return std::unexpected(ready.error());
    if(impl_->widgets)return impl_->widgets->graphics_info();
    return impl_->canvas.info();
}
core::Result<PixelBuffer> Host::capture_canvas() {
    if (auto ready = impl_->ready(); !ready) return std::unexpected(ready.error());
    if(impl_->widgets)return impl_->widgets->capture();
    return impl_->canvas.capture(impl_->state.backing_scale, impl_->state.size.height);
}
core::Result<std::reference_wrapper<runtime::EventLoop>> Host::event_loop() {
    if (auto ready=impl_->ready(); !ready) return std::unexpected(ready.error());
    return std::ref(impl_->dispatch->loop);
}
core::Result<WindowSnapshot> Host::snapshot() const {
    if (!is_ui_thread()) return core::fail(core::ErrorCode::wrong_executor, "Snapshot requires its owning UI thread");
    if (impl_->phase == Impl::Phase::created) return core::fail(core::ErrorCode::closed, "Window has not opened");
    impl_->update_snapshot();
    return impl_->state;
}
core::Result<DisplayPixels> Host::display_pixels() const {
    if (auto ready=impl_->ready(); !ready) return std::unexpected(ready.error());
    MONITORINFO info{sizeof(info)};
    const HMONITOR monitor=MonitorFromWindow(impl_->embedded?impl_->external_parent:impl_->window,MONITOR_DEFAULTTONEAREST);
    if (!monitor || !GetMonitorInfoW(monitor,&info))
        return core::fail(core::ErrorCode::busy,"The window display is not yet available");
    const auto width=std::int64_t(info.rcMonitor.right)-info.rcMonitor.left;
    const auto height=std::int64_t(info.rcMonitor.bottom)-info.rcMonitor.top;
    if (width<=0 || height<=0) return core::fail(core::ErrorCode::failed,"The display dimensions are invalid");
    const auto pixels=detail::checked_display_pixels(std::uint64_t(width),std::uint64_t(height));
    if (!pixels) return core::fail(core::ErrorCode::failed,"The display dimensions are invalid");
    return *pixels;
}
core::Result<DisplayPhysicalSize> Host::display_physical_size() const {
    if (auto ready=impl_->ready(); !ready) return std::unexpected(ready.error());
    MONITORINFOEXW info{};info.cbSize=sizeof(info);
    const HMONITOR monitor=MonitorFromWindow(impl_->embedded?impl_->external_parent:impl_->window,MONITOR_DEFAULTTONEAREST);
    if (!monitor || !GetMonitorInfoW(monitor,reinterpret_cast<MONITORINFO*>(&info)))
        return core::fail(core::ErrorCode::busy,"The window display is not yet available");
    HDC dc=CreateDCW(L"DISPLAY",info.szDevice,nullptr,nullptr);
    if (!dc) return core::fail(core::ErrorCode::unsupported,"The display has no physical-size device context");
    auto width=GetDeviceCaps(dc,HORZSIZE),height=GetDeviceCaps(dc,VERTSIZE);DeleteDC(dc);
    if (width<=0 || height<=0)
        return core::fail(core::ErrorCode::unsupported,"The display does not report its physical dimensions");
    const auto pixelWidth=std::int64_t(info.rcMonitor.right)-info.rcMonitor.left;
    const auto pixelHeight=std::int64_t(info.rcMonitor.bottom)-info.rcMonitor.top;
    if (pixelWidth<=0 || pixelHeight<=0) return core::fail(core::ErrorCode::busy,"The display mode is unavailable");
    if (width!=height && pixelWidth!=pixelHeight && (width>height)!=(pixelWidth>pixelHeight))
        std::swap(width,height);
    return DisplayPhysicalSize{double(width),double(height)};
}
core::Result<DisplayColorProfile> Host::display_color_profile(std::size_t maximum_bytes) const {
    if (auto ready=impl_->ready(); !ready) return std::unexpected(ready.error());
    if (!maximum_bytes) return core::fail(core::ErrorCode::invalid_argument,"A display profile byte limit is required");
    MONITORINFOEXW info{};info.cbSize=sizeof(info);
    const auto monitor=MonitorFromWindow(impl_->embedded?impl_->external_parent:impl_->window,MONITOR_DEFAULTTONEAREST);
    if (!monitor || !GetMonitorInfoW(monitor,reinterpret_cast<MONITORINFO*>(&info)))
        return core::fail(core::ErrorCode::busy,"The window display is not yet available");
    HDC dc=CreateDCW(L"DISPLAY",info.szDevice,nullptr,nullptr);
    if (!dc) return core::fail(core::ErrorCode::unsupported,"The display has no color profile device context");
    struct ReleaseDC final {HDC dc;~ReleaseDC(){DeleteDC(dc);}} release{dc};
    try {
        DWORD length=0;
        (void)GetICMProfileW(dc,&length,nullptr);
        if (!length || length>32768) return core::fail(core::ErrorCode::unsupported,"The display ICC profile path is unavailable");
        std::wstring path(length,L'\0');
        if (!GetICMProfileW(dc,&length,path.data())) return core::fail(core::ErrorCode::unsupported,"Cannot obtain the display ICC profile path");
        HANDLE file=CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
        if (file==INVALID_HANDLE_VALUE) return core::fail(core::ErrorCode::unsupported,"Cannot open the display ICC profile");
        struct ReleaseFile final {HANDLE value;~ReleaseFile(){CloseHandle(value);}} close{file};
        LARGE_INTEGER size{};
        if (!GetFileSizeEx(file,&size) || size.QuadPart<=0) return core::fail(core::ErrorCode::failed,"The display ICC profile has no valid size");
        if (std::uint64_t(size.QuadPart)>maximum_bytes || std::uint64_t(size.QuadPart)>std::numeric_limits<DWORD>::max())
            return core::fail(core::ErrorCode::out_of_range,"The display ICC profile exceeds its byte limit");
        DisplayColorProfile result;result.bytes.resize(static_cast<std::size_t>(size.QuadPart));
        DWORD count=0;
        if (!ReadFile(file,result.bytes.data(),static_cast<DWORD>(result.bytes.size()),&count,nullptr) || count!=result.bytes.size())
            return core::fail(core::ErrorCode::failed,"Cannot read the complete display ICC profile");
        return result;
    } catch (...) { return core::fail(core::ErrorCode::failed,"Cannot copy the display ICC profile",std::current_exception()); }
}
core::Result<HostStats> Host::stats() const {
    if (!is_ui_thread()) return core::fail(core::ErrorCode::wrong_executor, "Stats require their owning UI thread");
    auto result = impl_->statistics;
    result.loop = impl_->dispatch->loop.stats();
    result.host = impl_->dispatch->host_stats();
    return result;
}
} // namespace ii::gui

namespace ii::gui {

core::Result<void> Host::show_external(HostCallbacks callbacks){
    if(!is_ui_thread())return core::fail(core::ErrorCode::wrong_executor,"External host requires its owner thread");
    if(impl_->phase!=Impl::Phase::created)return core::fail(core::ErrorCode::busy,"External host is single use");
    if(impl_->options.event_loop || impl_->options.frame_loop)
        return core::fail(core::ErrorCode::invalid_argument,"External host requires its own event pump");
    if(impl_->activity.has_handler() || impl_->foreground.has_handler())
        return core::fail(core::ErrorCode::invalid_argument,"The external application owns lifecycle notifications");
    impl_->external_application=true;
    impl_->callbacks=impl_->dispatch->protect(std::move(callbacks));
    try {
        impl_->external_close=std::make_unique<detail::Win32DeferredClose>();
        impl_->open_native();
        // The borrowing application owns the thread's DPI context after the
        // window is created; do not leave it changed until the host closes.
        if(impl_->previous_dpi) {
            if(!SetThreadDpiAwarenessContext(impl_->previous_dpi)) throw native_error("Cannot restore UI thread DPI awareness");
            impl_->previous_dpi=nullptr;
        }
        return {};
    } catch (...) {
        auto cause=std::current_exception();
        impl_->cleanup();
        return core::fail(core::ErrorCode::failed,"Cannot open external host window",cause);
    }
}
core::Result<void> Host::attach_external(void* parent,HostCallbacks callbacks){
    if(!is_ui_thread())return core::fail(core::ErrorCode::wrong_executor,"External surface requires its owner thread");
    if(impl_->phase!=Impl::Phase::created)return core::fail(core::ErrorCode::busy,"External host is single use");
    auto window=static_cast<HWND>(parent);
    if(!window || !IsWindow(window))return core::fail(core::ErrorCode::invalid_argument,"A live external parent window is required");
    DWORD process=0;const auto thread=GetWindowThreadProcessId(window,&process);
    if(process!=GetCurrentProcessId() || thread!=GetCurrentThreadId())
        return core::fail(core::ErrorCode::wrong_executor,"External parent must belong to this process and owner thread");
    if(impl_->application_driver || impl_->options.event_loop || impl_->options.frame_loop)
        return core::fail(core::ErrorCode::invalid_argument,"External surface requires its own event pump");
    if(impl_->options.renderer==Renderer::vulkan)
        return core::fail(core::ErrorCode::unsupported,"Embedded surfaces require the transparent native renderer");
    if(impl_->activity.has_handler() || impl_->foreground.has_handler())
        return core::fail(core::ErrorCode::invalid_argument,"The external application owns lifecycle notifications");
    impl_->external_application=true;impl_->embedded=true;impl_->external_parent=window;
    impl_->options.renderer=Renderer::native;impl_->callbacks=impl_->dispatch->protect(std::move(callbacks));
    try{
        impl_->external_close=std::make_unique<detail::Win32DeferredClose>();
        impl_->open_native();
        return {};
    }catch(...){
        auto cause=std::current_exception();impl_->cleanup();
        return core::fail(core::ErrorCode::failed,"Cannot attach external host surface",cause);
    }
}
core::Result<void> Host::external_parent_resized(){
    if(auto ready=impl_->ready();!ready)return ready;
    if(!impl_->embedded)return core::fail(core::ErrorCode::invalid_argument,"An attached external surface is required");
    if(!impl_->external_parent || !IsWindow(impl_->external_parent))
        return core::fail(core::ErrorCode::closed,"The external parent is closed");
    Impl::CallbackScope scope{impl_.get()};
    try{impl_->synchronize_external_parent();return {};}
    catch(...){return core::fail(core::ErrorCode::failed,"Cannot update external parent geometry",std::current_exception());}
}
core::Result<void*> Host::clipboard_endpoint(){
    if(auto ready=impl_->ready();!ready)return std::unexpected(ready.error());
    return static_cast<void*>(impl_->window);
}
core::Result<void> Host::show(Host& parent,HostCallbacks callbacks){
    if(!is_ui_thread()||!parent.is_ui_thread())return core::fail(core::ErrorCode::wrong_executor,"Native windows require the UI owner thread");
    if(this==&parent||impl_->application_driver)return core::fail(core::ErrorCode::invalid_argument,"A secondary window cannot be an application driver");
    if(parent.impl_->external_application)return core::fail(core::ErrorCode::unsupported,"External Windows hosts cannot own secondary hosts");
    if(impl_->phase!=Impl::Phase::created)return core::fail(core::ErrorCode::busy,"Window was already opened");
    if(impl_->activity.has_handler()||impl_->foreground.has_handler())return core::fail(core::ErrorCode::invalid_argument,"Application lifecycle belongs to the primary host");
    if(auto ready=parent.impl_->ready();!ready)return ready;
    if(impl_->options.event_loop&&impl_->options.event_loop!=&parent.impl_->dispatch->loop)return core::fail(core::ErrorCode::invalid_argument,"Secondary windows must share their parent's EventLoop");
    if(impl_->options.frame_loop)return core::fail(core::ErrorCode::invalid_argument,"A secondary window manages its own display cadence");
    if(auto reserved=detail::reserve_child_close(parent.impl_->dispatch,callbacks.closed);!reserved)return reserved;
    try{impl_->parent=parent.impl_.get();impl_->options.event_loop=&parent.impl_->dispatch->loop;impl_->dispatch=std::make_shared<detail::DispatchState>(impl_->options.task_capacity,impl_->options.event_loop);impl_->callbacks=impl_->dispatch->protect(std::move(callbacks));parent.impl_->children.push_back(impl_.get());impl_->open_native();return {};}catch(...){impl_->cleanup();return core::fail(core::ErrorCode::failed,"Cannot open a native secondary window",std::current_exception());}
}
core::Result<WidgetMount> Host::mount_widgets(WidgetFactory factory){return mount_widgets(std::move(factory),WidgetAppearance{});}
core::Result<WidgetMount> Host::mount_widgets(WidgetFactory factory,const WidgetAppearance& appearance){
    if(auto ready=impl_->ready();!ready)return std::unexpected(ready.error());if(!factory)return core::fail(core::ErrorCode::invalid_argument,"Native widget factory is empty");if(impl_->mounting)return core::fail(core::ErrorCode::busy,"A widget factory is active");
    Impl::CallbackScope callback_scope{impl_.get()};
    struct Reset final{bool& value;~Reset(){value=false;}}reset{impl_->mounting};impl_->mounting=true;
    try{
        auto hooks=impl_->frame_hooks();hooks.window_geometry=[this](const WindowGeometry& value){return set_window_geometry(value);};
        auto replacement=std::make_shared<detail::WidgetState>([host=impl_.get()](runtime::Task work){host->guard([&]{if(host->phase==Impl::Phase::running)host->dispatch->event(work);});},appearance,std::move(hooks));
        if(auto built=replacement->construct(std::move(factory));!built)return std::unexpected(built.error());
        if(auto ready=impl_->ready();!ready)return std::unexpected(ready.error());
        auto composition=impl_->embedded_canvas;
        if(impl_->embedded){
            if(!composition)composition=std::make_shared<detail::NativeCanvas>(
                detail::NativeCanvas::DirectCompositionParent{impl_->external_parent},Acceleration::prefer_hardware,impl_->presentations);
            auto wake=impl_->gate;
            auto attached=replacement->attach(impl_->external_parent,[composition,wake](void* parent,detail::WidgetSurfaceCallbacks callbacks){
                return std::make_unique<detail::NativeWidgetSurface>(parent,std::move(callbacks),composition,[wake]{wake->signal();});
            });
            if(!attached)return std::unexpected(attached.error());
        }else if(auto attached=replacement->attach(impl_->window,detail::make_native_widget_surface);!attached)
            return std::unexpected(attached.error());
        if(auto committed=replacement->commit_window_properties();!committed)return std::unexpected(committed.error());
        impl_->canvas.clear();if(impl_->widgets)impl_->widgets->close();impl_->widgets=std::move(replacement);
        impl_->embedded_canvas=std::move(composition);
        auto published=impl_->widgets;published->commit_publication();
        if(auto alive=published->ready();!alive)return std::unexpected(alive.error());return WidgetMount(published);
    }catch(...){return core::fail(core::ErrorCode::failed,"Native widget factory failed",std::current_exception());}
}
core::Result<void> Host::unmount_widgets(){
    if(auto ready=impl_->ready();!ready)return ready;
    if(impl_->mounting)return core::fail(core::ErrorCode::busy,"A widget factory is active");
    Impl::CallbackScope scope{impl_.get()};
    if(impl_->widgets){impl_->widgets->close();impl_->widgets.reset();}
    if(!impl_->embedded || !impl_->embedded_canvas){impl_->embedded_canvas.reset();return {};}
    // A native input callback may still retain the old surface. Keep its
    // compositor until the next requested pump turn so a reentrant remount
    // can reuse it instead of colliding with the existing HWND target.
    auto weak=std::weak_ptr<detail::DispatchState>(impl_->dispatch);
    try{
        auto submitted=impl_->dispatch->track(impl_->dispatch->loop.post([host=impl_.get(),weak]{
            auto endpoint=weak.lock();
            if(endpoint && endpoint->accepting.load() && host->phase==Impl::Phase::running && !host->widgets)
                host->embedded_canvas.reset();
        }));
        if(submitted)return {};
    }catch(...){}
    // If admission fails, the in-flight surface still owns the compositor
    // until its callback returns; it is not retained indefinitely by Host.
    impl_->embedded_canvas.reset();
    return core::fail(core::ErrorCode::failed,"Cannot defer external surface retirement");
}
core::Result<void> Host::unmount_widgets(const WidgetMount& expected){auto owner=expected.state_.lock();if(!owner)return core::fail(core::ErrorCode::closed,"Widget generation is closed");if(owner!=impl_->widgets)return core::fail(core::ErrorCode::invalid_argument,"Widget generation belongs to another host");return unmount_widgets();}
core::Result<void> Host::choose_file(FileDialogOptions options,FileDialogCompletion completion){
    if(auto ready=impl_->ready();!ready)return ready;if(impl_->dialog)return core::fail(core::ErrorCode::busy,"A native file dialog is already open");
    if(!completion||!detail::valid_dialog(options))return core::fail(core::ErrorCode::invalid_argument,"Invalid file dialog options");
    auto delivery=detail::reserve_file_dialog(impl_->dispatch,
        [weak=std::weak_ptr(impl_.pin()),completion=std::move(completion)](auto result)mutable{
            auto host=weak.lock();
            if(!host||!host->dispatch->accepting.load())return;
            host->dialog.reset();
            completion(std::move(result));
        });
    if(!delivery)return std::unexpected(delivery.error());
    auto opened=detail::native_file_dialog(impl_->embedded?impl_->external_parent:impl_->window,
        std::move(options),executor(),std::move(*delivery));
    if(!opened)return std::unexpected(opened.error());
    impl_->dialog=std::move(*opened);
    return {};
}

}

namespace ii::gui {
// Publish only after conversion succeeds. On a Shell failure, attempt to put
// back the previous entry and return an error; the app owns any retry policy.
core::Result<void> Host::set_desktop_indicator(DesktopIndicatorState value) {
    if(auto ready=impl_->ready();!ready)return ready;
    if(impl_->parent || impl_->external_application || impl_->embedded)
        return core::fail(core::ErrorCode::invalid_argument,"Desktop indicators belong to the primary application host");
    if(!valid_desktop_indicator(value))return core::fail(core::ErrorCode::invalid_argument,"Invalid desktop indicator state");
    if(!value.badge.empty() && !value.badge_image)
        return core::fail(core::ErrorCode::invalid_argument,"Windows badges require an application-supplied image");
    try {
        struct IconGuard final {HICON value=nullptr;~IconGuard(){if(value)DestroyIcon(value);}} action,largeIcon,smallIcon,badge;
        const bool wantAction=value.status_visible && value.action_icon && static_cast<bool>(value.action_activated);
        if(wantAction){action.value=indicator_icon(*value.action_icon);if(!action.value)return core::fail(core::ErrorCode::failed,"Cannot prepare system tray action icon");}
        HICON appIcon=LoadIconW(impl_->instance,MAKEINTRESOURCEW(1));
        if(!appIcon)appIcon=LoadIconW(nullptr,IDI_APPLICATION);
        if(!appIcon)return core::fail(core::ErrorCode::failed,"Application icon is unavailable");
        const bool overlayChanged=impl_->indicator_overlay!=value.icon_overlay ||
                                  (value.icon_overlay && impl_->indicator_overlay_bounds!=value.icon_overlay_bounds);
        if(overlayChanged && value.icon_overlay){
            const auto resource=static_cast<HICON>(LoadImageW(impl_->instance,MAKEINTRESOURCEW(1),IMAGE_ICON,256,256,LR_SHARED));
            const auto base=resource?resource:appIcon;
            const auto smallSize=static_cast<unsigned>(std::max(1,GetSystemMetrics(SM_CXSMICON)));
            largeIcon.value=indicator_icon_with_overlay(base,*value.icon_overlay,value.icon_overlay_bounds,256);
            smallIcon.value=indicator_icon_with_overlay(base,*value.icon_overlay,value.icon_overlay_bounds,smallSize);
            if(!largeIcon.value || !smallIcon.value)return core::fail(core::ErrorCode::failed,"Cannot prepare application date icon");
        }
        const auto desiredBadge=value.badge.empty()?std::shared_ptr<const RasterImage>{}:value.badge_image;
        auto badgeDescription=native_text(value.badge_accessibility.empty()?value.badge:value.badge_accessibility);
        const bool badgeChanged=impl_->indicator_badge_source!=desiredBadge || impl_->indicator_badge_description!=badgeDescription;
        if(badgeChanged && desiredBadge){
            badge.value=indicator_icon(*desiredBadge);
            if(!badge.value)return core::fail(core::ErrorCode::failed,"Cannot prepare taskbar badge");
        }
        auto main=indicator_record(impl_->window,1,appIcon,native_text(value.status_accessibility.empty()?value.status_text:value.status_accessibility));
        auto secondary=indicator_record(impl_->window,2,action.value,native_text(value.action_accessibility));
        const auto publish=[](NOTIFYICONDATAW& entry,bool exists){
            return exists ? (Shell_NotifyIconW(NIM_MODIFY,&entry)!=FALSE || add_indicator(entry)) : add_indicator(entry);
        };
        const bool badgeApplied=(badgeChanged || impl_->indicator_badge_pending) && impl_->indicator_button_ready;
        const auto nextBadge=badgeChanged?badge.value:impl_->indicator_badge_image;
        if(badgeApplied && !set_taskbar_overlay(impl_->window,nextBadge,badgeDescription.c_str()))
            return core::fail(core::ErrorCode::failed,"Cannot publish taskbar badge");
        const auto rollbackBadge=[&] {
            if(badgeApplied)(void)set_taskbar_overlay(impl_->window,impl_->indicator_badge_image,impl_->indicator_badge_description.c_str());
        };
        if(value.status_visible && !publish(main,impl_->indicator_main_present)){
            rollbackBadge();
            return core::fail(core::ErrorCode::failed,"Cannot publish system tray icon");
        }
        if(wantAction && !publish(secondary,impl_->indicator_action_present)) {
            if(impl_->indicator_main_present)(void)publish(impl_->indicator_main,true);
            else if(value.status_visible)Shell_NotifyIconW(NIM_DELETE,&main);
            rollbackBadge();
            return core::fail(core::ErrorCode::failed,"Cannot publish system tray action");
        }
        if(!wantAction && impl_->indicator_action_present)Shell_NotifyIconW(NIM_DELETE,&impl_->indicator_action);
        if(!value.status_visible && impl_->indicator_main_present)Shell_NotifyIconW(NIM_DELETE,&impl_->indicator_main);
        if(overlayChanged){
            if(value.icon_overlay && !impl_->indicator_original_saved){
                impl_->indicator_original_large=reinterpret_cast<HICON>(SendMessageW(impl_->window,WM_GETICON,ICON_BIG,0));
                impl_->indicator_original_small=reinterpret_cast<HICON>(SendMessageW(impl_->window,WM_GETICON,ICON_SMALL,0));
                impl_->indicator_original_saved=true;
            }
            if(impl_->indicator_original_saved){
                SendMessageW(impl_->window,WM_SETICON,ICON_BIG,reinterpret_cast<LPARAM>(largeIcon.value?largeIcon.value:impl_->indicator_original_large));
                SendMessageW(impl_->window,WM_SETICON,ICON_SMALL,reinterpret_cast<LPARAM>(smallIcon.value?smallIcon.value:impl_->indicator_original_small));
            }
            if(impl_->indicator_icon_large)DestroyIcon(impl_->indicator_icon_large);
            if(impl_->indicator_icon_small)DestroyIcon(impl_->indicator_icon_small);
            impl_->indicator_icon_large=largeIcon.value;largeIcon.value=nullptr;
            impl_->indicator_icon_small=smallIcon.value;smallIcon.value=nullptr;
            impl_->indicator_overlay=std::move(value.icon_overlay);impl_->indicator_overlay_bounds=value.icon_overlay_bounds;
        }
        if(impl_->indicator_action_image)DestroyIcon(impl_->indicator_action_image);
        impl_->indicator_action_image=action.value;action.value=nullptr;
        if(badgeChanged){
            if(impl_->indicator_badge_image)DestroyIcon(impl_->indicator_badge_image);
            impl_->indicator_badge_image=badge.value;badge.value=nullptr;
            impl_->indicator_badge_source=desiredBadge;impl_->indicator_badge_description=std::move(badgeDescription);
        }
        impl_->indicator_badge_pending=!impl_->indicator_button_ready && static_cast<bool>(desiredBadge);
        impl_->indicator_main=main;impl_->indicator_action=secondary;
        impl_->indicator_main_present=value.status_visible;impl_->indicator_action_present=wantAction;
        impl_->indicator_main_callback=std::move(value.activated);impl_->indicator_action_callback=std::move(value.action_activated);
        impl_->indicator_failed_callback=std::move(value.failed);
        ++impl_->indicator_epoch->revision;
        return {};
    } catch (...) {return core::fail(core::ErrorCode::failed,"Cannot apply system tray indicators",std::current_exception());}
}
core::Result<void> Host::window_action(WindowAction action){if(auto ready=impl_->ready();!ready)return ready;if(impl_->embedded)return core::fail(core::ErrorCode::invalid_argument,"The external application controls its window");if(unsigned(action)>unsigned(WindowAction::toggle_maximize))return core::fail(core::ErrorCode::invalid_argument,"Unknown native window action");auto window=impl_->window;switch(action){case WindowAction::restore:ShowWindow(window,SW_RESTORE);break;case WindowAction::minimize:ShowWindow(window,SW_MINIMIZE);break;case WindowAction::maximize:ShowWindow(window,SW_MAXIMIZE);break;case WindowAction::toggle_maximize:ShowWindow(window,IsZoomed(window)?SW_RESTORE:SW_MAXIMIZE);break;case WindowAction::raise:ShowWindow(window,SW_SHOWNORMAL);SetForegroundWindow(window);break;case WindowAction::toggle_fullscreen:if(!impl_->fullscreen){impl_->saved_style=GetWindowLongPtrW(window,GWL_STYLE);GetWindowRect(window,&impl_->saved_bounds);MONITORINFO monitor{sizeof(monitor)};if(!GetMonitorInfoW(MonitorFromWindow(window,MONITOR_DEFAULTTONEAREST),&monitor))return core::fail(core::ErrorCode::failed,"Cannot read fullscreen monitor");SetWindowLongPtrW(window,GWL_STYLE,impl_->saved_style&~WS_OVERLAPPEDWINDOW);SetWindowPos(window,HWND_TOP,monitor.rcMonitor.left,monitor.rcMonitor.top,monitor.rcMonitor.right-monitor.rcMonitor.left,monitor.rcMonitor.bottom-monitor.rcMonitor.top,SWP_FRAMECHANGED);}else{SetWindowLongPtrW(window,GWL_STYLE,impl_->saved_style);auto r=impl_->saved_bounds;SetWindowPos(window,nullptr,r.left,r.top,r.right-r.left,r.bottom-r.top,SWP_FRAMECHANGED|SWP_NOZORDER);}impl_->fullscreen=!impl_->fullscreen;break;}impl_->update_snapshot();return {};}
core::Result<void> Host::begin_window_drag(){
    if(auto ready=impl_->ready();!ready)return ready;
    if(impl_->embedded)return core::fail(core::ErrorCode::invalid_argument,"The external application controls its window");
    if(impl_->options.chrome!=WindowChrome::custom)return core::fail(core::ErrorCode::unsupported,"Window drag requires custom chrome");
    if(!(GetKeyState(VK_LBUTTON)&0x8000))return core::fail(core::ErrorCode::invalid_argument,"Window drag requires a primary mouse press");
    POINT point{};if(!GetCursorPos(&point))return core::fail(core::ErrorCode::failed,"Cannot locate window drag");
    if(auto widgets=impl_->widgets)if(auto canceled=widgets->input({.kind=WidgetInputKind::pointer_cancel});!canceled)return canceled;
    auto handle=impl_->window;ReleaseCapture();
    SendMessageW(handle,WM_NCLBUTTONDOWN,HTCAPTION,MAKELPARAM(point.x,point.y));
    return {};
}
core::Result<void> Host::set_app_menu(std::vector<AppMenuItem> items){if(auto ready=impl_->ready();!ready)return ready;if(impl_->embedded)return core::fail(core::ErrorCode::invalid_argument,"The external application controls its menu");if(!detail::valid_menu(items))return core::fail(core::ErrorCode::invalid_argument,"Invalid native application menu");HMENU replacement=CreateMenu();if(!replacement)return core::fail(core::ErrorCode::failed,"Cannot allocate native menu");try{std::map<UINT,runtime::Task> actions;std::vector<ACCEL> keys;UINT next=0x4000;const auto build=[&](auto&& self,HMENU menu,const std::vector<AppMenuItem>& source)->void{for(const auto& item:source){if(item.separator){AppendMenuW(menu,MF_SEPARATOR,0,nullptr);continue;}const auto title=native_text(item.title);if(!item.children.empty()){auto popup=CreatePopupMenu();if(!popup)throw native_error("Cannot create native submenu");self(self,popup,item.children);if(!AppendMenuW(menu,MF_POPUP|MF_STRING,reinterpret_cast<UINT_PTR>(popup),title.c_str())){DestroyMenu(popup);throw native_error("Cannot append native submenu");}}else{const auto id=next++;UINT flags=MF_STRING|(item.enabled?MF_ENABLED:MF_GRAYED)|(item.checked?MF_CHECKED:MF_UNCHECKED);if(!AppendMenuW(menu,flags,id,title.c_str()))throw native_error("Cannot append native menu action");actions.emplace(id,item.triggered);if(item.shortcut&&item.enabled){auto key=native_text(item.shortcut->key);const auto function=detail::windows_function_key(item.shortcut->key);if(!function&&key.size()!=1)throw std::invalid_argument("Native shortcut must name one character or F1 through F24");const auto virtual_key=function?SHORT(*function):VkKeyScanW(key[0]);if(virtual_key==-1)throw std::invalid_argument("Shortcut is unavailable in the current keyboard layout");BYTE modifiers=FVIRTKEY;if(item.shortcut->control||item.shortcut->meta)modifiers|=FCONTROL;if(item.shortcut->alt)modifiers|=FALT;if(item.shortcut->shift||(!function&&(HIBYTE(virtual_key)&1)))modifiers|=FSHIFT;keys.push_back({modifiers,WORD(LOBYTE(virtual_key)),WORD(id)});}}}};build(build,replacement,items);HACCEL accelerator=keys.empty()?nullptr:CreateAcceleratorTableW(keys.data(),int(keys.size()));if(!keys.empty()&&!accelerator)throw native_error("Cannot create native keyboard shortcuts");if(!SetMenu(impl_->window,replacement)){if(accelerator)DestroyAcceleratorTable(accelerator);throw native_error("Cannot attach native menu");}if(impl_->app_menu)DestroyMenu(impl_->app_menu);if(impl_->shortcuts)DestroyAcceleratorTable(impl_->shortcuts);impl_->app_menu=replacement;impl_->shortcuts=accelerator;impl_->menu_actions=std::move(actions);DrawMenuBar(impl_->window);return {};}catch(...){DestroyMenu(replacement);return core::fail(core::ErrorCode::failed,"Cannot build the native application menu",std::current_exception());}}
}
