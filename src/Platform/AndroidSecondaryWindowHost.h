#pragma once

#include <iiGUI/Export.h>
#include <iiSDKCore/Core/Result/Result.h>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace ii::gui {
namespace detail { struct AndroidSecondaryWindowState; }

enum class AndroidSecondaryWindowKind : std::uint8_t { activity, external_display };
enum class AndroidSecondaryWindowOperation : std::uint8_t { show, close };
enum class AndroidSecondaryWindowEventKind : std::uint8_t {
    surface_created, surface_changed, surface_destroyed, pointer, key, closed, error
};
struct AndroidSecondaryWindowSample final {
    int id=0,tool=0;
    float x=0,y=0,pressure=0,orientation=0,tilt=0;
};

// The shared native window retains ANativeWindow until the last copy retires.
// A surface_destroyed or closed event revokes permission to render into it.
// Pointer coordinates are physical surface pixels, event_time_ms is Android's
// monotonic input time, and action/tool/key values use Android constants.
struct AndroidSecondaryWindowEvent final {
    AndroidSecondaryWindowEventKind kind = AndroidSecondaryWindowEventKind::error;
    std::shared_ptr<void> native_window;
    // Retains the Java ViewGroup that owns this window while the surface lives.
    std::shared_ptr<void> native_parent;
    int width = 0, height = 0, action = 0, pointer_id = 0, tool = 0, buttons = 0;
    int key_code = 0, modifiers = 0, unicode = 0, shortcut = 0;
    int device = 0, source = 0, action_index = 0, flags = 0, density_dpi = 0;
    float x = 0, y = 0, pressure = 0;
    float scroll_x = 0, scroll_y = 0;
    std::int64_t event_time_ms = 0;
    std::vector<AndroidSecondaryWindowSample> samples;
    std::string message;
};
using AndroidSecondaryWindowEvents = std::function<void(const AndroidSecondaryWindowEvent&)>;

// Retaining the session does not retain the Activity. Explicitly close it or
// let the Activity retire; both produce a final closed/error notification.
struct AndroidSecondaryWindowSession final {
    std::shared_ptr<detail::AndroidSecondaryWindowState> state;
};
struct AndroidSecondaryWindowRequest final {
    AndroidSecondaryWindowOperation operation = AndroidSecondaryWindowOperation::show;
    void* java_vm = nullptr;
    void* activity = nullptr;
    AndroidSecondaryWindowKind kind = AndroidSecondaryWindowKind::activity;
    int display_id = -1;
    int width = 0, height = 0; // 0 lets Android use the available size.
    std::string title;
    std::shared_ptr<AndroidSecondaryWindowSession> session;
};

// Creates an Android Dialog surface in the owner Activity or a Presentation
// on an explicitly selected display. The app supplies its VM, Activity,
// rendering and event delivery. Events arrive on Android's UI thread; callers
// serialize them with their own renderer and iiGUI event loop.
class IIGUI_EXPORT AndroidSecondaryWindowHost final {
public:
    // show requires an event callback and returns a session. close requires
    // that session and schedules a single dismissal; late events are ignored.
    [[nodiscard]] core::Result<std::shared_ptr<AndroidSecondaryWindowSession>> execute(
        AndroidSecondaryWindowRequest request, AndroidSecondaryWindowEvents events) const;
};

} // namespace ii::gui
