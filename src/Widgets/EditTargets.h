#pragma once

#include <iiGUI/NativeWidgets.h>
#include <cstdint>
#include <optional>
#include <span>
#include <string>

namespace ii::gui {

// Application edit commands are independent of native shortcut spelling.
enum class EditAction : std::uint8_t { undo, redo, cut, copy, paste, select_all };
enum class EditTargetKind : std::uint8_t { text, canvas, other };

// Each bit corresponds to the ordinal of EditAction. A target advertises only
// commands it can currently execute; the application owns the snapshot.
inline constexpr std::uint32_t all_edit_actions = (1u << 6) - 1;
struct EditTarget final {
    std::string id;
    EditTargetKind kind = EditTargetKind::other;
    bool focused = false;
    std::uint32_t actions = 0;
};
struct EditRoute final {
    std::string id;
    EditTargetKind kind;
    EditAction action;
};
// Clipboard writes are returned separately so the caller can perform them
// first and suppress a cut if the system rejects the write. The target and
// revision must be revalidated when delivering any returned input.
struct NativeTextEditPlan final {
    std::optional<WidgetInput> input;
    std::optional<ClipboardContent> clipboard_write;
};

// Selects a single focused target from caller-owned immutable data. No target
// is retained or invoked; focus, lifetime and delivery remain the caller's
// responsibility. Distinct instances are thread-safe, and overlapping calls
// are safe as long as the caller does not mutate the supplied snapshot.
class IIGUI_EXPORT FocusedEditTargetRouter final {
public:
    // Returns no route when focus or capability is absent; multiple focused
    // targets or malformed identifiers are errors rather than arbitrary routing.
    [[nodiscard]] core::Result<std::optional<EditRoute>> execute(
        std::span<const EditTarget> targets, EditAction action) const;
};

// Translates a focused iiGUI text snapshot into an ordinary widget input.
// The caller owns and revalidates focus before delivering the returned input;
// this object performs no system clipboard access or external mutation.
class IIGUI_EXPORT NativeTextEditActionSink final {
public:
    // Clipboard data is required for paste. Legacy fields return a clipboard
    // write for copy/cut; richer editors receive their own copy/cut event.
    // Protected/unavailable actions return no plan; malformed data is an error.
    [[nodiscard]] core::Result<std::optional<NativeTextEditPlan>> execute(
        const WidgetSnapshot& editor, EditAction action, const ClipboardContent* clipboard) const;
};

} // namespace ii::gui
