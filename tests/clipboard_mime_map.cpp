#include "../src/Platform/ClipboardMimeMap.h"
#include <stdexcept>
namespace {
using namespace ii::gui;
using namespace ii::gui::detail;
void check(bool value,const char* message){if(!value)throw std::runtime_error(message);}
void run(){
    MultiFormatClipboardData original;
    original.content.text="hello";original.content.image_mime="image/png";original.content.image={1,0,2};
    original.content.files={"/tmp/한 글 #.png"};original.content.url="https://example.com/";
    original.formats={{"application/vnd.iisacc.canvas",{0,255,0}},{"text/html",{}}};
    auto encoded=clipboard_mime_encode(original);check(bool(encoded),"Valid native formats must encode");
    auto decoded=clipboard_mime_decode(*encoded,{"application/vnd.iisacc.canvas","text/html"});
    check(decoded && decoded->content.text==original.content.text && decoded->content.image==original.content.image &&
          decoded->content.files==original.content.files && decoded->content.url==original.content.url &&
          decoded->formats==original.formats,"Native MIME representations must round-trip without truncating bytes");
    original.formats.push_back({"image/png",{9}});
    check(!clipboard_mime_encode(original),"Conflicting standard and custom MIME bytes must be rejected before publication");
    ClipboardMimeMap malformed{{"text/uri-list",{'f','i','l','e',':','/','/','/','%','Q','0'}}};
    check(!clipboard_mime_decode(malformed,{}),"Malformed local file URIs cannot escape as paths");
}
}
int main(){run();}
