#pragma once
#include <iiGUI/Host.h>
#include <iiSDKCore/Core/Text/Utf8.h>
#include <algorithm>
#include <cmath>

namespace ii::gui::detail {
// These pure policies are shared by the Host and Python bridge. They never
// inspect a live desktop or assume that an advertised service will succeed.
[[nodiscard]] inline DesktopIndicatorCapabilities indicator_capabilities(HostBackend backend) noexcept {
    if (backend == HostBackend::cocoa) return {true,true,true,true,true};
    if (backend == HostBackend::win32) return {true,true,true,true,true};
    return {};
}
[[nodiscard]] inline bool valid_indicator(const DesktopIndicatorState& value) noexcept {
    const auto validText = [](const std::string& text, std::size_t limit) {
        return text.size() <= limit && core::valid_utf8(text) &&
            std::ranges::none_of(text, [](unsigned char c) { return c < 0x20 || c == 0x7f; });
    };
    const auto& r=value.icon_overlay_bounds;
    return validText(value.badge,32) && validText(value.badge_accessibility,1024) && validText(value.status_text,1024) &&
        validText(value.status_accessibility,1024) && validText(value.action_accessibility,1024) &&
        std::isfinite(r.x) && std::isfinite(r.y) && std::isfinite(r.width) && std::isfinite(r.height) &&
        r.x>=0 && r.y>=0 && r.width>0 && r.height>0 && r.x+r.width<=1 && r.y+r.height<=1;
}
}
