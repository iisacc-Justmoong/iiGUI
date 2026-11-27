#pragma once
#include <iiGUI/CanvasClipboard.h>
#include <map>

namespace ii::gui::detail {
using ClipboardMimeMap=std::map<std::string,std::vector<std::uint8_t>,std::less<>>;
// Pure conversion for native MIME transports. Conflicting aliases are rejected
// before the OS selection is replaced. Byte vectors retain embedded zeros.
[[nodiscard]] core::Result<ClipboardMimeMap> clipboard_mime_encode(const MultiFormatClipboardData&);
[[nodiscard]] core::Result<MultiFormatClipboardData> clipboard_mime_decode(
    const ClipboardMimeMap&,const std::vector<std::string>& requested);
}
