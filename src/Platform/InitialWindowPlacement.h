#pragma once

namespace ii::gui::detail {
// Value-only geometry in the operating system's logical screen coordinates.
// Callers own both values and must supply a nonempty visible display frame.
struct InitialWindowArea final { double x, y, width, height; };
struct InitialWindowSize final { double width, height; };
struct InitialWindowOrigin final { double x, y; };

// Center a primary window inside the selected visible display. For an oversized
// window, keep its left edge and titlebar reachable rather than centering its
// titlebar above the display. This pure calculation neither owns nor moves a
// native window and is independent of display scale and origin sign.
[[nodiscard]] constexpr InitialWindowOrigin initial_window_origin(
    InitialWindowArea area, InitialWindowSize window) noexcept {
    const auto horizontal = area.width - window.width;
    const auto vertical = area.height - window.height;
    return {area.x + (horizontal > 0 ? horizontal / 2 : 0),
            area.y + (vertical > 0 ? vertical / 2 : vertical)};
}
} // namespace ii::gui::detail
