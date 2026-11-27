#include <iiGUI/NativeDesktop_p.hpp>
#include <iiGUI/DesktopCommon.h>
#include <iiGUI/CanvasClipboard.h>
#include "ClipboardMimeMap.h"
#include "ReadinessWait.h"
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <gio/gio.h>
#include <chrono>
#include <cstring>
#include <map>
#include <thread>
#include <algorithm>

namespace ii::gui {
namespace {
constexpr std::size_t Maximum=64*1024*1024;
struct Transfer final {Window window;Atom property;std::shared_ptr<const std::string> bytes;std::size_t offset=0;std::chrono::steady_clock::time_point created=std::chrono::steady_clock::now();};
struct Desktop final {Display* display=nullptr;Window window=0;std::thread::id owner;ClipboardContent value;std::map<Atom,std::shared_ptr<const std::string>> formats;std::vector<Transfer> transfers;} desktop;
void require(){if(!desktop.display||desktop.owner!=std::this_thread::get_id())throw std::logic_error("Desktop selection requires an open native UI host on its owning thread");}
std::string uri(std::string_view path){constexpr char digits[]="0123456789ABCDEF";std::string out="file://";for(unsigned char c:path){if((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='/'||c=='-'||c=='_'||c=='.'||c=='~')out+=char(c);else{out+='%';out+=digits[c>>4];out+=digits[c&15];}}return out;}
void uris(ClipboardContent& value,std::string_view content){while(!content.empty()){auto end=content.find_first_of("\r\n");auto line=content.substr(0,end);if(!line.empty()&&line.front()!='#'){if(line.starts_with("file://")){line.remove_prefix(7);if(line.starts_with("localhost/"))line.remove_prefix(9);if(line.empty()||line.front()!='/')throw std::invalid_argument("Remote file URI is unsupported");std::string path;for(std::size_t i=0;i<line.size();++i){auto c=line[i];if(c=='%'){auto digit=[](char n){return n>='0'&&n<='9'?n-'0':n>='A'&&n<='F'?n-'A'+10:n>='a'&&n<='f'?n-'a'+10:-1;};if(i+2>=line.size()||digit(line[i+1])<0||digit(line[i+2])<0)throw std::invalid_argument("Invalid URI escaping");c=char(digit(line[i+1])*16+digit(line[i+2]));i+=2;}path+=c;}value.files.push_back(std::move(path));}else if(value.url.empty())value.url=line;}
        if(end==content.npos)break;content.remove_prefix(end+1);}}
struct Match final{Window window;Atom property;bool selection;};
Bool matching(Display*,XEvent* event,XPointer raw){const auto& target=*reinterpret_cast<Match*>(raw);return target.selection?(event->type==SelectionNotify&&event->xselection.requestor==target.window&&event->xselection.target==target.property):(event->type==PropertyNotify&&event->xproperty.window==target.window&&event->xproperty.atom==target.property&&event->xproperty.state==PropertyNewValue);}
XEvent wait(Display* display,Match target){const auto limit=std::chrono::steady_clock::now()+std::chrono::seconds(2);for(;;){XEvent event{};if(XCheckIfEvent(display,&event,matching,reinterpret_cast<XPointer>(&target)))return event;const auto ready=detail::wait_readable_until(ConnectionNumber(display),limit);if(ready==detail::Readiness::timeout)throw std::runtime_error("Desktop selection owner did not respond");if(ready==detail::Readiness::failed)throw std::runtime_error("Desktop selection connection failed");XEventsQueued(display,QueuedAfterReading);}}
std::pair<Atom,std::string> property(Display* display,Window window,Atom property,bool remove){Atom type=0;int format=0;unsigned long count=0,remaining=0;unsigned char* bytes=nullptr;const auto result=XGetWindowProperty(display,window,property,0,long(Maximum/4),remove,AnyPropertyType,&type,&format,&count,&remaining,&bytes);struct Release final{unsigned char* bytes;~Release(){if(bytes)XFree(bytes);}}release{bytes};if(result!=Success||remaining||count>Maximum||(format!=8&&format!=32&&format!=0)||(format==32&&count>Maximum/sizeof(unsigned long)))throw std::length_error("Invalid or oversized X11 selection property");
    // Xlib expands format-32 properties to native unsigned longs. TARGETS and
    // INCR are handled by type; binary image/text data always has format 8.
    if(format==32){std::string out;out.resize(count*sizeof(unsigned long));if(count)std::memcpy(out.data(),bytes,out.size());return {type,std::move(out)};}return {type,count?std::string(reinterpret_cast<const char*>(bytes),count):std::string{}};
}
std::string selection(Display* display,Window window,Atom owner,Atom target){Atom prop=XInternAtom(display,"_IIGUI_SELECTION_READ",False);XDeleteProperty(display,window,prop);XConvertSelection(display,owner,target,prop,window,CurrentTime);XFlush(display);auto event=wait(display,{window,target,true});if(event.xselection.property==None)return {};auto initial=property(display,window,prop,true);if(initial.first!=XInternAtom(display,"INCR",False))return std::move(initial.second);XFlush(display);std::string result;for(;;){wait(display,{window,prop,false});auto block=property(display,window,prop,true);if(block.second.empty())break;if(block.second.size()>Maximum-result.size())throw std::length_error("Incremental selection exceeds its byte budget");result+=block.second;XFlush(display);}return result;}
}
namespace detail {
void bind_desktop(void* display,std::uintptr_t window){if(desktop.display&&desktop.display!=display)return;desktop.display=static_cast<Display*>(display);desktop.window=window;desktop.owner=std::this_thread::get_id();}
void unbind_desktop(void* display){if(desktop.display==display)desktop=Desktop{};}
bool desktop_event(void* pointer){if(!desktop.display)return false;auto& event=*static_cast<XEvent*>(pointer);const auto now=std::chrono::steady_clock::now();std::erase_if(desktop.transfers,[&](const auto& transfer){return now-transfer.created>std::chrono::seconds(5);});
    if(event.type==SelectionClear&&event.xselectionclear.selection==XInternAtom(desktop.display,"CLIPBOARD",False)){desktop.value={};desktop.formats.clear();desktop.transfers.clear();return true;}
    if(event.type==SelectionRequest&&event.xselectionrequest.owner==desktop.window){auto request=event.xselectionrequest;XEvent reply{};reply.xselection={SelectionNotify,0,True,desktop.display,request.requestor,request.selection,request.target,None,request.time};const auto prop=request.property==None?request.target:request.property;
        if(request.target==XInternAtom(desktop.display,"TARGETS",False)){std::vector<Atom> targets{XInternAtom(desktop.display,"TARGETS",False)};for(const auto& [atom,bytes]:desktop.formats)targets.push_back(atom);XChangeProperty(desktop.display,request.requestor,prop,XA_ATOM,32,PropModeReplace,reinterpret_cast<const unsigned char*>(targets.data()),int(targets.size()));reply.xselection.property=prop;}
        else if(auto found=desktop.formats.find(request.target);found!=desktop.formats.end()){const auto& data=*found->second;const auto chunk=std::size_t(std::max(4096L,XMaxRequestSize(desktop.display)*4-1024));if(data.size()<=chunk)XChangeProperty(desktop.display,request.requestor,prop,request.target,8,PropModeReplace,reinterpret_cast<const unsigned char*>(data.data()),int(data.size()));else if(desktop.transfers.size()<16){XWindowAttributes attributes{};XGetWindowAttributes(desktop.display,request.requestor,&attributes);XSelectInput(desktop.display,request.requestor,attributes.your_event_mask|PropertyChangeMask);unsigned long size=data.size();XChangeProperty(desktop.display,request.requestor,prop,XInternAtom(desktop.display,"INCR",False),32,PropModeReplace,reinterpret_cast<const unsigned char*>(&size),1);desktop.transfers.push_back({request.requestor,prop,found->second});}else return true;reply.xselection.property=prop;}
        XSendEvent(desktop.display,request.requestor,False,0,&reply);XFlush(desktop.display);return true;}
    if(event.type==PropertyNotify&&event.xproperty.state==PropertyDelete){for(auto it=desktop.transfers.begin();it!=desktop.transfers.end();++it)if(it->window==event.xproperty.window&&it->property==event.xproperty.atom){const auto chunk=std::size_t(std::max(4096L,XMaxRequestSize(desktop.display)*4-1024));const auto size=std::min(chunk,it->bytes->size()-it->offset);auto target=XInternAtom(desktop.display,"UTF8_STRING",False);for(const auto& [atom,value]:desktop.formats)if(value==it->bytes){target=atom;break;}XChangeProperty(desktop.display,it->window,it->property,target,8,PropModeReplace,reinterpret_cast<const unsigned char*>(it->bytes->data()+it->offset),int(size));it->offset+=size;if(size)it->created=std::chrono::steady_clock::now();else desktop.transfers.erase(it);XFlush(desktop.display);return true;}}
    return false;
}
core::Result<ClipboardContent> read_x11_selection(void* raw,std::uintptr_t window,unsigned long owner){try{auto* display=static_cast<Display*>(raw);ClipboardContent result;auto targets=selection(display,window,owner,XInternAtom(display,"TARGETS",False));if(targets.size()%sizeof(unsigned long)||targets.size()/sizeof(unsigned long)>512)throw std::invalid_argument("Too many desktop selection targets");std::vector<Atom> available(targets.size()/sizeof(unsigned long));if(!targets.empty())std::memcpy(available.data(),targets.data(),available.size()*sizeof(Atom));const auto read=[&](const char* name){auto atom=XInternAtom(display,name,False);if(std::ranges::find(available,atom)==available.end())return std::string{};return selection(display,window,owner,atom);};result.text=read("UTF8_STRING");if(result.text.empty())result.text=read("text/plain;charset=utf-8");auto files=read("text/uri-list");if(!files.empty())uris(result,files);for(const auto* mime:{"image/png","image/tiff","image/jpeg","image/bmp"}){auto bytes=read(mime);if(!bytes.empty()){result.image.assign(bytes.begin(),bytes.end());result.image_mime=mime;break;}}if(!valid_clipboard(result))throw std::invalid_argument("Desktop selection contains invalid data");return result;}catch(...){return core::fail(core::ErrorCode::failed,"Cannot read the native desktop selection",std::current_exception());}}
}
core::Result<ClipboardContent> read_clipboard(){try{require();auto selection=XInternAtom(desktop.display,"CLIPBOARD",False);if(XGetSelectionOwner(desktop.display,selection)==desktop.window)return desktop.value;return detail::read_x11_selection(desktop.display,desktop.window,selection);}catch(...){return core::fail(core::ErrorCode::failed,"Cannot read the native clipboard",std::current_exception());}}
core::Result<void> write_clipboard(const ClipboardContent& value){if(!detail::valid_clipboard(value))return core::fail(core::ErrorCode::invalid_argument,"Invalid clipboard data");try{require();desktop.formats.clear();desktop.value=value;const auto put=[&](const char* name,std::string bytes){desktop.formats[XInternAtom(desktop.display,name,False)]=std::make_shared<const std::string>(std::move(bytes));};if(!value.text.empty()){put("UTF8_STRING",value.text);put("text/plain;charset=utf-8",value.text);}std::string list;for(const auto& path:value.files)list+=uri(path)+"\r\n";if(!value.url.empty())list+=value.url+"\r\n";if(!list.empty())put("text/uri-list",std::move(list));if(!value.image.empty())put(value.image_mime.c_str(),{reinterpret_cast<const char*>(value.image.data()),value.image.size()});XSetSelectionOwner(desktop.display,XInternAtom(desktop.display,"CLIPBOARD",False),desktop.window,CurrentTime);XConvertSelection(desktop.display,XInternAtom(desktop.display,"CLIPBOARD_MANAGER",False),XInternAtom(desktop.display,"SAVE_TARGETS",False),None,desktop.window,CurrentTime);XFlush(desktop.display);return {};}catch(...){return core::fail(core::ErrorCode::failed,"Cannot write the native clipboard",std::current_exception());}}
core::Result<MultiFormatClipboardData> read_multiformat_pasteboard(void* raw,const std::vector<std::string>& names){
    if(!raw)return core::fail(core::ErrorCode::invalid_argument,"X11 clipboard endpoint is required");
    try{
        require();const auto& endpoint=*static_cast<X11ClipboardEndpoint*>(raw);
        if(endpoint.display!=desktop.display||endpoint.window!=desktop.window)
            return core::fail(core::ErrorCode::invalid_argument,"X11 clipboard endpoint does not own the selection");
        // Validate the request before contacting a selection owner.
        if(auto probe=detail::clipboard_mime_decode({},names);!probe)return std::unexpected(probe.error());
        auto* display=desktop.display;const auto clipboard=XInternAtom(display,"CLIPBOARD",False);
        std::vector<std::string> wanted{"text/plain;charset=utf-8","UTF8_STRING","text/plain","text/uri-list",
                                        "image/png","image/tiff","image/jpeg","image/bmp"};
        for(const auto& name:names)if(std::ranges::find(wanted,name)==wanted.end())wanted.push_back(name);
        detail::ClipboardMimeMap values;std::size_t total=0;constexpr std::size_t budget=std::size_t{288}*1024*1024;
        const auto insert=[&](const std::string& name,const std::string& data){
            if(data.size()>budget-total)throw std::length_error("X11 clipboard exceeds its combined budget");
            total+=data.size();values.emplace(name,std::vector<std::uint8_t>(data.begin(),data.end()));
        };
        const auto needed=[&](const std::string& name){
            if(name=="UTF8_STRING"&&values.contains("text/plain;charset=utf-8"))return false;
            if(name=="text/plain"&&std::ranges::find(names,name)==names.end()&&
               (values.contains("text/plain;charset=utf-8")||values.contains("UTF8_STRING")))return false;
            return true;
        };
        if(XGetSelectionOwner(display,clipboard)==desktop.window){
            for(const auto& name:wanted){auto found=desktop.formats.find(XInternAtom(display,name.c_str(),False));
                if(found!=desktop.formats.end()&&needed(name))insert(name,*found->second);}
        }else{
            auto targets=selection(display,desktop.window,clipboard,XInternAtom(display,"TARGETS",False));
            if(targets.size()%sizeof(unsigned long)||targets.size()/sizeof(unsigned long)>512)throw std::invalid_argument("Invalid X11 clipboard targets");
            std::vector<Atom> available(targets.size()/sizeof(unsigned long));
            if(!targets.empty())std::memcpy(available.data(),targets.data(),targets.size());
            for(const auto& name:wanted){const auto atom=XInternAtom(display,name.c_str(),False);
                if(needed(name)&&std::ranges::find(available,atom)!=available.end())insert(name,selection(display,desktop.window,clipboard,atom));}
        }
        if(!values.contains("text/plain;charset=utf-8"))if(auto found=values.find("UTF8_STRING");found!=values.end())
            values.emplace("text/plain;charset=utf-8",std::move(found->second));
        return detail::clipboard_mime_decode(values,names);
    }catch(...){return core::fail(core::ErrorCode::failed,"Cannot read X11 clipboard formats",std::current_exception());}
}
core::Result<void> write_multiformat_pasteboard(void* raw,const MultiFormatClipboardData& payload){
    if(!raw)return core::fail(core::ErrorCode::invalid_argument,"X11 clipboard endpoint is required");
    auto encoded=detail::clipboard_mime_encode(payload);if(!encoded)return std::unexpected(encoded.error());
    try{
        require();const auto& endpoint=*static_cast<X11ClipboardEndpoint*>(raw);
        if(endpoint.display!=desktop.display||endpoint.window!=desktop.window)
            return core::fail(core::ErrorCode::invalid_argument,"X11 clipboard endpoint does not own the selection");
        auto standard=payload.content;
        if(auto found=encoded->find("text/plain;charset=utf-8");found!=encoded->end())encoded->emplace("UTF8_STRING",found->second);
        std::map<Atom,std::shared_ptr<const std::string>> formats;
        for(const auto& [name,bytes]:*encoded)formats.emplace(XInternAtom(desktop.display,name.c_str(),False),
            std::make_shared<const std::string>(bytes.begin(),bytes.end()));
        const auto clipboard=XInternAtom(desktop.display,"CLIPBOARD",False);
        XSetSelectionOwner(desktop.display,clipboard,desktop.window,CurrentTime);
        if(XGetSelectionOwner(desktop.display,clipboard)!=desktop.window)throw std::runtime_error("Cannot own X11 clipboard");
        desktop.value=std::move(standard);desktop.formats=std::move(formats);
        XConvertSelection(desktop.display,XInternAtom(desktop.display,"CLIPBOARD_MANAGER",False),
            XInternAtom(desktop.display,"SAVE_TARGETS",False),None,desktop.window,CurrentTime);XFlush(desktop.display);return {};
    }catch(...){return core::fail(core::ErrorCode::failed,"Cannot write X11 clipboard formats",std::current_exception());}
}
core::Result<void> open_external_url(std::string_view value){if(!detail::valid_external_url(value))return core::fail(core::ErrorCode::invalid_argument,"Expected a web, mail, or Society account URL");GError* error=nullptr;std::string url(value);if(!g_app_info_launch_default_for_uri(url.c_str(),nullptr,&error)){std::string message=error?error->message:"Desktop URL launch failed";if(error)g_error_free(error);return core::fail(core::ErrorCode::failed,std::move(message));}return {};}
}
