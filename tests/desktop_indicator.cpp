#include <iiGUI/Host.h>
#include <iiGUI/Image.h>
#include "../src/Platform/Win32IndicatorPolicy.h"
#include "../src/Platform/IndicatorRasterPolicy.h"
#include <cmath>
#include <limits>
#include <stdexcept>

// This contract test never creates a Host or touches an OS session.
int main() {
    using namespace ii::gui;
    const auto check = [](bool value) { if (!value) throw std::runtime_error("Desktop indicator contract failed"); };
    DesktopIndicatorState state;
    check(valid_desktop_indicator(state));
    state.status_visible = true; state.status_text = "28 · Meeting"; state.status_accessibility = "Daymark";
    state.badge = "2"; state.icon_overlay_bounds = {0.1f, 0.02f, 0.8f, 0.15f};
    check(valid_desktop_indicator(state));
    state.status_text = std::string(1025, 'x'); check(!valid_desktop_indicator(state));
    state.status_text = std::string("bad\0text", 8); check(!valid_desktop_indicator(state));
    state.status_text = "\xff"; check(!valid_desktop_indicator(state));
    state.status_text = "Meeting\nOther"; check(!valid_desktop_indicator(state));
    state.status_text = "Meeting"; state.icon_overlay_bounds = {0, 0, 1.01f, .2f}; check(!valid_desktop_indicator(state));
    state.icon_overlay_bounds = {0, std::numeric_limits<float>::quiet_NaN(), 1, .2f}; check(!valid_desktop_indicator(state));
    state.icon_overlay_bounds = {0, 0, 1, .2f}; state.badge = std::string(33, '9'); check(!valid_desktop_indicator(state));
    state.badge.clear(); check(valid_desktop_indicator(state));
    const auto cocoa = desktop_indicator_capabilities(HostBackend::cocoa);
    check(cocoa.icon_overlay && cocoa.badge && cocoa.status_icon && cocoa.status_text && cocoa.action_icon);
    const auto wayland = desktop_indicator_capabilities(HostBackend::wayland);
    check(!wayland.icon_overlay && !wayland.badge && !wayland.status_icon && !wayland.status_text && !wayland.action_icon);
    const auto windows = desktop_indicator_capabilities(HostBackend::win32);
    check(windows.icon_overlay && windows.badge && windows.status_icon && windows.status_text && windows.action_icon);
    using detail::win32_indicator_activation;
    check(win32_indicator_activation(1, 0x0400) == 1);
    check(win32_indicator_activation(2, 0x0401) == 2);
    check(win32_indicator_activation(2, 0x0202) == 0);
    check(win32_indicator_activation(3, 0x0400) == 0);
    check(win32_indicator_activation(1, 0x0205) == 0);
    std::wstring tooltip(126, L'a'); tooltip += L'\xd83d'; tooltip += L'\xde80';
    const auto shortened = detail::win32_indicator_tooltip(tooltip);
    check(shortened.size() == 126 && shortened.back() == L'a');
    // Compose a supplied straight-alpha overlay on an opaque premultiplied
    // background without a desktop session or OS-owned pixel buffer.
    std::vector<std::uint8_t> pixels(4 * 2 * 4, 0);
    for(std::size_t i=3;i<pixels.size();i+=4)pixels[i]=255;
    const std::vector<std::uint8_t> overlay{255,0,0,255, 0,255,0,128};
    check(detail::composite_indicator_overlay(pixels,4,2,overlay,2,1,{0,0,1,.5f}));
    check(pixels[2]==255 && pixels[3]==255 && pixels[8+1]==128 && pixels[8+3]==255 && pixels[16+2]==0);
    check(!detail::composite_indicator_overlay(pixels,4,2,overlay,2,1,{0,0,2,1}));
    // Windows needs both the small caption icon and the large application icon.
    // Both must retain the same coverage without sharing a pixel buffer.
    for (const unsigned edge : {16u, 256u}) {
        std::vector<std::uint8_t> icon(edge * edge * 4, 0);
        check(detail::composite_indicator_overlay(icon, edge, edge, overlay, 2, 1, {0,0,1,.5f}));
        check(icon[2] == 255 && icon[3] == 255 && icon.back() == 0);
    }
}
