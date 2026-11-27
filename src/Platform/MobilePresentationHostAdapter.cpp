#include <iiGUI/MobilePresentationHostAdapter.h>

namespace ii::gui {
core::Result<MobilePresentationPlan> MobilePresentationHostAdapter::execute(const MobilePresentationRequest& request) const {
    if (static_cast<unsigned>(request.platform) > static_cast<unsigned>(MobileHostPlatform::android) ||
        static_cast<unsigned>(request.kind) > static_cast<unsigned>(MobilePresentationKind::external_display))
        return core::fail(core::ErrorCode::invalid_argument, "Unknown mobile presentation request");
    if (!request.parent || !request.parent_attached)
        return core::fail(core::ErrorCode::closed, "Mobile presentation parent is detached");
    if (request.kind == MobilePresentationKind::embedded)
        return MobilePresentationPlan{MobilePresentationHost::embedded, request.parent};
    if (request.kind == MobilePresentationKind::modal && request.parent_busy)
        return core::fail(core::ErrorCode::busy, "Mobile presenter is already presenting");
    if (request.platform == MobileHostPlatform::ios) {
        if (request.kind == MobilePresentationKind::modal)
            return MobilePresentationPlan{MobilePresentationHost::uikit_presenter, request.parent};
        if (!request.supports_scenes)
            return core::fail(core::ErrorCode::unsupported, "UIKit scenes are unavailable");
        if (request.kind == MobilePresentationKind::external_display && !request.ios_display)
            return core::fail(core::ErrorCode::invalid_argument, "An iOS external display is required");
        return MobilePresentationPlan{MobilePresentationHost::uikit_scene, request.parent, -1, request.ios_display};
    }
    if (request.kind == MobilePresentationKind::external_display) {
        if (request.android_display_id < 0)
            return core::fail(core::ErrorCode::invalid_argument, "An Android external display is required");
        return MobilePresentationPlan{MobilePresentationHost::android_external_display, request.parent, request.android_display_id};
    }
    return MobilePresentationPlan{MobilePresentationHost::android_activity_window, request.parent};
}
} // namespace ii::gui
