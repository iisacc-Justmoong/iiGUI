#include "../src/Platform/InitialWindowPlacement.h"
#include <iostream>

int main() {
    using namespace ii::gui::detail;
    // The primary display may lie left of the global origin. The initial
    // window must be centered within its usable bounds, not the adjacent screen.
    const auto primary = initial_window_origin({-2560, 25, 2560, 1415}, {1920, 1050});
    const auto compact = initial_window_origin({0, 23, 1920, 1057}, {1000, 800});
    // An oversized window keeps its titlebar and left edge reachable.
    const auto oversized = initial_window_origin({-1200, 30, 1200, 800}, {1600, 1000});
    if (primary.x != -2240 || primary.y != 207.5 ||
        compact.x != 460 || compact.y != 151.5 ||
        oversized.x != -1200 || oversized.y != -170) {
        std::cerr << "Initial window placement is outside the primary visible frame\n";
        return 1;
    }
}
