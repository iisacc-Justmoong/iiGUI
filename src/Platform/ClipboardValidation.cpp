#include "ClipboardValidation.h"
#include <iiGUI/DesktopCommon.h>

#include <set>
#include <string_view>

namespace ii::gui::detail {
namespace {
constexpr std::size_t maximum_custom_bytes = std::size_t{64} * 1024 * 1024;

// MIME identifiers must be bounded, unique and suitable for native adapters.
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
}

bool valid_clipboard_payload(const ClipboardContent& content, const std::vector<ClipboardRepresentation>& formats) {
    if (!valid_clipboard(content) || formats.size() > 32) return false;
    std::set<std::string_view> seen;
    std::size_t bytes = 0;
    for (const auto& format : formats) {
        if (!valid_mime(format.mime) || !seen.insert(format.mime).second ||
            format.bytes.size() > maximum_custom_bytes - bytes) return false;
        bytes += format.bytes.size();
    }
    return true;
}

bool valid_multiformat_clipboard(const MultiFormatClipboardData& payload) {
    return valid_clipboard_payload(payload.content, payload.formats);
}
}
