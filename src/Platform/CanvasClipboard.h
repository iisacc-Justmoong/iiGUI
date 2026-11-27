#pragma once

#include <iiGUI/Desktop.h>
#include <optional>
#include <string>
#include <vector>

namespace ii::gui {

// A custom MIME representation is owned as bytes; its interpretation belongs to
// the application that registered it. Empty byte sequences are valid.
struct ClipboardRepresentation final {
    std::string mime;
    std::vector<std::uint8_t> bytes;
    friend bool operator==(const ClipboardRepresentation&, const ClipboardRepresentation&) = default;
};
struct MultiFormatClipboardData final {
    ClipboardContent content;
    std::vector<ClipboardRepresentation> formats;
};
// X11 uses the Display and owner window of a live Host. This descriptor is
// borrowed and valid only on that Host's thread and while the Host is open.
struct X11ClipboardEndpoint final {void* display=nullptr;std::uintptr_t window=0;};
// Android borrows the VM and Activity. The app configures its provider
// authority and a new, uniquely named private staging directory under an
// existing parent. Staged copies belong to the caller and must remain available
// while recipients retain clipboard URIs.
struct AndroidClipboardEndpoint final {
    void* java_vm=nullptr;
    void* activity=nullptr;
    std::string authority;
    std::string staging_directory;
};

// Validates a caller-owned clipboard batch without contacting the operating
// system. Standard formats use ClipboardContent and additional formats keep
// their MIME identity. The returned value owns its contents and is independent
// of the arguments. Instances contain no state and may be used concurrently.
class IIGUI_EXPORT MultiFormatClipboardPayload final {
public:
    // Rejects invalid UTF-8, duplicate/invalid MIME types, more than 32 custom
    // formats or over 64 MiB of custom data. Validation precedes all OS writes.
    [[nodiscard]] core::Result<MultiFormatClipboardData> execute(
        ClipboardContent content, std::vector<ClipboardRepresentation> formats) const;
};

// Selects a representation usable by a canvas without depending on a paint
// engine. The application owns decoding, clipboard IO and edit history.
class IIGUI_EXPORT CanvasClipboardBridge final {
public:
    // Prefers the iiSDK canvas MIME representation, then the standard encoded
    // image. Returns no value when only unrelated representations exist.
    [[nodiscard]] core::Result<std::optional<ClipboardRepresentation>> execute(
        const MultiFormatClipboardData& payload) const;
};

// Reads or replaces an explicit native endpoint on its owning thread: an
// NSPasteboard/UIPasteboard, Windows HWND, Linux Host::clipboard_endpoint(),
// or AndroidClipboardEndpoint. Custom MIME names are requested explicitly so
// unrelated lazy data is not fetched. Web currently reports unsupported.
// Android stages provider-owned copies and requires the installed Java bridge
// and manifest entry. OS authorization and URI lifetimes remain with the app.
[[nodiscard]] IIGUI_EXPORT core::Result<MultiFormatClipboardData> read_multiformat_pasteboard(
    void* native_pasteboard, const std::vector<std::string>& custom_mime_types);
[[nodiscard]] IIGUI_EXPORT core::Result<void> write_multiformat_pasteboard(
    void* native_pasteboard, const MultiFormatClipboardData& payload);

} // namespace ii::gui
