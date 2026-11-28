#pragma once
#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>

namespace ii::gui::detail {
// A version-4 notification is delivered exactly once for mouse or keyboard
// selection. Ordinary button messages must not trigger a second activation.
[[nodiscard]] inline unsigned win32_indicator_activation(unsigned id, unsigned event) noexcept {
    return (id == 1 || id == 2) && (event == 0x0400 || event == 0x0401) ? id : 0;
}

// NOTIFYICONDATAW reserves one of 128 UTF-16 units for the terminator. Never
// leave the high half of a surrogate pair at the truncation boundary.
[[nodiscard]] inline std::wstring win32_indicator_tooltip(std::wstring_view text) {
    std::wstring result(text.substr(0, std::min<std::size_t>(text.size(), 127)));
    if (!result.empty() && result.back() >= 0xd800 && result.back() <= 0xdbff) result.pop_back();
    return result;
}
}
