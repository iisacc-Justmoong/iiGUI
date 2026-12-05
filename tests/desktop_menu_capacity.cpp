#include <iiGUI/DesktopCommon.h>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
void check(bool condition, const char* message) { if (!condition) throw std::runtime_error(message); }

// The caller owns the complete menu tree. Validation must accept the stated
// boundary and reject larger or malformed trees without any platform window.
void exercise() {
    using ii::gui::AppMenuItem;
    static_assert(0x4000U + AppMenuItem::maximum_tree_items <= 0x10000U,
                  "Windows menu command IDs must fit the accelerator's 16-bit field");
    std::vector<AppMenuItem> menu{{.id = "root", .title = "Root"}};
    auto& children = menu.front().children;
    for (std::size_t index = 0; index < 4095; ++index)
        children.push_back({.id = "item-" + std::to_string(index), .title = "Item"});
    check(ii::gui::detail::valid_menu(menu), "a 4096-item desktop menu was rejected");
    children.push_back({.id = "one-too-many", .title = "Extra"});
    check(!ii::gui::detail::valid_menu(menu), "a desktop menu larger than 4096 was accepted");
    children.pop_back();
    children.back().id = children.front().id;
    check(!ii::gui::detail::valid_menu(menu), "duplicate menu identities were accepted");
    children.back().id = "unique";
    children.back().title.assign("bad\0title", 9);
    check(!ii::gui::detail::valid_menu(menu), "a title containing NUL was accepted");
    children.back().title.assign("\xff", 1);
    check(!ii::gui::detail::valid_menu(menu), "an invalid UTF-8 title was accepted");
    children.back().title = "Item";
    check(ii::gui::detail::valid_menu(menu), "a valid tree was damaged by failed validation");
    children.back() = AppMenuItem{.separator = true};
    check(ii::gui::detail::valid_menu(menu), "a separator within the limit was rejected");
    children.push_back({.separator = true});
    check(!ii::gui::detail::valid_menu(menu), "a separator beyond the limit was not counted");

    std::vector<AppMenuItem> nested{{.id = "level-0", .title = "Root"}};
    auto* row = &nested.front();
    for (int level = 1; level < 8; ++level) {
        row->children.push_back({.id = "level-" + std::to_string(level), .title = "Nested"});
        row = &row->children.back();
    }
    check(ii::gui::detail::valid_menu(nested), "a supported eight-level menu was rejected");
    row->children.push_back({.id = "level-8", .title = "Too deep"});
    check(!ii::gui::detail::valid_menu(nested), "a nine-level menu was accepted");
}
}

int main() try { exercise(); return 0; }
catch (const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
