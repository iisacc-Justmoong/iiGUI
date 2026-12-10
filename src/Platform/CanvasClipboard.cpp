#include <iiGUI/CanvasClipboard.h>
#include "ClipboardValidation.h"

namespace ii::gui {

core::Result<MultiFormatClipboardData> MultiFormatClipboardPayload::execute(
    ClipboardContent content, std::vector<ClipboardRepresentation> formats) const {
    if (!detail::valid_clipboard_payload(content, formats))
        return core::fail(core::ErrorCode::invalid_argument, "Invalid multi-format clipboard payload");
    return MultiFormatClipboardData{std::move(content), std::move(formats)};
}

core::Result<std::optional<ClipboardRepresentation>> CanvasClipboardBridge::execute(
    const MultiFormatClipboardData& payload) const {
    if (!detail::valid_clipboard_payload(payload.content, payload.formats))
        return core::fail(core::ErrorCode::invalid_argument, "Invalid multi-format clipboard payload");
    for (const auto& format : payload.formats)
        if (format.mime == "application/vnd.iisacc.canvas") return std::optional<ClipboardRepresentation>{format};
    if (!payload.content.image.empty())
        return std::optional<ClipboardRepresentation>{ClipboardRepresentation{payload.content.image_mime, payload.content.image}};
    return std::optional<ClipboardRepresentation>{};
}

} // namespace ii::gui
