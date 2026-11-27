#pragma once

#include <iiGUI/Export.h>
#include <iiSDKCore/Core/Result/Result.h>
#include <cstdint>

namespace ii::gui {

enum class MobileHostPlatform : std::uint8_t { ios, android };
enum class MobilePresentationKind : std::uint8_t { embedded, modal, secondary_window, external_display };
enum class MobilePresentationHost : std::uint8_t {
    embedded, uikit_presenter, uikit_scene, android_activity_window, android_external_display
};
// Parent and optional iOS display are borrowed native handles. The application
// owns their lifetimes and updates the capability snapshot before execution.
struct MobilePresentationRequest final {
    MobileHostPlatform platform = MobileHostPlatform::ios;
    MobilePresentationKind kind = MobilePresentationKind::embedded;
    void* parent = nullptr;
    bool parent_attached = false;
    bool parent_busy = false;
    bool supports_scenes = false;
    int android_display_id = -1;
    void* ios_display = nullptr;
};
struct MobilePresentationPlan final {
    MobilePresentationHost host;
    void* parent;
    int android_display_id = -1;
    void* ios_display = nullptr;
};

// Resolves the native presentation boundary without presenting another
// execution object. The caller applies the plan on the platform UI thread,
// revalidates borrowed handles, and owns window and callback lifetimes.
class IIGUI_EXPORT MobilePresentationHostAdapter final {
public:
    // A detached parent, busy modal presenter, missing display or unavailable
    // UIKit scene capability returns an error; no OS state is touched.
    [[nodiscard]] core::Result<MobilePresentationPlan> execute(const MobilePresentationRequest& request) const;
};

} // namespace ii::gui
