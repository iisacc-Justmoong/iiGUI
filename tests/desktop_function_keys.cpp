#include <Platform/DesktopFunctionKeys.h>
#include <cstdlib>
#include <iostream>
#include <string>

namespace {
void require(bool value, const char* message) {
    if (!value) { std::cerr << message << '\n'; std::exit(1); }
}
}
int main() {
    using namespace ii::gui::detail;
    for (unsigned n = 1; n <= 24; ++n) {
        const auto name = std::string("F") + std::to_string(n);
        require(function_key_number(name) == n, "function key name did not round-trip");
        require(windows_function_key(name) == 0x70u + n - 1, "incorrect Windows virtual key");
        require(xkb_function_key(0xffbeu + n - 1) == name, "incorrect Wayland key name");
    }
    for (const auto* name : {"", "F", "F0", "F01", "F25", "F100", "f12", "A", "F12x"}) {
        require(!function_key_number(name) && !windows_function_key(name), "invalid key was accepted");
    }
    require(!xkb_function_key(0xffbdu) && !xkb_function_key(0xffd6u), "unrelated XKB symbol was accepted");
    // X11 menu and widget routes must agree on canonical keyboard identities.
    for (unsigned n = 1; n <= 24; ++n)
        require(x11_shortcut_key(0xffbeu + n - 1) == std::string("F") + std::to_string(n), "incorrect X11 function key");
    for (unsigned n = 0; n <= 9; ++n) {
        const auto digit = std::string(1, char('0' + n));
        require(x11_shortcut_key('0' + n) == digit, "incorrect X11 digit");
        require(x11_shortcut_key(0xffb0u + n) == digit, "incorrect X11 keypad digit");
    }
    require(x11_shortcut_key('A') == "a" && x11_shortcut_key('z') == "z", "incorrect X11 letter");
    for (const char c : std::string("'[]{};,/"))
        require(x11_shortcut_key(static_cast<unsigned char>(c)) == std::string(1, c), "incorrect X11 punctuation");
    require(x11_shortcut_key('=') == "+" && x11_shortcut_key('+') == "+" &&
            x11_shortcut_key(0xffabu) == "+" && x11_shortcut_key(0xffbdu) == "+", "incorrect X11 plus");
    require(x11_shortcut_key('-') == "-" && x11_shortcut_key(0xffadu) == "-" &&
            x11_shortcut_key(0xffaeu) == ".", "incorrect X11 keypad operator");
    require(x11_shortcut_key(0xff0du) == "\r" && x11_shortcut_key(0xff8du) == "\r", "incorrect X11 enter");
    require(!x11_shortcut_key(0xff51u) && !x11_shortcut_key(0x0100u), "unrelated X11 keysym was accepted");
    return 0;
}
