#include "WaylandConnection.h"

namespace ii::gui::detail {
// A connection without a display-information provider cannot infer a physical
// size. The caller owns the connection and serializes access to it.
std::optional<DisplayPhysicalSize> WaylandConnection::display_physical_size() const {
    return {};
}

// The fallback never accesses the compositor or fabricates an ICC profile.
// Invalid limits and an unavailable provider remain distinct failures.
core::Result<DisplayColorProfile> WaylandConnection::display_color_profile(std::size_t maximum_bytes) const {
    if (!maximum_bytes)
        return core::fail(core::ErrorCode::invalid_argument, "A display profile byte limit is required");
    return core::fail(core::ErrorCode::unsupported, "The Wayland display profile provider is unavailable");
}
}
