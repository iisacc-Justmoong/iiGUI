#pragma once

#include <iiGUI/NativeWidgets.h>
#include <algorithm>
#include <cmath>

namespace ii::gui::detail {
// Calculate the usable bottom inset only for a docked keyboard spanning the
// surface. Both rectangles are in surface coordinates. Floating keyboards do
// not remove a whole horizontal strip. Invalid input grants no occlusion.
[[nodiscard]] inline double keyboard_bottom_inset(Rect bounds, Rect keyboard) noexcept {
    const auto finite = [](Rect value) {
        return std::isfinite(value.x) && std::isfinite(value.y) &&
               std::isfinite(value.width) && std::isfinite(value.height) &&
               value.width > 0 && value.height > 0;
    };
    if (!finite(bounds) || !finite(keyboard)) return 0;
    // UIKit converts screen points through multiple coordinate spaces; one
    // point admits rounding at their shared edges without treating a floating
    // keyboard as a full-width docked keyboard.
    constexpr double edge_tolerance = 1;
    const double right = double(bounds.x) + bounds.width;
    const double bottom = double(bounds.y) + bounds.height;
    if (keyboard.x > bounds.x + edge_tolerance ||
        double(keyboard.x) + keyboard.width < right - edge_tolerance ||
        double(keyboard.y) + keyboard.height < bottom - edge_tolerance ||
        keyboard.y >= bottom) return 0;
    return std::clamp(bottom - double(keyboard.y), 0., double(bounds.height));
}
} // namespace ii::gui::detail
