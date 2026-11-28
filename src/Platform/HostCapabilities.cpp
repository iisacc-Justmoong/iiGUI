#include <iiGUI/Host.h>
#include "HostCapabilitiesPolicy.h"
#include "HostDriverPolicy.h"
#include "HostForegroundPolicy.h"
#include "DesktopIndicatorPolicy.h"
#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif
namespace ii::gui {
void require_application_driver_abi_v1() noexcept {}
HostCapabilities host_capabilities() noexcept {
#if defined(__EMSCRIPTEN__)
    return detail::host_capabilities_for(HostBackend::web);
#elif defined(__ANDROID__)
    return detail::host_capabilities_for(HostBackend::android);
#elif defined(IIGUI_WAYLAND)
    return detail::host_capabilities_for(HostBackend::wayland);
#elif defined(_WIN32)
    return detail::host_capabilities_for(HostBackend::win32);
#elif defined(__APPLE__) && TARGET_OS_IPHONE
    return detail::host_capabilities_for(HostBackend::uikit);
#elif defined(__APPLE__)
    return detail::host_capabilities_for(HostBackend::cocoa);
#elif defined(__linux__)
    return detail::host_capabilities_for(HostBackend::x11);
#else
    return {};
#endif
}
bool supports_application_driver() noexcept {
    return detail::has_application_driver(host_capabilities().backend);
}
bool supports_application_foreground() noexcept {
    return detail::has_application_foreground(host_capabilities().backend);
}
bool supports_custom_window_chrome() noexcept {
    const auto presentation=window_chrome_presentation(host_capabilities().backend);
    return presentation.native_controls||presentation.client_controls;
}
DesktopIndicatorCapabilities desktop_indicator_capabilities(HostBackend backend) noexcept {
    return detail::indicator_capabilities(backend);
}
bool valid_desktop_indicator(const DesktopIndicatorState& value) noexcept {
    return detail::valid_indicator(value);
}
#if (!defined(__APPLE__) || TARGET_OS_IPHONE) && !defined(_WIN32)
core::Result<void> Host::set_desktop_indicator(DesktopIndicatorState) {
    if (!is_ui_thread()) return core::fail(core::ErrorCode::wrong_executor,"Desktop indicator requires the host owner thread");
    return core::fail(core::ErrorCode::unsupported,"Desktop indicators are unavailable on this host");
}
#endif
#if defined(__ANDROID__) || defined(__EMSCRIPTEN__) || (defined(__APPLE__) && TARGET_OS_IPHONE)
core::Result<void> Host::begin_window_drag() {
    return core::fail(core::ErrorCode::unsupported,"Custom window chrome is unavailable on this host");
}
#endif
}
