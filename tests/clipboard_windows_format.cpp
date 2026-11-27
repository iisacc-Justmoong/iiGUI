#include "../src/Platform/WindowsClipboardPayload.h"
#include <stdexcept>

namespace {
void check(bool value,const char* message){if(!value)throw std::runtime_error(message);}
void run(){
    using namespace ii::gui::detail;
    const std::vector<std::uint8_t> bytes{0,1,0,255,7};
    auto prepared=windows_clipboard_encode(bytes);check(bool(prepared),"Valid Windows format was rejected");
    auto encoded=std::move(*prepared);
    encoded.push_back(0); // GlobalSize may include allocation padding.
    auto decoded=windows_clipboard_decode(encoded);
    check(decoded&&*decoded==bytes,"Windows custom format must preserve embedded NUL and exact length");
    encoded[0]=255;
    check(!windows_clipboard_decode(encoded),"A corrupted length cannot read beyond the allocation");
    encoded.clear();check(!windows_clipboard_decode(encoded),"A missing length must be rejected");
    auto encoded_empty=windows_clipboard_encode({});check(bool(encoded_empty),"Empty Windows format was rejected");
    auto empty=windows_clipboard_decode(*encoded_empty);
    check(empty&&empty->empty(),"An empty custom representation must survive");
}
}
int main(){run();}
