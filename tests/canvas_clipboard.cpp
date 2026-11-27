#include <iiGUI/CanvasClipboard.h>
#include <stdexcept>

namespace {
using namespace ii::gui;
void check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
void run() {
    MultiFormatClipboardPayload builder;
    ClipboardContent content{.text="canvas",.image_mime="image/png",.image={137,80,78,71}};
    std::vector<ClipboardRepresentation> formats{{"application/vnd.iisacc.canvas",{1,2,3}},
                                                  {"text/html",{'<','b','>'}}};
    auto payload=builder.execute(content,formats);
    check(payload && payload->content.text=="canvas" && payload->content.image==content.image &&
          payload->formats==formats,"Representations must remain together without conversion");
    CanvasClipboardBridge bridge;
    auto selected=bridge.execute(*payload);
    check(selected && *selected && (*selected)->mime=="application/vnd.iisacc.canvas" &&
          (*selected)->bytes==std::vector<std::uint8_t>({1,2,3}),"Native canvas data must take precedence over the image preview");
    payload->formats.clear();
    selected=bridge.execute(*payload);
    check(selected && *selected && (*selected)->mime=="image/png" && (*selected)->bytes==content.image,
          "An encoded image must be usable when native canvas data is absent");
    payload->content.image.clear();payload->content.image_mime.clear();
    selected=bridge.execute(*payload);
    check(selected && !*selected,"Plain text must not be mistaken for an image");
    formats.push_back(formats.front());
    check(!builder.execute(content,formats),"Duplicate format names must be rejected atomically");
    formats={{"not a mime",{1}}};
    check(!builder.execute(content,formats),"Invalid format names must be rejected");
    content.text=std::string("x\0y",3);
    check(!builder.execute(content,{}),"Invalid standard content must be rejected");
}
}
int main() { run(); }
