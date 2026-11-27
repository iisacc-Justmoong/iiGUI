#include <iiGUI/NativeButtonView.h>
#include <iiGUI/WidgetState.h>
#include <algorithm>
#include <cmath>
#include <chrono>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {
void require(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
template<class T> T take(ii::core::Result<T> result) {
    if (!result) throw std::runtime_error(result.error().message);
    return std::move(*result);
}
void good(ii::core::Result<void> result) { if (!result) throw std::runtime_error(result.error().message); }
struct Source final : ii::gui::ButtonIconSource {
    std::shared_ptr<const ii::gui::RasterImage> image;
    mutable unsigned calls = 0;
    std::uint64_t current_revision = 0;
    bool fail = false;
    std::uint64_t revision() const noexcept override { return current_revision; }
    ii::core::Result<std::shared_ptr<const ii::gui::RasterImage>> resolve(std::string_view name, double size) const override {
        ++calls;
        if (fail) return ii::core::fail(ii::core::ErrorCode::failed, "Icon update failed");
        if (name != "icon" || size != 16) return ii::core::fail(ii::core::ErrorCode::not_found, "Icon unavailable");
        return image;
    }
};
}
int main() {
    using namespace ii::gui;
    require(!WidgetPaintState{}.focus_visible && !WidgetInteraction{}.focus_visible,
            "A synthesized interaction exposed focus without keyboard input");
    ii::runtime::EventLoop event_loop;
    ii::runtime::FrameLoop frame_loop(event_loop);
    unsigned frame_source_requests=0;
    detail::WidgetFrameHooks hooks;
    hooks.frames=[&]() -> ii::core::Result<ii::runtime::FrameLoop*> { ++frame_source_requests; return &frame_loop; };
    auto tree = std::make_shared<detail::WidgetState>([](ii::runtime::Task task) { task(); },WidgetAppearance{},std::move(hooks));
    auto host = take(tree->content_host({}, "host", {240, 100}));
    auto source = std::make_shared<Source>();
    source->image = take(rgba_image(2, 2, std::vector<std::uint8_t>(16, 255)));
    ButtonInput input;
    input.configuration.text = "Save";
    input.configuration.width = 100; input.configuration.height = 30;
    input.configuration.icon_mode = true; input.configuration.icon_size = 16;
    input.configuration.motion_enabled = false;
    input.configuration.palette.primary = {.2, .4, .6, 1};
    input.configuration.palette.text = {1, 1, 1, .9};
    input.icon_name = "icon"; input.icon_source = source;
    std::vector<std::string> events;
    std::optional<NativeButton> button;
    Widget editor, popup, menu_item;
    good(host.set_content([&](WidgetBuilder& builder) -> ii::core::Result<void> {
        auto root = builder.absolute_stack({}, "root", {240, 100});
        if (!root) return std::unexpected(root.error());
        auto field = builder.input_field(*root, "editor", {.text = "query"});
        if (!field) return std::unexpected(field.error());
        editor = *field;
        if (auto placed = editor.set_frame({140, 20, 80, 30}); !placed) return placed;
        auto created = NativeButton::create(builder, *root, "button", input, [&] { events.emplace_back("clicked"); });
        if (!created) return std::unexpected(created.error());
        button = *created;
        if (auto placed=button->root().set_frame({20, 20, 100, 30}); !placed) return placed;
        auto menu=builder.menu(*root,"popup",{.item_width=100});
        if (!menu) return std::unexpected(menu.error());
        popup=*menu;
        auto row=builder.menu_item(popup,"menu-item",{.label="Item",.has_child_items=false});
        if (!row) return std::unexpected(row.error());
        menu_item=*row;
        return {};
    }));
    require(source->calls == 1 && take(button->options()).icon_name == "icon", "Application icon was not resolved");
    auto frame = take(tree->drawing_snapshot({240, 100}));
    bool has_panel = !frame.panels.empty(), has_icon = !frame.images.empty();
    for (const auto& overlay : frame.overlays) {
        has_panel = has_panel || !overlay.panels.empty();
        has_icon = has_icon || !overlay.images.empty();
    }
    require(has_panel && has_icon, "Button did not draw its surface and icon");
    const auto button_surface_visible = [&] {
        const auto drawing = take(tree->drawing_snapshot({240, 100}));
        const auto contains_surface = [](const auto& panels) {
            return std::ranges::any_of(panels, [](const auto& panel) {
                return panel.stroke_width == 0 && panel.top.alpha > 0 &&
                    std::abs(panel.bounds.x - 20) < .1 && std::abs(panel.bounds.y - 20) < .1 &&
                    std::abs(panel.bounds.width - 100) < .1 && std::abs(panel.bounds.height - 30) < .1;
            });
        };
        return contains_surface(drawing.panels) || std::ranges::any_of(drawing.overlays,
            [&](const auto& layer) { return contains_surface(layer.panels); });
    };
    auto borderless = input;
    borderless.configuration.tone = ButtonTone::borderless;
    borderless.configuration.palette.disabled_background = {.1, .1, .1, 1};
    good(button->set_options(borderless));
    require(!button_surface_visible(), "An enabled idle borderless button drew a background");
    borderless.configuration.enabled = false;
    good(button->set_options(borderless));
    require(!button_surface_visible(), "A disabled borderless button drew a background");
    good(button->set_options(input));
    auto updated = input; updated.configuration.text = "Save again";
    good(button->set_options(updated));
    require(source->calls == 1, "An unchanged icon was resolved again");
    ++source->current_revision; ++updated.icon_revision;
    good(button->set_options(updated));
    require(source->calls == 2, "An icon revision did not trigger resolution");
    source->fail = true; ++source->current_revision; ++updated.icon_revision;
    require(!button->set_options(updated) && take(button->options()).configuration.text == "Save again",
            "A failed icon update replaced retained button state");
    source->fail = false; ++source->current_revision;
    good(button->set_options(input));
    good(button->set_events({.pressed = [&] { events.emplace_back("pressed"); },
                             .released = [&] { events.emplace_back("released"); },
                             .canceled = [&] { events.emplace_back("canceled"); }}));
    good(button->set_method([&](const ButtonEvent& event) {
        require(event.trigger == "clicked" && event.enabled && event.effective_enabled && event.tone == ButtonTone::primary,
                "Button method payload changed");
        events.emplace_back("method");
    }));
    auto ring_visible = [&] {
        const auto drawing = take(tree->drawing_snapshot({240, 100}));
        const auto has_ring = [](const auto& panels) {
            return std::ranges::any_of(panels, [](const auto& panel) {
                return panel.stroke_width > 0 && panel.top.alpha > 0 &&
                    panel.bounds.x >= 15 && panel.bounds.x < 22 && panel.bounds.y >= 15 && panel.bounds.y < 22 &&
                    panel.bounds.width >= 98 && panel.bounds.width <= 108 && panel.bounds.height >= 28 && panel.bounds.height <= 38;
            });
        };
        return has_ring(drawing.panels) || std::ranges::any_of(drawing.overlays,
            [&](const auto& layer) { return has_ring(layer.panels); });
    };
    good(tree->input({.kind = WidgetInputKind::pointer_down, .x = 30, .y = 30}));
    good(tree->input({.kind = WidgetInputKind::pointer_up, .x = 30, .y = 30}));
    require(events == std::vector<std::string>{"pressed", "released", "method", "clicked"},
            "Button input and method ordering changed");
    require(take(button->root().snapshot()).focused && !take(button->root().interaction()).focus_visible && !ring_visible(),
            "Pointer interaction displayed keyboard focus or lost logical focus");
    auto focus_policy = input;
    focus_policy.configuration.pointer_focus_visible = true;
    good(button->set_options(focus_policy));
    good(editor.focus());
    good(tree->input({.kind = WidgetInputKind::pointer_down, .x = 30, .y = 30}));
    good(tree->input({.kind = WidgetInputKind::pointer_up, .x = 30, .y = 30}));
    require(take(button->root().snapshot()).focused && !take(editor.snapshot()).focused && !ring_visible(),
            "Pointer focus changed logical focus or drew a focus ring");
    good(tree->input({.kind = WidgetInputKind::key_down, .key = WidgetKey::space}));
    require(take(button->root().interaction()).focus_visible && ring_visible(), "Keyboard interaction did not reveal the focus ring");
    good(tree->input({.kind = WidgetInputKind::key_up, .key = WidgetKey::space}));
    auto animated_focus = focus_policy;
    animated_focus.configuration.motion_enabled = true;
    animated_focus.timing.focus_opacity = std::chrono::milliseconds{160};
    animated_focus.timing.focus_scale = std::chrono::milliseconds{360};
    good(button->set_options(animated_focus));
    good(tree->input({.kind = WidgetInputKind::pointer_move, .x = 30, .y = 30}));
    require(frame_source_requests>0,"Animated focus regression did not exercise the frame source");
    require(take(button->root().snapshot()).focused && !take(button->root().interaction()).focus_visible && !ring_visible(),
            "Pointer movement left an animated keyboard focus decoration visible or lost logical focus");
    good(button->set_options(focus_policy));
    good(tree->input({.kind = WidgetInputKind::key_down, .key = WidgetKey::space}));
    good(tree->input({.kind = WidgetInputKind::key_up, .key = WidgetKey::space}));
    good(tree->input({.kind = WidgetInputKind::context_request, .x = 30, .y = 30}));
    require(take(button->root().snapshot()).focused && !take(button->root().interaction()).focus_visible && !ring_visible(),
            "A pointer context request retained keyboard focus decoration");
    good(tree->input({.kind = WidgetInputKind::key_down, .key = WidgetKey::space}));
    good(tree->input({.kind = WidgetInputKind::key_up, .key = WidgetKey::space}));
    good(popup.open_at(20,50));
    require(take(menu_item.snapshot()).focused && !take(menu_item.interaction()).focus_visible,
            "Programmatically opening a menu displayed keyboard focus on its automatically focused item");
    good(popup.close_popup());
    good(tree->input({.kind = WidgetInputKind::focus_lost}));
    good(button->root().focus());
    require(!take(button->root().interaction()).focus_visible && !ring_visible(), "Programmatic focus showed a keyboard-only focus ring");
    good(popup.open_for(button->root(),0,30));
    require(take(button->root().interaction()).pressed && !ring_visible(), "An open anchored menu did not retain its owner's pressed state");
    good(popup.close_popup());
    require(!take(button->root().interaction()).pressed && !ring_visible(), "Closing a menu left the owner pressed or focused visually");
    good(tree->input({.kind = WidgetInputKind::pointer_down, .x = 155, .y = 30}));
    good(tree->input({.kind = WidgetInputKind::pointer_up, .x = 155, .y = 30}));
    require(take(editor.snapshot()).focused && !take(editor.interaction()).focus_visible,
            "Pointer input did not preserve logical text focus without visual keyboard focus");
    good(tree->input({.kind = WidgetInputKind::text, .text = "!"}));
    require(take(editor.snapshot()).text.find('!') != std::string::npos,
            "Pointer-focused text field did not accept text");
    good(button->set_method([&](const ButtonEvent&) { good(popup.open_for(button->root(),0,30)); }));
    good(button->root().focus());
    good(tree->input({.kind = WidgetInputKind::key_down, .key = WidgetKey::space}));
    good(tree->input({.kind = WidgetInputKind::key_up, .key = WidgetKey::space}));
    require(take(popup.snapshot()).opened && take(button->root().interaction()).pressed &&
            take(menu_item.interaction()).focus_visible,
            "Keyboard activation did not retain the menu owner's press and keyboard focus on the menu");
    good(tree->input({.kind = WidgetInputKind::key_down, .key = WidgetKey::escape}));
    require(!take(popup.snapshot()).opened && take(button->root().interaction()).focus_visible,
            "Keyboard dismissal did not restore keyboard focus to the menu owner");
    good(button->set_options(input));
    events.clear();
    auto invalid = input; invalid.configuration.height = std::numeric_limits<double>::quiet_NaN();
    require(!button->set_options(invalid) && take(button->options()).configuration.height == 30,
            "Invalid update replaced retained button options");
    invalid = input; invalid.timing.press = std::chrono::milliseconds{-1};
    require(!button->set_options(invalid) && take(button->options()).timing == input.timing,
            "Invalid animation timing replaced retained button options");
    invalid = input; invalid.icon_name = std::string("i\0x", 3);
    require(!button->set_options(invalid) && take(button->options()).icon_name == "icon",
            "Invalid icon name replaced retained button options");
    require(!button->set_methods(std::vector<ButtonMethod>(257, [](const auto&) {})),
            "Unbounded method list was accepted");
    bool wrong_thread = false;
    std::thread worker([&] { auto result = button->options(); wrong_thread = !result && result.error().code == ii::core::ErrorCode::wrong_executor; });
    worker.join(); require(wrong_thread, "Button accepted a foreign owner thread");
    auto tone = button->weak_borderless_tone_port(); good(tone.apply(true));
    require(take(button->options()).configuration.tone == ButtonTone::primary,
            "Temporary presentation replaced authored tone");
    good(tone.apply(false));
    events.clear();
    good(button->set_events({.released = [&] { events.emplace_back("retired"); good(host.clear_content()); }}));
    good(tree->input({.kind = WidgetInputKind::pointer_down, .x = 30, .y = 30}));
    good(tree->input({.kind = WidgetInputKind::pointer_up, .x = 30, .y = 30}));
    require(events == std::vector<std::string>{"retired"}, "Retired button delivered stale methods");
    require(!button->options() && !tone.apply(true), "Retired button retained an active port");
    tree->close();
}
