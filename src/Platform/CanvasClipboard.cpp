#include <iiGUI/CanvasClipboard.h>
#include <iiGUI/DesktopCommon.h>
#include <set>
#include <string_view>

namespace ii::gui {
namespace {
constexpr std::size_t maximum_custom_bytes = std::size_t{64} * 1024 * 1024;
bool valid_mime(std::string_view mime) {
    if (mime.empty() || mime.size() > 127) return false;
    const auto slash = mime.find('/');
    if (slash == mime.npos || slash == 0 || slash + 1 == mime.size() || mime.find('/', slash + 1) != mime.npos)
        return false;
    for (char c : mime) {
        if (c == '/') continue;
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
              c == '!' || c == '#' || c == '$' || c == '&' || c == '^' ||
              c == '_' || c == '.' || c == '+' || c == '-')) return false;
    }
    return true;
}
bool valid_payload(const ClipboardContent& content, const std::vector<ClipboardRepresentation>& formats) {
    if (!detail::valid_clipboard(content) || formats.size() > 32) return false;
    std::set<std::string_view> seen;
    std::size_t bytes = 0;
    for (const auto& format : formats) {
        if (!valid_mime(format.mime) || !seen.insert(format.mime).second ||
            format.bytes.size() > maximum_custom_bytes - bytes) return false;
        bytes += format.bytes.size();
    }
    return true;
}
}

namespace detail {
// Shared with native clipboard adapters so every representation is rejected
// before the OS clipboard is modified.
bool valid_multiformat_clipboard(const MultiFormatClipboardData& payload) {
    return valid_payload(payload.content, payload.formats);
}
}

core::Result<MultiFormatClipboardData> MultiFormatClipboardPayload::execute(
    ClipboardContent content, std::vector<ClipboardRepresentation> formats) const {
    if (!valid_payload(content, formats))
        return core::fail(core::ErrorCode::invalid_argument, "Invalid multi-format clipboard payload");
    return MultiFormatClipboardData{std::move(content), std::move(formats)};
}

core::Result<std::optional<ClipboardRepresentation>> CanvasClipboardBridge::execute(
    const MultiFormatClipboardData& payload) const {
    if (!valid_payload(payload.content, payload.formats))
        return core::fail(core::ErrorCode::invalid_argument, "Invalid multi-format clipboard payload");
    for (const auto& format : payload.formats)
        if (format.mime == "application/vnd.iisacc.canvas") return std::optional<ClipboardRepresentation>{format};
    if (!payload.content.image.empty())
        return std::optional<ClipboardRepresentation>{ClipboardRepresentation{payload.content.image_mime, payload.content.image}};
    return std::optional<ClipboardRepresentation>{};
}

} // namespace ii::gui
