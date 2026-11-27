#include <iiGUI/AndroidSecondaryWindowHost.h>
#include <iiSDKCore/Core/Text/Utf8.h>

namespace ii::gui {
#if defined(__ANDROID__)
core::Result<std::shared_ptr<AndroidSecondaryWindowSession>> start_android_secondary_window(
    AndroidSecondaryWindowRequest, AndroidSecondaryWindowEvents);
core::Result<void> close_android_secondary_window(const std::shared_ptr<AndroidSecondaryWindowSession>&);
#endif
core::Result<std::shared_ptr<AndroidSecondaryWindowSession>> AndroidSecondaryWindowHost::execute(
    AndroidSecondaryWindowRequest request, AndroidSecondaryWindowEvents events) const {
    if (request.operation == AndroidSecondaryWindowOperation::close) {
        if (!request.session || !request.session->state)
            return core::fail(core::ErrorCode::invalid_argument, "Closing requires an Android window session");
#if defined(__ANDROID__)
        if (auto closed = close_android_secondary_window(request.session); !closed) return std::unexpected(closed.error());
        return request.session;
#else
        return core::fail(core::ErrorCode::unsupported, "Android secondary windows require Android");
#endif
    }
    if (request.operation != AndroidSecondaryWindowOperation::show || !request.java_vm || !request.activity || !events ||
        static_cast<unsigned>(request.kind) > static_cast<unsigned>(AndroidSecondaryWindowKind::external_display) ||
        (request.kind == AndroidSecondaryWindowKind::external_display && request.display_id < 0) ||
        request.width < 0 || request.height < 0 || request.width > 16384 || request.height > 16384 ||
        request.title.size() > 4096 || request.title.find('\0') != std::string::npos || !core::valid_utf8(request.title))
        return core::fail(core::ErrorCode::invalid_argument, "Invalid Android secondary window request");
#if defined(__ANDROID__)
    return start_android_secondary_window(std::move(request), std::move(events));
#else
    return core::fail(core::ErrorCode::unsupported, "Android secondary windows require Android");
#endif
}
} // namespace ii::gui
