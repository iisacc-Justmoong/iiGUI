#include <iiGUI/AndroidDocumentPicker.h>
#include <iiSDKCore/Core/Text/Utf8.h>
#include <limits>

namespace ii::gui {
namespace {
bool valid_text(std::string_view value) {
    return value.find('\0') == value.npos && core::valid_utf8(value);
}
bool valid_mime(std::string_view value) {
    const auto slash = value.find('/');
    if (value.empty() || value.size() > 127 || slash == value.npos || !slash || slash + 1 == value.size() ||
        value.find('/', slash + 1) != value.npos) return false;
    for (char c : value)
        if (c != '/' && c != '*' && !((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '+' || c == '-' || c == '.' || c == '_')) return false;
    const auto star=value.find('*');
    return star == value.npos || value == "*/*" || (star == slash + 1 && star + 1 == value.size());
}
bool valid_request(const AndroidDocumentRequest& request, const AndroidDocumentCompletion& completion) {
    if (!request.java_vm || !request.activity || !completion ||
        static_cast<unsigned>(request.mode) > static_cast<unsigned>(AndroidDocumentMode::directory) ||
        (request.multiple && request.mode != AndroidDocumentMode::open) ||
        !valid_mime(request.mime_type) || !valid_text(request.suggested_filename) ||
        !valid_text(request.temporary_directory) || !valid_text(request.title) || !valid_text(request.initial_uri) ||
        request.title.size()>4096 || request.initial_uri.size()>131072 ||
        (!request.initial_uri.empty() && !request.initial_uri.starts_with("content://")) || request.suggested_filename.size() > 255 ||
        request.suggested_filename == "." || request.suggested_filename == ".." ||
        request.suggested_filename.find('/') != std::string::npos ||
        request.suggested_filename.find('\\') != std::string::npos ||
        request.maximum_copy_bytes == 0 || request.maximum_copy_bytes > std::uint64_t((std::numeric_limits<std::int64_t>::max)()))
        return false;
    if (request.mode != AndroidDocumentMode::directory && !request.temporary_directory.starts_with('/')) return false;
    return true;
}
}
namespace detail {
core::Result<void> validate_android_document_request(const AndroidDocumentRequest& request,
                                                    const AndroidDocumentCompletion& completion) {
    if (!valid_request(request,completion))
        return core::fail(core::ErrorCode::invalid_argument, "Invalid Android document picker request");
    return {};
}
}
#if defined(__ANDROID__)
core::Result<void> start_android_document_picker(AndroidDocumentRequest, AndroidDocumentCompletion);
#endif
core::Result<void> AndroidDocumentPicker::execute(AndroidDocumentRequest request, AndroidDocumentCompletion completion) const {
    if (auto valid=detail::validate_android_document_request(request,completion);!valid) return valid;
#if defined(__ANDROID__)
    return start_android_document_picker(std::move(request), std::move(completion));
#else
    return core::fail(core::ErrorCode::unsupported, "Android document picker requires Android");
#endif
}
} // namespace ii::gui
