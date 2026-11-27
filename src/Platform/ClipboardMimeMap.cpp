#include "ClipboardMimeMap.h"
#include "WaylandFileDrop.h"
#include <iiGUI/DesktopCommon.h>

namespace ii::gui::detail {
bool valid_multiformat_clipboard(const MultiFormatClipboardData&);
namespace {
std::vector<std::uint8_t> bytes(std::string_view value){return {value.begin(),value.end()};}
std::string string(const std::vector<std::uint8_t>& value){return {value.begin(),value.end()};}
std::string file_uri(std::string_view path){
    if(path.empty()||path.front()!='/')throw std::invalid_argument("Clipboard file paths must be absolute");
    constexpr char hex[]="0123456789ABCDEF";std::string result="file://";
    for(unsigned char c:path){
        if((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='/'||c=='-'||c=='_'||c=='.'||c=='~')result+=char(c);
        else{result+='%';result+=hex[c>>4];result+=hex[c&15];}
    }
    return result;
}
}
core::Result<ClipboardMimeMap> clipboard_mime_encode(const MultiFormatClipboardData& value){
    if(!valid_multiformat_clipboard(value))return core::fail(core::ErrorCode::invalid_argument,"Invalid clipboard payload");
    try{
        ClipboardMimeMap result;
        auto add=[&](std::string name,std::vector<std::uint8_t> data){
            const auto found=result.find(name);
            if(found!=result.end()){if(found->second!=data)throw std::invalid_argument("Conflicting clipboard MIME representations");return;}
            result.emplace(std::move(name),std::move(data));
        };
        if(!value.content.text.empty()){
            add("text/plain;charset=utf-8",bytes(value.content.text));add("text/plain",bytes(value.content.text));
        }
        std::string uris;
        for(const auto& path:value.content.files)uris+=file_uri(path)+"\r\n";
        if(!value.content.url.empty()){
            if(value.content.url.find_first_of("\r\n")!=std::string::npos)throw std::invalid_argument("Clipboard URL has line breaks");
            uris+=value.content.url+"\r\n";
        }
        if(!uris.empty())add("text/uri-list",bytes(uris));
        if(!value.content.image.empty())add(value.content.image_mime,value.content.image);
        for(const auto& format:value.formats)add(format.mime,format.bytes);
        return result;
    }catch(...){return core::fail(core::ErrorCode::invalid_argument,"Cannot encode clipboard MIME representations",std::current_exception());}
}
core::Result<MultiFormatClipboardData> clipboard_mime_decode(const ClipboardMimeMap& values,const std::vector<std::string>& requested){
    MultiFormatClipboardData probe;for(const auto& name:requested)probe.formats.push_back({name,{}});
    if(!valid_multiformat_clipboard(probe))return core::fail(core::ErrorCode::invalid_argument,"Invalid requested clipboard MIME types");
    try{
        MultiFormatClipboardData result;
        auto text=values.find("text/plain;charset=utf-8");if(text==values.end())text=values.find("text/plain");
        if(text!=values.end())result.content.text=string(text->second);
        if(const auto found=values.find("text/uri-list");found!=values.end()){
            auto list=string(found->second);auto files=wayland_file_uris(list);
            if(!files)throw std::invalid_argument("Malformed clipboard URI list");result.content.files=std::move(*files);
            std::string_view remaining=list;
            while(!remaining.empty()){
                const auto end=remaining.find_first_of("\r\n");const auto line=remaining.substr(0,end);
                if(!line.empty()&&line.front()!='#'&&!line.starts_with("file://")&&result.content.url.empty())result.content.url=line;
                if(end==remaining.npos)break;remaining.remove_prefix(end+1);
            }
        }
        for(const auto* name:{"image/png","image/tiff","image/jpeg","image/bmp"})
            if(const auto found=values.find(name);found!=values.end()&&!found->second.empty()){
                result.content.image_mime=name;result.content.image=found->second;break;
            }
        for(const auto& name:requested)if(const auto found=values.find(name);found!=values.end())result.formats.push_back({name,found->second});
        if(!valid_multiformat_clipboard(result))return core::fail(core::ErrorCode::out_of_range,"Clipboard MIME data exceeds its limits");
        return result;
    }catch(...){return core::fail(core::ErrorCode::invalid_argument,"Cannot decode clipboard MIME representations",std::current_exception());}
}
}
