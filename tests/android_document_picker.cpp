#include <iiGUI/AndroidDocumentPicker.h>
#include <stdexcept>

namespace {
using namespace ii::gui;
void check(bool ok, const char* message) { if (!ok) throw std::runtime_error(message); }
void run() {
    AndroidDocumentPicker picker;
    AndroidDocumentRequest request;
    auto callback=[](ii::core::Result<AndroidDocumentSelection>) {};
    check(!picker.execute(request,callback),"VM and activity must be supplied");
    request.java_vm=reinterpret_cast<void*>(1);
    request.activity=reinterpret_cast<void*>(2);
    request.mode=AndroidDocumentMode::open;
    request.mime_type="image/png";
    request.temporary_directory="/data/user/0/app/cache";
    check(!picker.execute(request,{}),"Completion must be supplied");
    request.temporary_directory="relative";
    check(!picker.execute(request,callback),"Temporary storage must be explicit and absolute");
    request.temporary_directory="/data/user/0/app/cache";
    request.mode=AndroidDocumentMode::save;request.multiple=true;
    check(!picker.execute(request,callback),"Save cannot return multiple documents");
    request.multiple=false;request.suggested_filename="../a.png";
    check(!picker.execute(request,callback),"Save filename cannot escape its document name");
    request.mode=AndroidDocumentMode::directory;request.multiple=true;
    check(!picker.execute(request,callback),"Directory selection cannot return multiple documents");
}
}
int main() { run(); }
