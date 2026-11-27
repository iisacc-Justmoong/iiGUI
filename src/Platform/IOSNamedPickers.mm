#import <UIKit/UIKit.h>
#include <iiGUI/IOSNamedPickers.h>
#include <utility>

// The presented controller retains its own delegate rather than relying on a
// process-wide registry. Its completion and staging file retire together.
@interface IIGUINamedCopyController : UIDocumentPickerViewController<UIDocumentPickerDelegate> {
@public
    ii::gui::NamedFileCopyCompletion completion;
    NSURL* staging;
    NSFileManager* files;
    bool finished;
}
- (void)finish:(ii::core::Result<ii::gui::NamedFileCopyResult>)result;
@end

@implementation IIGUINamedCopyController
- (void)finish:(ii::core::Result<ii::gui::NamedFileCopyResult>)result {
    if (finished) return;
    finished = true;
    if (staging) { [files removeItemAtURL:staging error:nil]; staging = nil; }
    auto deliver = std::move(completion);
    if (deliver) { try { deliver(std::move(result)); } catch (...) {} }
}
- (void)documentPicker:(UIDocumentPickerViewController*)picker didPickDocumentsAtURLs:(NSArray<NSURL*>*)urls {
    (void)picker;
    NSURL* url = urls.firstObject;
    NSData* bytes = [url.absoluteString dataUsingEncoding:NSUTF8StringEncoding allowLossyConversion:NO];
    if (!url || !bytes || !bytes.length) {
        [self finish:ii::core::fail(ii::core::ErrorCode::failed, "The picker returned an invalid destination")];
        return;
    }
    [self finish:ii::gui::NamedFileCopyResult{false, std::string(static_cast<const char*>(bytes.bytes), bytes.length)}];
}
- (void)documentPickerWasCancelled:(UIDocumentPickerViewController*)picker {
    (void)picker;
    [self finish:ii::gui::NamedFileCopyResult{true, {}}];
}
- (void)dealloc {
    if (!finished) [self finish:ii::core::fail(ii::core::ErrorCode::closed, "The document picker was retired")];
}
@end

namespace ii::gui {
core::Result<void> present_ios_named_file(NamedFileCopyRequest request, NamedFileCopyCompletion completion) {
    if (!NSThread.isMainThread) return core::fail(core::ErrorCode::wrong_executor, "The document picker requires the main thread");
    NSURL* owned_stage = nil;
    IIGUINamedCopyController* picker = nil;
    NSFileManager* files = nil;
    @try {
        files = [NSFileManager new];
        UIViewController* presenter = (__bridge UIViewController*)request.presenter;
        if (!presenter.viewIfLoaded.window) return core::fail(core::ErrorCode::closed, "The picker presenter is not attached");
        if (presenter.presentedViewController || presenter.isBeingPresented || presenter.isBeingDismissed)
            return core::fail(core::ErrorCode::busy, "The picker presenter is busy");
        NSString* source = [[NSString alloc] initWithBytes:request.source_path.data() length:request.source_path.size() encoding:NSUTF8StringEncoding];
        NSString* stage = [[NSString alloc] initWithBytes:request.staging_path.data() length:request.staging_path.size() encoding:NSUTF8StringEncoding];
        NSURL* source_url = [NSURL fileURLWithPath:source];
        NSURL* stage_url = [NSURL fileURLWithPath:stage];
        NSError* coordination_error = nil;
        __block NSError* copy_error = nil;
        __block BOOL copied = NO;
        NSFileCoordinator* coordinator = [[NSFileCoordinator alloc] initWithFilePresenter:nil];
        [coordinator coordinateReadingItemAtURL:source_url options:0 error:&coordination_error byAccessor:^(NSURL* coordinated) {
            copied = [files copyItemAtURL:coordinated toURL:stage_url error:&copy_error];
        }];
        if (!copied) {
            NSError* failure = coordination_error ? coordination_error : copy_error;
            const char* message = failure.localizedDescription.UTF8String;
            return core::fail(core::ErrorCode::failed, message ? message : "Cannot stage the export file");
        }
        owned_stage = stage_url;
        picker = [[IIGUINamedCopyController alloc] initForExportingURLs:@[stage_url] asCopy:YES];
        if (!picker) {
            [files removeItemAtURL:owned_stage error:nil];
            return core::fail(core::ErrorCode::failed, "Cannot create the document picker");
        }
        picker->staging = stage_url;
        picker->files = files;
        picker->completion = std::move(completion);
        picker.delegate = picker;
        picker.title = [[NSString alloc] initWithBytes:request.title.data() length:request.title.size() encoding:NSUTF8StringEncoding];
        [presenter presentViewController:picker animated:YES completion:nil];
        return {};
    } @catch (NSException* error) {
        if (picker) { picker->finished = true;picker->completion = {};picker->staging = nil; }
        if (owned_stage) [files removeItemAtURL:owned_stage error:nil];
        const char* message = error.reason.UTF8String;
        return core::fail(core::ErrorCode::failed, message ? message : "Cannot present the document picker");
    }
}
} // namespace ii::gui
