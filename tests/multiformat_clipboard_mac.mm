#import <AppKit/AppKit.h>
#include <iiGUI/CanvasClipboard.h>
#include <stdexcept>

namespace {
using namespace ii::gui;
void check(bool value,const char* message) { if (!value) throw std::runtime_error(message); }
void run() {
    NSPasteboard* board=[NSPasteboard pasteboardWithUniqueName];
    MultiFormatClipboardData payload;
    payload.content.text="한글 clipboard";
    payload.content.image_mime="image/png";
    payload.content.image={137,80,78,71};
    payload.formats={{"application/vnd.iisacc.canvas",{1,0,2}},{"text/html",{'<','b','>'}}};
    auto written=write_multiformat_pasteboard((__bridge void*)board,payload);
    check(bool(written),"Writing all formats to a private pasteboard failed");
    auto read=read_multiformat_pasteboard((__bridge void*)board,{"application/vnd.iisacc.canvas","text/html"});
    check(read && read->content.text==payload.content.text && read->content.image==payload.content.image &&
          read->formats==payload.formats,"Native clipboard representations must round-trip together");
    payload.formats.push_back(payload.formats.front());
    check(!write_multiformat_pasteboard((__bridge void*)board,payload),"Duplicate formats must be rejected");
    read=read_multiformat_pasteboard((__bridge void*)board,{"application/vnd.iisacc.canvas"});
    check(read && read->content.text=="한글 clipboard" && read->formats.size()==1,
          "A rejected batch must preserve existing clipboard content");
    [board releaseGlobally];
}
}
int main() { @autoreleasepool { run(); } }
