#include <iiGUI/WidgetSurfaceNative.h>
#include <windows.h>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace {
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
LRESULT CALLBACK procedure(HWND window, UINT message, WPARAM w, LPARAM l) {
    return DefWindowProcW(window, message, w, l);
}
}

// Exercise the real Windows surface adapter against a hidden test-owned HWND.
int main() try {
    using namespace ii::gui;
    const auto instance = GetModuleHandleW(nullptr);
    WNDCLASSW type{};
    type.hInstance = instance;
    type.lpfnWndProc = procedure;
    type.lpszClassName = L"iiGUI.ContextInputTest";
    require(RegisterClassW(&type) != 0, "Cannot register test window class");
    const auto parent = CreateWindowExW(0, type.lpszClassName, L"Input test", WS_POPUP,
                                        0, 0, 400, 240, nullptr, nullptr, instance, nullptr);
    require(parent != nullptr, "Cannot create hidden test window");
    std::vector<WidgetInput> inputs;
    std::exception_ptr failure;
    {
        detail::NativeWidgetSurface surface(parent, {
            .input = [&](WidgetInput input) { inputs.push_back(std::move(input)); },
            .accessibility = [] { return std::vector<WidgetSnapshot>{}; },
            .failure = [&](std::exception_ptr error) { failure = std::move(error); },
        });
        const auto send = [&](UINT message, WPARAM buttons, short x, short y) {
            MSG input{};
            input.hwnd = parent;
            input.message = message;
            input.wParam = buttons;
            input.lParam = MAKELPARAM(x, y);
            require(surface.native_event(&input), "The surface did not handle a mouse event");
            if (failure) std::rethrow_exception(failure);
        };
        send(WM_LBUTTONDOWN, MK_LBUTTON, 24, 32);
        send(WM_MOUSEMOVE, MK_LBUTTON, 40, 32);
        send(WM_LBUTTONUP, 0, 40, 32);
        send(WM_RBUTTONDOWN, MK_RBUTTON, 24, 32);
        send(WM_RBUTTONUP, 0, 24, 32);
        require(inputs.size() == 6, "Secondary press did not add exactly one context request");
        require(inputs[0].kind == WidgetInputKind::pointer_down && inputs[0].buttons == 1,
                "Primary press changed");
        require(inputs[1].kind == WidgetInputKind::pointer_move && inputs[1].buttons == 1,
                "Primary drag changed");
        require(inputs[2].kind == WidgetInputKind::pointer_up && inputs[2].buttons == 0,
                "Primary release changed");
        require(inputs[3].kind == WidgetInputKind::pointer_down && inputs[3].buttons == 2,
                "Raw secondary press changed");
        require(inputs[4].kind == WidgetInputKind::context_request && inputs[4].buttons == 2,
                "Secondary press did not produce a context request");
        require(inputs[5].kind == WidgetInputKind::pointer_up && inputs[5].buttons == 0,
                "Secondary release changed");
        const auto scale = double(GetDpiForWindow(parent)) / 96.0;
        require(std::abs(inputs[4].x - 24.0 / scale) < .01 && std::abs(inputs[4].y - 32.0 / scale) < .01,
                "Context request lost its client coordinates");
        send(WM_RBUTTONDBLCLK, MK_RBUTTON, 30, 31);
        send(WM_RBUTTONUP, 0, 30, 31);
        require(inputs.size() == 9 && inputs[6].kind == WidgetInputKind::pointer_down && inputs[6].native_click_count == 2 &&
                inputs[7].kind == WidgetInputKind::context_request && inputs[8].kind == WidgetInputKind::pointer_up,
                "Double secondary press lost its pointer event or context request");
        send(WM_RBUTTONDOWN, MK_LBUTTON | MK_RBUTTON, 30, 31);
        send(WM_RBUTTONUP, MK_LBUTTON, 30, 31);
        require(inputs.size() == 11 && inputs[9].kind == WidgetInputKind::pointer_down && inputs[9].buttons == 3 &&
                inputs[10].kind == WidgetInputKind::pointer_up && inputs[10].buttons == 1,
                "A secondary press during a primary gesture created a context request or lost button state");
    }
    DestroyWindow(parent);
    UnregisterClassW(type.lpszClassName, instance);
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
