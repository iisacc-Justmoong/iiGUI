#include "HostClipboardC.h"
#include "Host.h"
#include "CanvasClipboard.h"
#include <algorithm>
#include <cstring>
#include <exception>
#include <string_view>

namespace {
int failure(char *error,std::size_t capacity,std::string_view message) noexcept {
    if (error && capacity) {const auto size=std::min(capacity-1,message.size());
        std::memcpy(error,message.data(),size);error[size]='\0';}
    return 1;
}
}
extern "C" int iigui_host_clipboard_read_custom(void *host,const char *mime,uint8_t *output,size_t capacity,
    size_t *required,int *found,char *error,size_t error_capacity) {
    if (error && error_capacity) error[0]='\0';
    if (!host || !mime || !required || !found || (capacity && !output))
        return failure(error,error_capacity,"A host, MIME type and output state are required");
#if (defined(__linux__) && !defined(__ANDROID__)) || defined(_WIN32) || defined(__APPLE__)
    try {
        auto endpoint=static_cast<ii::gui::Host*>(host)->clipboard_endpoint();
        if (!endpoint) return failure(error,error_capacity,endpoint.error().message);
        auto result=ii::gui::read_multiformat_pasteboard(*endpoint,{mime});
        if (!result) return failure(error,error_capacity,result.error().message);
        const auto item=std::ranges::find(result->formats,std::string_view(mime),&ii::gui::ClipboardRepresentation::mime);
        const auto size=item==result->formats.end() ? std::size_t{} : item->bytes.size();
        *required=size;*found=item!=result->formats.end();
        if (output && capacity<size) return failure(error,error_capacity,"The clipboard output buffer is too small");
        if (output && size) std::memcpy(output,item->bytes.data(),size);
        return 0;
    } catch (const std::exception& exception) {return failure(error,error_capacity,exception.what());}
      catch (...) {return failure(error,error_capacity,"Cannot read clipboard data");}
#else
    return failure(error,error_capacity,"The host has no custom clipboard endpoint");
#endif
}
extern "C" int iigui_host_clipboard_write_custom(void *host,const char *mime,const uint8_t *bytes,size_t size,
    char *error,size_t error_capacity) {
    if (error && error_capacity) error[0]='\0';
    if (!host || !mime || (size && !bytes)) return failure(error,error_capacity,"A host, MIME type and bytes are required");
#if (defined(__linux__) && !defined(__ANDROID__)) || defined(_WIN32) || defined(__APPLE__)
    try {
        auto endpoint=static_cast<ii::gui::Host*>(host)->clipboard_endpoint();
        if (!endpoint) return failure(error,error_capacity,endpoint.error().message);
        std::vector<std::uint8_t> owned;
        if (size) owned.assign(bytes,bytes+size);
        auto payload=ii::gui::MultiFormatClipboardPayload{}.execute({},{{mime,std::move(owned)}});
        if (!payload) return failure(error,error_capacity,payload.error().message);
        auto written=ii::gui::write_multiformat_pasteboard(*endpoint,*payload);
        if (!written) return failure(error,error_capacity,written.error().message);
        return 0;
    } catch (const std::exception& exception) {return failure(error,error_capacity,exception.what());}
      catch (...) {return failure(error,error_capacity,"Cannot write clipboard data");}
#else
    return failure(error,error_capacity,"The host has no custom clipboard endpoint");
#endif
}
