#include <iiGUI/IOSNamedPickers.h>
#include <iiGUI/HostCommon.h>
#include <string_view>

namespace ii::gui {
namespace {
bool valid_request(const NamedFileCopyRequest& request, const NamedFileCopyCompletion& completion) {
    const auto& name = request.filename;
    if (!request.presenter || !completion || name.empty() || name.size() > 255 || name == "." || name == ".." ||
        name.find('/') != name.npos || name.find('\\') != name.npos || !detail::valid_title(name) ||
        !detail::valid_title(request.title) || !detail::valid_title(request.source_path) ||
        !detail::valid_title(request.staging_path) || !request.source_path.starts_with('/') ||
        !request.staging_path.starts_with('/') || request.source_path == request.staging_path) return false;
    const auto slash = request.staging_path.find_last_of('/');
    return slash != std::string::npos && request.staging_path.substr(slash + 1) == name;
}
}
#if defined(IIGUI_IOS_NAMED_PICKERS)
core::Result<void> present_ios_named_file(NamedFileCopyRequest, NamedFileCopyCompletion);
#endif
core::Result<void> IOSNamedSavePicker::execute(NamedFileCopyRequest request, NamedFileCopyCompletion completion) const {
    if (!valid_request(request, completion)) return core::fail(core::ErrorCode::invalid_argument, "Invalid named save request");
#if defined(IIGUI_IOS_NAMED_PICKERS)
    return present_ios_named_file(std::move(request), std::move(completion));
#else
    return core::fail(core::ErrorCode::unsupported, "Named iOS save requires UIKit");
#endif
}
core::Result<void> IOSNamedExportPicker::execute(NamedFileCopyRequest request, NamedFileCopyCompletion completion) const {
    if (!valid_request(request, completion)) return core::fail(core::ErrorCode::invalid_argument, "Invalid named export request");
#if defined(IIGUI_IOS_NAMED_PICKERS)
    return present_ios_named_file(std::move(request), std::move(completion));
#else
    return core::fail(core::ErrorCode::unsupported, "Named iOS export requires UIKit");
#endif
}
} // namespace ii::gui
