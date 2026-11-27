#include <iiGUI/EditTargets.h>
#include <iiGUI/DesktopCommon.h>
#include <iiSDKCore/Core/Text/Text.h>
#include <memory>

namespace ii::gui {

core::Result<std::optional<EditRoute>> FocusedEditTargetRouter::execute(
    std::span<const EditTarget> targets, EditAction action) const {
    const auto ordinal = static_cast<unsigned>(action);
    if (ordinal > static_cast<unsigned>(EditAction::select_all))
        return core::fail(core::ErrorCode::invalid_argument, "Unknown edit action");
    const EditTarget* focused = nullptr;
    for (const auto& target : targets) {
        if (!target.focused) continue;
        if (focused) return core::fail(core::ErrorCode::invalid_argument, "More than one edit target is focused");
        if (target.id.empty() || !detail::valid_title(target.id) ||
            static_cast<unsigned>(target.kind) > static_cast<unsigned>(EditTargetKind::other))
            return core::fail(core::ErrorCode::invalid_argument, "Invalid focused edit target");
        focused = &target;
    }
    if (!focused || !(focused->actions & (1u << ordinal))) return std::optional<EditRoute>{};
    return std::optional<EditRoute>{EditRoute{focused->id, focused->kind, action}};
}

core::Result<std::optional<NativeTextEditPlan>> NativeTextEditActionSink::execute(
    const WidgetSnapshot& editor, EditAction action, const ClipboardContent* clipboard) const {
    if (static_cast<unsigned>(action) > static_cast<unsigned>(EditAction::select_all))
        return core::fail(core::ErrorCode::invalid_argument, "Unknown edit action");
    if (!editor.focused || !editor.enabled || !editor.visible || editor.input_blocked ||
        !editor.text_input || editor.id.empty()) return std::optional<NativeTextEditPlan>{};
    const bool changes_text = action == EditAction::undo || action == EditAction::redo ||
                              action == EditAction::cut || action == EditAction::paste;
    if ((changes_text && editor.read_only) ||
        ((action == EditAction::copy || action == EditAction::cut) &&
         (editor.password || !editor.text_selection.length))) return std::optional<NativeTextEditPlan>{};
    NativeTextEditPlan plan;
    WidgetInput event;
    event.target = editor.id;
    if (editor.kind == WidgetKind::input_field && (action == EditAction::copy || action == EditAction::cut)) {
        auto wide=core::to_utf16(editor.text);
        const auto range=editor.text_selection;
        if (!wide || range.location>wide->size() || range.length>wide->size()-range.location)
            return core::fail(core::ErrorCode::invalid_argument,"Invalid text selection for clipboard copy");
        auto selected=core::to_utf8(std::u16string_view(*wide).substr(range.location,range.length));
        if (!selected) return core::fail(core::ErrorCode::invalid_argument,"Text selection splits a Unicode scalar");
        plan.clipboard_write=ClipboardContent{.text=std::move(*selected)};
        if (!detail::valid_clipboard(*plan.clipboard_write))
            return core::fail(core::ErrorCode::invalid_argument,"Selected text exceeds the clipboard contract");
        if (action == EditAction::cut) {
            event.kind=WidgetInputKind::text;event.text_service=true;event.expected_text_revision=editor.text_revision;
            plan.input=std::move(event);
        }
        return std::optional<NativeTextEditPlan>{std::move(plan)};
    }
    if (action == EditAction::paste) {
        if (!clipboard || !detail::valid_clipboard(*clipboard))
            return core::fail(core::ErrorCode::invalid_argument, "Paste requires valid clipboard data");
        if (clipboard->text.empty()) return std::optional<NativeTextEditPlan>{};
        event.kind = WidgetInputKind::text;
        // Legacy input fields consume text directly, while richer editors use
        // the full clipboard payload. A text-service event also rechecks that
        // the focused target has not changed before delivery.
        event.text = clipboard->text;
        event.text_service = true;
        event.expected_text_revision = editor.text_revision;
        event.content = std::make_shared<const ClipboardContent>(*clipboard);
    } else {
        event.kind = WidgetInputKind::key_down;
        switch (action) {
        case EditAction::undo: event.key = WidgetKey::undo; break;
        case EditAction::redo: event.key = WidgetKey::redo; break;
        case EditAction::cut: event.key = WidgetKey::cut; break;
        case EditAction::copy: event.key = WidgetKey::copy; break;
        case EditAction::select_all: event.key = WidgetKey::select_all; break;
        case EditAction::paste: break;
        }
    }
    plan.input=std::move(event);
    return std::optional<NativeTextEditPlan>{std::move(plan)};
}

} // namespace ii::gui
