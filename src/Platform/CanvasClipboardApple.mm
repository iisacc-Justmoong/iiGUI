#import <TargetConditionals.h>
#if TARGET_OS_IPHONE
#import <UIKit/UIKit.h>
#else
#import <AppKit/AppKit.h>
#endif
#include <iiGUI/CanvasClipboard.h>
#include <iiGUI/DesktopCommon.h>

namespace ii::gui {
namespace detail { bool valid_multiformat_clipboard(const MultiFormatClipboardData&); }
namespace {
NSString* native(std::string_view value) {
    return [[NSString alloc] initWithBytes:value.data() length:value.size() encoding:NSUTF8StringEncoding];
}
// Private MIME types have a reversible, stable UTI spelling; HTML uses the OS
// standard type so non-iiGUI applications can consume it as well.
NSString* native_type(std::string_view mime) {
    if (mime == "text/html") return @"public.html";
    static constexpr char alphabet[] = "abcdefghijklmnopqrstuvwxyz234567";
    std::string name = "org.iisacc.iigui.mime.";
    unsigned bits=0,buffer=0;
    for (unsigned char c : mime) {
        buffer=(buffer<<8)|c;bits+=8;
        while (bits>=5) { bits-=5;name.push_back(alphabet[(buffer>>bits)&31]); }
        buffer &= (1u<<bits)-1;
    }
    if (bits) name.push_back(alphabet[(buffer<<(5-bits))&31]);
    return native(name);
}
NSString* image_type(std::string_view mime) {
    if (mime == "image/png") return @"public.png";
    if (mime == "image/jpeg") return @"public.jpeg";
    if (mime == "image/tiff") return @"public.tiff";
#if !TARGET_OS_IPHONE
    if (mime == "image/bmp") return @"com.microsoft.bmp";
#endif
    return nil;
}
}

core::Result<MultiFormatClipboardData> read_multiformat_pasteboard(void* handle, const std::vector<std::string>& names) {
    if (!NSThread.isMainThread) return core::fail(core::ErrorCode::wrong_executor,"Clipboard requires the main thread");
    if (!handle) return core::fail(core::ErrorCode::invalid_argument,"An explicit pasteboard is required");
    MultiFormatClipboardData probe;
    for (const auto& name : names) probe.formats.push_back({name,{}});
    if (!detail::valid_multiformat_clipboard(probe)) return core::fail(core::ErrorCode::invalid_argument,"Invalid clipboard format list");
    auto standard=detail::read_pasteboard(handle);if (!standard) return std::unexpected(standard.error());
    MultiFormatClipboardData result;result.content=std::move(*standard);
    @try {
#if TARGET_OS_IPHONE
        auto board=(__bridge UIPasteboard*)handle;
#else
        auto board=(__bridge NSPasteboard*)handle;
#endif
        for (const auto& name : names) {
#if TARGET_OS_IPHONE
            NSData* data=[board dataForPasteboardType:native_type(name)];
#else
            NSData* data=[board dataForType:native_type(name)];
#endif
            if (!data) continue;
            if (data.length > 64u*1024u*1024u) return core::fail(core::ErrorCode::out_of_range,"Clipboard format exceeds its budget");
            ClipboardRepresentation format;format.mime=name;
            if (data.length) {
                auto* bytes=static_cast<const std::uint8_t*>(data.bytes);
                format.bytes.assign(bytes,bytes+data.length);
            }
            result.formats.push_back(std::move(format));
        }
        if (!detail::valid_multiformat_clipboard(result))
            return core::fail(core::ErrorCode::out_of_range,"Clipboard formats exceed their combined budget");
        return result;
    } @catch (NSException* error) {
        const char* message=error.reason.UTF8String;
        return core::fail(core::ErrorCode::failed,message ? message : "Cannot read clipboard formats");
    }
}

core::Result<void> write_multiformat_pasteboard(void* handle, const MultiFormatClipboardData& payload) {
    if (!NSThread.isMainThread) return core::fail(core::ErrorCode::wrong_executor,"Clipboard requires the main thread");
    if (!handle || !detail::valid_multiformat_clipboard(payload))
        return core::fail(core::ErrorCode::invalid_argument,"Invalid clipboard payload or pasteboard");
    if (!payload.content.image.empty() && !image_type(payload.content.image_mime))
        return core::fail(core::ErrorCode::unsupported,"This pasteboard cannot carry the image format");
#if TARGET_OS_IPHONE
    if (!payload.content.files.empty()) return core::fail(core::ErrorCode::unsupported,"UIKit file sharing requires a document picker");
#endif
    @try {
#if TARGET_OS_IPHONE
        NSMutableDictionary* item=[NSMutableDictionary new];
        if (!payload.content.text.empty()) item[@"public.utf8-plain-text"]=native(payload.content.text);
        if (!payload.content.url.empty()) {
            NSURL* url=[NSURL URLWithString:native(payload.content.url)];
            if (!url) return core::fail(core::ErrorCode::invalid_argument,"Invalid clipboard URL");
            item[@"public.url"]=url;
        }
        if (!payload.content.image.empty()) item[image_type(payload.content.image_mime)]=
            [NSData dataWithBytes:payload.content.image.data() length:payload.content.image.size()];
        for (const auto& format : payload.formats)
            item[native_type(format.mime)]=[NSData dataWithBytes:format.bytes.data() length:format.bytes.size()];
        auto board=(__bridge UIPasteboard*)handle;
        board.items=item.count ? @[item] : @[];
#else
        NSPasteboardItem* item=[NSPasteboardItem new];
        bool present=false,ok=true;
        if (!payload.content.text.empty()) { present=true;ok=ok&&[item setString:native(payload.content.text) forType:NSPasteboardTypeString]; }
        if (!payload.content.url.empty()) { present=true;ok=ok&&[item setString:native(payload.content.url) forType:NSPasteboardTypeURL]; }
        if (!payload.content.image.empty()) { present=true;ok=ok&&[item setData:[NSData dataWithBytes:payload.content.image.data() length:payload.content.image.size()] forType:image_type(payload.content.image_mime)]; }
        for (const auto& format : payload.formats) { present=true;ok=ok&&[item setData:[NSData dataWithBytes:format.bytes.data() length:format.bytes.size()] forType:native_type(format.mime)]; }
        if (!ok) return core::fail(core::ErrorCode::failed,"Cannot prepare pasteboard representations");
        NSMutableArray* items=[NSMutableArray new];if (present) [items addObject:item];
        for (const auto& file : payload.content.files) [items addObject:[NSURL fileURLWithPath:native(file)]];
        auto board=(__bridge NSPasteboard*)handle;[board clearContents];
        if (items.count && ![board writeObjects:items]) return core::fail(core::ErrorCode::failed,"Cannot publish clipboard representations");
#endif
        return {};
    } @catch (NSException* error) {
        const char* message=error.reason.UTF8String;
        return core::fail(core::ErrorCode::failed,message ? message : "Cannot write clipboard formats");
    }
}
} // namespace ii::gui
