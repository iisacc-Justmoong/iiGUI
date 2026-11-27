#include <iiGUI/IOSNamedPickers.h>
#include <stdexcept>

namespace {
using namespace ii::gui;
void check(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }
void run() {
    IOSNamedSavePicker save;
    IOSNamedExportPicker export_picker;
    NamedFileCopyRequest request;
    auto callback=[](ii::core::Result<NamedFileCopyResult>) {};
    check(!save.execute(request,callback),"A missing presenter and source must be rejected");
    check(!export_picker.execute(request,callback),"An invalid export must be rejected");
    request.presenter=reinterpret_cast<void*>(1);
    request.source_path="/source/image.png";
    request.staging_path="/staging/image.png";
    request.filename="../image.png";
    check(!save.execute(request,callback),"A filename may not escape its staging directory");
    request.filename="image.png";
    request.staging_path="/staging/other.png";
    check(!export_picker.execute(request,callback),"Staging basename must match the suggested filename");
    request.staging_path="/staging/image.png";
    check(!save.execute(request,{}),"A result callback is required");
}
}
int main() { run(); }
