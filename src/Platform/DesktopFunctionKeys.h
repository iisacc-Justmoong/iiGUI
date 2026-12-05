#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace ii::gui::detail {
// These pure translations share the desktop menu's canonical F1..F24 names.
// Inputs are borrowed for the call; no host, mutable state or resource is
// accessed. Invalid names and platform symbols return no value.
[[nodiscard]] std::optional<unsigned> function_key_number(std::string_view name) noexcept;
[[nodiscard]] std::optional<std::uint32_t> windows_function_key(std::string_view name) noexcept;
[[nodiscard]] std::optional<std::string> xkb_function_key(std::uint32_t symbol);
// Translate an X11 keysym to the shared menu identity without accessing an X
// display or changing input state. ASCII letters are case-insensitive, equals
// and keypad add share the zoom-in name, and unsupported symbols return none.
// The caller owns the returned string and retains its existing modifier and
// text-input processing. This pure value operation is thread-safe.
[[nodiscard]] std::optional<std::string> x11_shortcut_key(std::uint32_t symbol);
} // namespace ii::gui::detail
