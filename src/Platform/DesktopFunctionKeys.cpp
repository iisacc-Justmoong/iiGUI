#include "DesktopFunctionKeys.h"

namespace ii::gui::detail {
std::optional<unsigned> function_key_number(std::string_view name) noexcept {
    if (name.size() < 2 || name.size() > 3 || name[0] != 'F' || name[1] < '1' || name[1] > '9')
        return std::nullopt;
    unsigned value = unsigned(name[1] - '0');
    if (name.size() == 3) {
        if (name[2] < '0' || name[2] > '9') return std::nullopt;
        value = value * 10 + unsigned(name[2] - '0');
    }
    return value <= 24 ? std::optional<unsigned>{value} : std::nullopt;
}
std::optional<std::uint32_t> windows_function_key(std::string_view name) noexcept {
    const auto number = function_key_number(name);
    // VK_F1..VK_F24 are contiguous Win32 virtual-key codes.
    return number ? std::optional<std::uint32_t>{0x70u + *number - 1} : std::nullopt;
}
std::optional<std::string> xkb_function_key(std::uint32_t symbol) {
    // XKB_KEY_F1..XKB_KEY_F24 are contiguous keysyms. Returning a key-down
    // name does not synthesize a text-input event for the focused editor.
    constexpr std::uint32_t first = 0xffbeu;
    if (symbol < first || symbol >= first + 24) return std::nullopt;
    return std::string("F") + std::to_string(symbol - first + 1);
}
std::optional<std::string> x11_shortcut_key(std::uint32_t symbol) {
    if (const auto function = xkb_function_key(symbol)) return function;
    // X11 and XKB use the same keysyms; constants are kept here rather than
    // importing X11 headers into the platform-independent test boundary.
    if (symbol >= 0xffb0u && symbol <= 0xffb9u)
        return std::string(1, char('0' + symbol - 0xffb0u));
    switch (symbol) {
    case 0xffabu: case 0xffbdu: case '=': case '+': return std::string("+");
    case 0xffadu: case '-': return std::string("-");
    case 0xffaeu: return std::string(".");
    case 0xff0du: case 0xff8du: return std::string("\r");
    default: break;
    }
    if (symbol >= 'A' && symbol <= 'Z') symbol += 'a' - 'A';
    if (symbol >= 0x20u && symbol <= 0x7eu)
        return std::string(1, char(symbol));
    return std::nullopt;
}
} // namespace ii::gui::detail
