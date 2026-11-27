#pragma once
#include <iiGUI/Host.h>
#include <iiGUI/AndroidSecondaryWindowHost.h>
#include <android/input.h>
#include <android/native_window.h>
#include <android_native_app_glue.h>

namespace ii::gui::detail {
android_app* android_application() noexcept;
struct AndroidSurfaceParent final {
    android_app* app=nullptr;
    runtime::EventLoop::Sender sender;
    ANativeWindow* window=nullptr; // Borrowed until APP_CMD_TERM_WINDOW.
    std::shared_ptr<void> ime_parent; // Retained Java ViewGroup for a secondary window.
    double scale=1;
    bool active=false;
};
enum class AndroidSurfaceEventKind { input, secondary_input, window, activation, resize, focus_lost };
struct AndroidSurfaceEvent final {
    AndroidSurfaceEventKind kind;
    AInputEvent* input=nullptr;
    const AndroidSecondaryWindowEvent* secondary=nullptr;
};
}
