#include "../src/Platform/AndroidHostDocument.h"
#include "../src/Platform/AndroidHostDocumentDelivery.h"
#include <stdexcept>
#include <atomic>
#include <thread>

namespace {
using namespace ii::gui;
using namespace ii::gui::detail;
void check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }

void run() {
    FileDialogOptions options;
    options.filename="work.png";
    const auto request=android_host_document_request(options,reinterpret_cast<void*>(1),
        reinterpret_cast<void*>(2),"/data/user/0/app/files");
    check(bool(request) && request->mode==AndroidDocumentMode::open &&
          request->temporary_directory=="/data/user/0/app/files", "Open uses the host's explicit storage");
    options.title="Choose artwork";options.initial_directory="content://documents/tree/folder";
    const auto with_location=android_host_document_request(options,reinterpret_cast<void*>(1),
        reinterpret_cast<void*>(2),"/data/user/0/app/files");
    check(with_location && with_location->title==options.title && with_location->initial_uri==options.initial_directory,
          "Host title and provider location are forwarded to Android");
    options.initial_directory="/local/folder";
    check(!android_host_document_request(options,reinterpret_cast<void*>(1),reinterpret_cast<void*>(2),"/data"),
          "A filesystem path is not silently reinterpreted as an Android provider URI");
    options.initial_directory.clear();
    AndroidDocumentSelection selected;
    selected.entries.push_back({"content://documents/one","/data/user/0/app/files/iigui-document-one.tmp",true,true,false});
    const auto open=android_host_document_selection(FileDialogMode::open,selected);
    check(bool(open) && open->paths.size()==1 && open->paths[0]==selected.entries[0].temporary_path,
          "Open returns the owned local snapshot");
    const auto save=android_host_document_selection(FileDialogMode::save,selected);
    check(bool(save) && save->paths[0]==selected.entries[0].uri,
          "Save returns the writable provider URI instead of a disconnected snapshot");
    const auto folder=android_host_document_selection(FileDialogMode::directory,selected);
    check(bool(folder) && folder->paths[0]==selected.entries[0].uri, "Folders return their provider URI");
    selected.canceled=true;selected.entries.clear();
    const auto canceled=android_host_document_selection(FileDialogMode::open,selected);
    check(bool(canceled) && canceled->canceled && canceled->paths.empty(), "Cancellation is not an error");
    options.mode=FileDialogMode::save;options.multiple=true;
    check(!android_host_document_request(options,reinterpret_cast<void*>(1),reinterpret_cast<void*>(2),"/data"),
          "Save cannot select several documents");
    options.multiple=false;options.filename="../escape";
    check(!android_host_document_request(options,reinterpret_cast<void*>(1),reinterpret_cast<void*>(2),"/data"),
          "A suggested name cannot escape its filename");

    unsigned calls=0;
    auto pending=std::make_shared<AndroidHostDocumentPending>();
    pending->completion=[&](ii::core::Result<AndroidDocumentSelection> value) {
        ++calls;check(bool(value) && value->canceled, "Closing cancels pending requests");
    };
    auto canceled_delivery=cancel_android_host_document(pending);
    check(bool(canceled_delivery.completion), "Closing takes the callback");
    canceled_delivery.completion(std::move(canceled_delivery.result));
    ii::core::Result<AndroidDocumentSelection> late=AndroidDocumentSelection{};
    check(!receive_android_host_document(pending,late) && calls==1,
          "A late worker result cannot invoke the callback twice");
    check(!cancel_android_host_document(pending).completion, "Repeated cancellation has no callback");

    auto successful=std::make_shared<AndroidHostDocumentPending>();
    successful->completion=[&](ii::core::Result<AndroidDocumentSelection> value) {
        ++calls;check(bool(value) && !value->canceled, "Worker result is delivered unchanged");
    };
    ii::core::Result<AndroidDocumentSelection> result=AndroidDocumentSelection{};
    check(receive_android_host_document(successful,result), "Worker result is accepted once");
    auto delivery=take_android_host_document(successful);
    check(bool(delivery.completion), "Owner takes a ready result");
    delivery.completion(std::move(delivery.result));
    check(!take_android_host_document(successful).completion && calls==2,
          "Result cannot be delivered twice");

    for(int attempt=0;attempt<128;++attempt){
        auto raced=std::make_shared<AndroidHostDocumentPending>();std::atomic<int> delivered=0;
        raced->completion=[&](ii::core::Result<AndroidDocumentSelection>){++delivered;};
        std::thread worker([raced]{ii::core::Result<AndroidDocumentSelection> value=AndroidDocumentSelection{};
            (void)receive_android_host_document(raced,value);});
        auto close=cancel_android_host_document(raced);worker.join();
        if(close.completion)close.completion(std::move(close.result));
        auto after=take_android_host_document(raced);if(after.completion)after.completion(std::move(after.result));
        check(delivered==1,"Concurrent completion and close must deliver exactly one callback");
    }
}
}
int main() { run(); }
