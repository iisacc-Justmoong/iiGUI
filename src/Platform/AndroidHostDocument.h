#pragma once

#include <iiGUI/AndroidDocumentPicker.h>
#include <iiGUI/Desktop.h>

namespace ii::gui::detail {

[[nodiscard]] core::Result<void> validate_android_document_request(
    const AndroidDocumentRequest&, const AndroidDocumentCompletion&);

// Maps the legacy file dialog to the explicit Android picker contract. The
// supplied VM, Activity and private directory belong to the host and outlive
// the request. Extension filters cannot be represented faithfully as MIME
// types without an application-provided mapping, so they are rejected.
[[nodiscard]] inline core::Result<AndroidDocumentRequest> android_host_document_request(
    const FileDialogOptions& options, void* vm, void* activity, std::string directory) {
    if (!vm || !activity || directory.empty() || directory.front()!='/')
        return core::fail(core::ErrorCode::invalid_argument, "Android document storage is unavailable");
    if (static_cast<unsigned>(options.mode)>static_cast<unsigned>(FileDialogMode::directory) ||
        (options.multiple && options.mode!=FileDialogMode::open) ||
        options.filename=="." || options.filename==".." ||
        options.filename.find_first_of("/\\")!=std::string::npos)
        return core::fail(core::ErrorCode::invalid_argument, "Invalid Android file dialog options");
    if (!options.filters.empty())
        return core::fail(core::ErrorCode::unsupported, "Android extension filters require an explicit MIME type");
    if(!options.initial_directory.empty()&&!options.initial_directory.starts_with("content://"))
        return core::fail(core::ErrorCode::unsupported,"Android initial location requires a document URI");
    AndroidDocumentRequest request;
    request.java_vm=vm;request.activity=activity;
    request.mode=static_cast<AndroidDocumentMode>(options.mode);
    request.suggested_filename=options.filename;
    request.title=options.title;request.initial_uri=options.initial_directory;
    request.temporary_directory=std::move(directory);
    request.multiple=options.multiple;
    return request;
}

// Opening returns the private snapshot; saving and directory selection return
// the provider URI so callers can access the selected object using iiFileProvider.
// This conversion transfers no ownership by itself. Cancellation stays distinct
// from an error, and malformed provider results are never presented as success.
[[nodiscard]] inline core::Result<FileDialogSelection> android_host_document_selection(
    FileDialogMode mode, const AndroidDocumentSelection& selection) {
    if (static_cast<unsigned>(mode)>static_cast<unsigned>(FileDialogMode::directory))
        return core::fail(core::ErrorCode::invalid_argument, "Invalid Android file dialog mode");
    FileDialogSelection result;result.canceled=selection.canceled;
    if (selection.canceled) return result;
    if (selection.entries.empty())
        return core::fail(core::ErrorCode::failed, "Android document result is empty");
    for (const auto& entry:selection.entries) {
        const auto& value=mode==FileDialogMode::open ? entry.temporary_path : entry.uri;
        if (value.empty() || !entry.uri.starts_with("content://"))
            return core::fail(core::ErrorCode::failed, "Android document result is incomplete");
        result.paths.push_back(value);
    }
    return result;
}
} // namespace ii::gui::detail
