#include "EditingC.h"
#include <iiGUI/EditTargets.h>
#include <iiGUI/Desktop.h>
#include <iiGUI/CanvasClipboard.h>
#include <iiGUI/MobilePresentationHostAdapter.h>
#include "../Platform/DesktopIndicatorPolicy.h"
#include <algorithm>
#include <cstring>
#include <exception>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using namespace ii::gui;
void message(char* output,size_t capacity,const char* text) noexcept {
    if (!output || !capacity) return;
    const auto length=(std::min)(capacity-1,std::strlen(text));
    std::memcpy(output,text,length);output[length]='\0';
}
template<class Work> int guarded(char* output,size_t capacity,Work&& work) noexcept {
    try { work();message(output,capacity,"");return 0; }
    catch (const std::exception& error) { message(output,capacity,error.what());return 1; }
    catch (...) { message(output,capacity,"iiGUI operation failed");return 1; }
}
std::string text(iigui_bytes input) {
    if (input.size && !input.data) throw std::invalid_argument("Null byte span");
    return input.size ? std::string(reinterpret_cast<const char*>(input.data),input.size) : std::string{};
}
std::vector<std::uint8_t> bytes(iigui_bytes input) {
    if (input.size && !input.data) throw std::invalid_argument("Null byte span");
    return input.size ? std::vector<std::uint8_t>(input.data,input.data+input.size) : std::vector<std::uint8_t>{};
}
template<class T> T take(ii::core::Result<T> result) {
    if (!result) throw std::runtime_error(result.error().message);
    return std::move(*result);
}
}

extern "C" {
uint32_t iigui_editing_abi_version(void) { return 1; }
// This value-only query does not create a host, retain state or access the OS.
size_t iigui_desktop_menu_capacity(void) { return ii::gui::AppMenuItem::maximum_tree_items; }
int iigui_desktop_indicator_capabilities(int backend,uint32_t* output,char* error,size_t capacity) {
    return guarded(error,capacity,[&] {
        if(!output || backend<0 || backend>static_cast<int>(HostBackend::none)) throw std::invalid_argument("Invalid desktop backend");
        const auto c=detail::indicator_capabilities(static_cast<HostBackend>(backend));
        *output=(c.icon_overlay?1u:0u)|(c.badge?2u:0u)|(c.status_icon?4u:0u)|(c.status_text?8u:0u)|(c.action_icon?16u:0u);
    });
}
int iigui_route_edit(const iigui_edit_target* input,size_t count,int action,ptrdiff_t* output,char* error,size_t capacity) {
    return guarded(error,capacity,[&] {
        if (!output || (count && !input) || count>65536) throw std::invalid_argument("Invalid edit target array");
        std::vector<EditTarget> targets;targets.reserve(count);
        for (size_t i=0;i<count;++i)
            targets.push_back({text(input[i].id),static_cast<EditTargetKind>(input[i].kind),bool(input[i].focused),input[i].actions});
        auto route=take(FocusedEditTargetRouter{}.execute(targets,static_cast<EditAction>(action)));
        *output=-1;
        if (route) for (size_t i=0;i<count;++i) if (targets[i].focused) { *output=static_cast<ptrdiff_t>(i);break; }
    });
}
int iigui_text_action(int action,uint32_t flags,size_t selection_start,size_t selection_length,
    iigui_bytes editor_text,iigui_bytes paste,int* kind,int* key,char* copied,size_t copied_capacity,char* error,size_t capacity) {
    return guarded(error,capacity,[&] {
        if (!kind || !key) throw std::invalid_argument("Missing text action output");
        WidgetSnapshot editor{.kind=WidgetKind::input_field,.id="python"};
        editor.focused=bool(flags&1);editor.enabled=bool(flags&2);editor.visible=bool(flags&4);
        editor.input_blocked=bool(flags&8);editor.read_only=bool(flags&16);editor.password=bool(flags&32);
        editor.text_input=true;editor.text=text(editor_text);editor.text_selection={selection_start,selection_length};
        ClipboardContent clipboard;clipboard.text=text(paste);
        auto event=take(NativeTextEditActionSink{}.execute(editor,static_cast<EditAction>(action),
            action==static_cast<int>(EditAction::paste)?&clipboard:nullptr));
        *kind=event ? (event->input ? (event->input->kind==WidgetInputKind::text ? 2 : 1) : 3) : 0;
        *key=event && event->input ? static_cast<int>(event->input->key) : 0;
        const auto selected=event && event->clipboard_write ? event->clipboard_write->text : std::string{};
        if (!copied || copied_capacity <= selected.size()) throw std::invalid_argument("Clipboard output buffer is too small");
        std::memcpy(copied,selected.data(),selected.size());copied[selected.size()]='\0';
    });
}
int iigui_clipboard_choose(iigui_bytes input_text,iigui_bytes image_mime,iigui_bytes image,
    const iigui_clipboard_format* formats,size_t count,ptrdiff_t* output,char* error,size_t capacity) {
    return guarded(error,capacity,[&] {
        if (!output || (count && !formats) || count>32) throw std::invalid_argument("Invalid clipboard format array");
        ClipboardContent content;content.text=text(input_text);content.image_mime=text(image_mime);content.image=bytes(image);
        std::vector<ClipboardRepresentation> extra;extra.reserve(count);
        for (size_t i=0;i<count;++i) extra.push_back({text(formats[i].mime),bytes(formats[i].bytes)});
        auto payload=take(MultiFormatClipboardPayload{}.execute(std::move(content),std::move(extra)));
        auto selected=take(CanvasClipboardBridge{}.execute(payload));
        *output=-1;
        if (selected) {
            *output=-2;
            if (selected->mime=="application/vnd.iisacc.canvas")
                for (size_t i=0;i<payload.formats.size();++i)
                    if (payload.formats[i].mime==selected->mime) { *output=static_cast<ptrdiff_t>(i);break; }
        }
    });
}
int iigui_mobile_plan(int platform,int kind,void* parent,int attached,int busy,int scenes,int display_id,
                      void* ios_display,int* output,char* error,size_t capacity) {
    return guarded(error,capacity,[&] {
        if (!output) throw std::invalid_argument("Missing presentation output");
        MobilePresentationRequest request{static_cast<MobileHostPlatform>(platform),static_cast<MobilePresentationKind>(kind),
            parent,bool(attached),bool(busy),bool(scenes),display_id,ios_display};
        *output=static_cast<int>(take(MobilePresentationHostAdapter{}.execute(request)).host);
    });
}
}
