#include <iiGUI/CanvasClipboard.h>

#if !defined(__APPLE__) && !defined(_WIN32) && !defined(__ANDROID__) && !(defined(__linux__) && !defined(__EMSCRIPTEN__))
namespace ii::gui {
core::Result<MultiFormatClipboardData> read_multiformat_pasteboard(void*, const std::vector<std::string>&) {
    return core::fail(core::ErrorCode::unsupported,"Explicit native pasteboard adapters are only available on Apple platforms");
}
core::Result<void> write_multiformat_pasteboard(void*, const MultiFormatClipboardData&) {
    return core::fail(core::ErrorCode::unsupported,"Explicit native pasteboard adapters are only available on Apple platforms");
}
}
#endif
