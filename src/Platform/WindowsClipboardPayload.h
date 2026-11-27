#pragma once
#include <iiSDKCore/Core/Result/Result.h>
#include <cstdint>
#include <span>
#include <vector>

namespace ii::gui::detail {
// Windows may round a clipboard allocation up. Prefixing the exact byte count
// lets the receiving process preserve empty and binary representations.
// These pure helpers own their result and access no OS state.
[[nodiscard]] core::Result<std::vector<std::uint8_t>> windows_clipboard_encode(std::span<const std::uint8_t>);
[[nodiscard]] core::Result<std::vector<std::uint8_t>> windows_clipboard_decode(std::span<const std::uint8_t>);
}
