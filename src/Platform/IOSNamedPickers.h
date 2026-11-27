#pragma once

#include <iiGUI/Export.h>
#include <iiSDKCore/Core/Result/Result.h>
#include <functional>
#include <string>

namespace ii::gui {

// The presenter is a borrowed UIViewController on the main thread. The source
// exists for the whole request; staging_path names a previously nonexistent
// file in a caller-owned, writable directory. Its basename must be filename.
// The picker owns and removes only the file it creates at staging_path.
struct NamedFileCopyRequest final {
    void* presenter = nullptr;
    std::string source_path;
    std::string staging_path;
    std::string filename;
    std::string title;
};
// A completed export reports its destination URL. That URL does not grant a
// persistent security scope; later access requires an explicit OS grant.
struct NamedFileCopyResult final {
    bool canceled = false;
    std::string destination_url;
};
using NamedFileCopyCompletion = std::function<void(core::Result<NamedFileCopyResult>)>;

// Save and export both copy the supplied file through the native document
// picker. The caller owns the presenter and coordinates requests on its main
// thread. Completion occurs once after selection, cancellation or retirement.
class IIGUI_EXPORT IOSNamedSavePicker final {
public:
    [[nodiscard]] core::Result<void> execute(NamedFileCopyRequest request, NamedFileCopyCompletion completion) const;
};
class IIGUI_EXPORT IOSNamedExportPicker final {
public:
    [[nodiscard]] core::Result<void> execute(NamedFileCopyRequest request, NamedFileCopyCompletion completion) const;
};

} // namespace ii::gui
