#pragma once

#include <iiGUI/CanvasClipboard.h>

namespace ii::gui::detail {
// Validate all clipboard representations before publication. Inputs are
// borrowed for the call and must not be mutated concurrently. No native
// clipboard or shared state is accessed; allocation failures can propagate.
[[nodiscard]] bool valid_clipboard_payload(
    const ClipboardContent&, const std::vector<ClipboardRepresentation>&);
[[nodiscard]] bool valid_multiformat_clipboard(const MultiFormatClipboardData&);
}
