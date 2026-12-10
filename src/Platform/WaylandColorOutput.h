#pragma once

#include <iiGUI/Host.h>
#include <functional>
#include <memory>

struct wl_output;
struct wp_color_manager_v1;

namespace ii::gui::detail {
// Owns one output's asynchronous color-description objects on the Wayland
// connection thread. The caller owns the manager and output until destruction;
// notifications contain no borrowed data and describe both invalidation and
// completion. There is no blocking round trip or implicit monitor fallback.
class WaylandColorOutput final {
public:
    WaylandColorOutput(wp_color_manager_v1*,wl_output*,std::size_t maximum_bytes,std::function<void()> changed);
    ~WaylandColorOutput();
    WaylandColorOutput(const WaylandColorOutput&)=delete;
    WaylandColorOutput& operator=(const WaylandColorOutput&)=delete;
    [[nodiscard]] core::Result<DisplayColorProfile> profile(std::size_t maximum_bytes) const;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
} // namespace ii::gui::detail
