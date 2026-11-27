#import <AppKit/AppKit.h>
#include <iiGUI/DesktopCommon.h>
#include <iostream>
#include <stdexcept>

// Record whether AppKit asks the source to materialize a lazy image preview.
@interface DropPreviewProvider : NSObject <NSPasteboardItemDataProvider> {
@public
    bool requested;
}
@end
@implementation DropPreviewProvider
- (void)pasteboard:(NSPasteboard *)board item:(NSPasteboardItem *)item provideDataForType:(NSPasteboardType)type {
    (void)board;
    requested = true;
    if ([type isEqualToString:NSPasteboardTypeString]) {
        [item setString:@"file manager preview" forType:type];
        return;
    }
    const unsigned char bytes[] = {137, 80, 78, 71};
    [item setData:[NSData dataWithBytes:bytes length:sizeof(bytes)] forType:type];
}
@end

namespace {
void check(bool value, const char *message) { if (!value) throw std::runtime_error(message); }
void exercise() {
    @autoreleasepool {
        NSPasteboard *board = [NSPasteboard pasteboardWithUniqueName];
        struct Release { NSPasteboard *board; ~Release() { [board releaseGlobally]; } } release{board};
        ii::gui::ClipboardContent content;
        content.text.assign(2 * 1024 * 1024, 'x');
        content.text += " 한글 😀";
        const auto written = ii::gui::detail::write_pasteboard((__bridge void *)board, content);
        check(bool(written), "The isolated native pasteboard rejected a large report");
        const auto read = ii::gui::detail::read_pasteboard((__bridge void *)board);
        check(read && read->text == content.text, "The isolated native pasteboard truncated a large report");
        content.text.assign("a\0b", 3);
        check(!ii::gui::detail::write_pasteboard((__bridge void *)board, content), "Invalid text was accepted");
        const auto preserved = ii::gui::detail::read_pasteboard((__bridge void *)board);
        check(preserved && preserved->text == read->text, "Failed clipboard write replaced existing content");
    }
}

// A file drag must not fetch a potentially huge or expensive image preview.
void exercise_file_drop() {
    @autoreleasepool {
        NSPasteboard *board = [NSPasteboard pasteboardWithUniqueName];
        struct Release { NSPasteboard *board; ~Release() { [board releaseGlobally]; } } release{board};
        DropPreviewProvider *provider = [DropPreviewProvider new];
        NSPasteboardItem *item = [NSPasteboardItem new];
        NSURL *file = [NSURL fileURLWithPath:@"/tmp/한글 preview.png"];
        [item setString:file.absoluteString forType:NSPasteboardTypeFileURL];
        [item setDataProvider:provider forTypes:@[NSPasteboardTypeString, NSPasteboardTypePNG]];
        check([board writeObjects:@[item]], "Cannot prepare isolated file drag");
        const auto drop = ii::gui::detail::read_drop_pasteboard((__bridge void *)board);
        if (!drop) throw std::runtime_error("File drop read failed: " + drop.error().message);
        check(drop->files.size() == 1, "File drop lost its file URL");
        NSString *actual_path = [NSString stringWithUTF8String:drop->files.front().c_str()];
        if (![actual_path.precomposedStringWithCanonicalMapping isEqualToString:file.path.precomposedStringWithCanonicalMapping])
            throw std::runtime_error("File drop changed the file path: " + drop->files.front());
        check(drop->image.empty(), "File drop retained its image preview");
        check(!provider->requested, "File drop unnecessarily requested preview data");
        const auto regular = ii::gui::detail::read_pasteboard((__bridge void *)board);
        check(regular && provider->requested && !regular->image.empty() && regular->text == "file manager preview",
              "Ordinary clipboard preview was not preserved");

        NSPasteboard *image_board = [NSPasteboard pasteboardWithUniqueName];
        Release release_image{image_board};
        const unsigned char bytes[] = {137, 80, 78, 71};
        [image_board setData:[NSData dataWithBytes:bytes length:sizeof(bytes)] forType:NSPasteboardTypePNG];
        const auto image_drop = ii::gui::detail::read_drop_pasteboard((__bridge void *)image_board);
        check(image_drop && image_drop->files.empty() && image_drop->image.size() == sizeof(bytes),
              "Image-only drop lost its payload");
    }
}
}
int main() {
    try { exercise(); exercise_file_drop(); }
    catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
    return 0;
}
