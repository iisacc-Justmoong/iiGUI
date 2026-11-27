#pragma once

#include <iiGUI/Export.h>
#include <iiSDKCore/Core/Result/Result.h>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace ii::gui {

enum class AndroidDocumentMode : std::uint8_t { open, save, directory };
// The Android JavaVM and Activity jobject are borrowed from the application.
// The Activity reference must remain valid until completion. File selections
// are copied into the caller-provided, existing temporary directory; the
// caller owns the returned copies. Directories have a URI but no file copy.
struct AndroidDocumentRequest final {
    void* java_vm = nullptr;
    void* activity = nullptr;
    AndroidDocumentMode mode = AndroidDocumentMode::open;
    std::string mime_type = "*/*";
    std::string suggested_filename;
    std::string temporary_directory;
    // Optional chooser title and Storage Access Framework location URI.
    // The initial location is a hint and requires Android 8 or newer.
    std::string title;
    std::string initial_uri;
    bool multiple = false;
    bool persist_permission = false;
    std::uint64_t maximum_copy_bytes = 512ull * 1024 * 1024;
};
struct AndroidDocumentEntry final {
    std::string uri;
    std::string temporary_path;
    bool read_granted = false;
    bool write_granted = false;
    bool persisted = false;
};
struct AndroidDocumentSelection final {
    bool canceled = false;
    std::vector<AndroidDocumentEntry> entries;
};
using AndroidDocumentCompletion = std::function<void(core::Result<AndroidDocumentSelection>)>;

// Presents the Android Storage Access Framework through an application-owned
// Activity. Selection is asynchronous; completion can arrive on an Android
// UI or copy-worker thread and must be marshalled by the caller as required.
// Cancellation and provider/permission/copy errors are distinct outcomes.
class IIGUI_EXPORT AndroidDocumentPicker final {
public:
    // Requires AndroidDocumentPickerBridge.java in the application's DEX.
    // A successful start transfers the completion until one final callback.
    [[nodiscard]] core::Result<void> execute(AndroidDocumentRequest request, AndroidDocumentCompletion completion) const;
};

} // namespace ii::gui
