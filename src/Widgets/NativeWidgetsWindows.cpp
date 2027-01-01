#include <iiGUI/FontDatabase.h>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <windowsx.h>
#include <imm.h>
#include <shellapi.h>
#include <iiGUI/WidgetSurfaceNative.h>
#include <iiGUI/NativeCanvas.h>
#include <iiGUI/DesktopCommon.h>
#include "../Platform/Win32ImeProtocol.h"
#include "WindowsAccessibility.h"
#include "SurfaceInvalidation.h"
#include <algorithm>

namespace ii::gui::detail {
namespace {
std::string utf8(std::wstring_view text){if(text.empty())return {};const int n=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,text.data(),int(text.size()),nullptr,0,nullptr,nullptr);if(n<=0)throw std::runtime_error("Invalid native UTF-16 input");std::string value(std::size_t(n),'\0');WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,text.data(),int(text.size()),value.data(),n,nullptr,nullptr);return value;}
WidgetKey key(WPARAM value){switch(value){case VK_TAB:return WidgetKey::tab;case VK_RETURN:return WidgetKey::enter;case VK_ESCAPE:return WidgetKey::escape;case VK_SPACE:return WidgetKey::space;case VK_LEFT:return WidgetKey::left;case VK_RIGHT:return WidgetKey::right;case VK_UP:return WidgetKey::up;case VK_DOWN:return WidgetKey::down;case VK_HOME:return WidgetKey::home;case VK_END:return WidgetKey::end;case VK_BACK:return WidgetKey::backspace;case VK_DELETE:return WidgetKey::delete_forward;case VK_PRIOR:return WidgetKey::page_up;case VK_NEXT:return WidgetKey::page_down;case VK_INSERT:return WidgetKey::insert;default:return WidgetKey::character;}}
WidgetInput event(WidgetInputKind kind){return {.kind=kind,.shift=(GetKeyState(VK_SHIFT)&0x8000)!=0,.control=(GetKeyState(VK_CONTROL)&0x8000)!=0,.alt=(GetKeyState(VK_MENU)&0x8000)!=0,.meta=(GetKeyState(VK_LWIN)&0x8000)||(GetKeyState(VK_RWIN)&0x8000),.timestamp=double(DWORD(GetMessageTime()))/1000};}
static_assert(GCS_COMPSTR==win32_ime_composition&&GCS_CURSORPOS==win32_ime_cursor&&GCS_RESULTSTR==win32_ime_result);
std::optional<WidgetSnapshot> active_editor(const WidgetSurfaceCallbacks& callbacks){
    auto value=focused_editor_snapshot(callbacks);
    if(!value||!value->enabled||!value->visible||!value->focused||!value->text_input||value->input_blocked)return {};
    return value;
}
struct Win32ImeHost final {
    WidgetSurfaceCallbacks& callbacks;
    std::optional<WidgetSnapshot> focus(){return active_editor(callbacks);}
    core::Result<void> send(WidgetInput input){
        auto deliver=callbacks.text_service;
        if(!deliver)return core::fail(core::ErrorCode::closed,"Windows text service is unavailable");
        return deliver(std::move(input));
    }
};
}
struct NativeWidgetSurface::Impl final {
    HWND parent;WidgetSurfaceCallbacks callbacks;std::function<void()> wake;std::shared_ptr<NativeCanvas> canvas;
    Win32ImeProtocol ime;Win32Utf16Input text_input;WindowsAccessibility accessibility;
    SurfaceInvalidation dirty;
    bool frame_paced=false,releasing_capture=false,owned_drop_registration=false,owned_capture=false;
    bool native_pointer_hidden=false,tracking_mouse=false;
    Impl(HWND window,WidgetSurfaceCallbacks value,std::shared_ptr<NativeCanvas> bound={},std::function<void()> external={})
        :parent(window),callbacks(std::move(value)),wake(std::move(external)),
         canvas(bound?std::move(bound):std::make_shared<NativeCanvas>(window,nullptr,Acceleration::prefer_hardware,callbacks.renderer,callbacks.presentations)),
         accessibility(window,callbacks){
        if(!wake){
            DragAcceptFiles(parent,TRUE);owned_drop_registration=true;
        }
    }
    ~Impl(){
        set_pointer_hidden(false);
        if(owned_capture && GetCapture()==parent)ReleaseCapture();
        if(owned_drop_registration && IsWindow(parent))DragAcceptFiles(parent,FALSE);
    }
    // Update the current client cursor and remember the override for the next
    // WM_SETCURSOR. The window's nonclient and other windows keep OS cursors.
    void set_pointer_hidden(bool hidden){
        if(native_pointer_hidden==hidden)return;
        native_pointer_hidden=hidden;
        POINT point{};
        if(!GetCursorPos(&point)||WindowFromPoint(point)!=parent)return;
        RECT bounds{};
        if(ScreenToClient(parent,&point)&&GetClientRect(parent,&bounds)&&PtInRect(&bounds,point))
            SetCursor(hidden?nullptr:LoadCursorW(nullptr,IDC_ARROW));
    }
    double scale()const{const auto dpi=GetDpiForWindow(parent);return dpi?dpi/96.:1;}
    Size size()const{RECT r{};GetClientRect(parent,&r);return {(r.right-r.left)/scale(),(r.bottom-r.top)/scale()};}
    void invalidate(){accessibility.invalidate();dirty.invalidate();if(!frame_paced){if(wake)wake();else InvalidateRect(parent,nullptr,FALSE);}}
    void flush(){if(!dirty.pending())return;auto s=size();if(s.width<=0||s.height<=0)return;(void)dirty.flush([&]{auto frame=callbacks.frame(s);accessibility.refresh();canvas->draw(frame,scale(),s.height);});}
    void send(WidgetInput input){callbacks.input(std::move(input));invalidate();}
    void ime_result(core::Result<void> result){
        if(!result){if(result.error().cause&&callbacks.failure)callbacks.failure(result.error().cause);return;}
        invalidate();
    }
    std::optional<WidgetSnapshot> editor()const{return active_editor(callbacks);}
    void caret(){auto focused=editor();if(!focused)return;auto r=focused->caret_bounds;HIMC context=ImmGetContext(parent);if(!context)return;COMPOSITIONFORM form{CFS_POINT,{LONG(r.x*scale()),LONG((r.y+r.height)*scale())},{}};ImmSetCompositionWindow(context,&form);CANDIDATEFORM candidates{0,CFS_CANDIDATEPOS,form.ptCurrentPos,{}};ImmSetCandidateWindow(context,&candidates);ImmReleaseContext(parent,context);}
    bool process(const MSG& message){
        const auto code=message.message;const auto w=message.wParam;const auto l=message.lParam;const auto dpi=scale();
        if(accessibility.input(&message))return true;
        if(code==WM_SETTEXT||code==WM_SIZE||code==WM_DPICHANGED)accessibility.invalidate();
        if(code==WM_MOVE||code==WM_WINDOWPOSCHANGED){accessibility.refresh();return false;}
        if(code==WM_DROPFILES){auto drop=reinterpret_cast<HDROP>(w);struct Release final{HDROP value;~Release(){DragFinish(value);}} release{drop};auto content=std::make_shared<ClipboardContent>();POINT location{};DragQueryPoint(drop,&location);const UINT count=DragQueryFileW(drop,0xffffffff,nullptr,0);if(count>256)return true;for(UINT i=0;i<count;++i){const UINT length=DragQueryFileW(drop,i,nullptr,0);if(length>32768)return true;std::wstring path(std::size_t(length)+1,L'\0');DragQueryFileW(drop,i,path.data(),length+1);path.resize(length);content->files.push_back(utf8(path));}if(valid_clipboard(*content))send({.kind=WidgetInputKind::drop,.x=location.x/dpi,.y=location.y/dpi,.content=std::move(content)});return true;}
        if(code==WM_PAINT){if(wake)return false;PAINTSTRUCT paint{};BeginPaint(parent,&paint);dirty.invalidate();flush();EndPaint(parent,&paint);return true;}if(code==WM_SIZE){if(wake){invalidate();return false;}dirty.invalidate();flush();return false;}
        // The host applies the suggested frame after this event. A paint before
        // that transaction finishes would use a mixture of old size/new DPI.
        if(code==WM_DPICHANGED){dirty.invalidate();return false;}
        if(code==WM_CAPTURECHANGED){owned_capture=false;if(releasing_capture)return false;}
        if(code==WM_KILLFOCUS||code==WM_CAPTURECHANGED||code==WM_CANCELMODE){ime.abandon();text_input.clear();send(event(WidgetInputKind::focus_lost));return false;}
        if(code==WM_MOUSELEAVE){
            tracking_mouse=false;
            set_pointer_hidden(false);
            send(event(WidgetInputKind::pointer_leave));
            return false;
        }
        if(code==WM_MOUSEMOVE||code==WM_LBUTTONDOWN||code==WM_RBUTTONDOWN||code==WM_MBUTTONDOWN||code==WM_XBUTTONDOWN||code==WM_LBUTTONDBLCLK||code==WM_RBUTTONDBLCLK||code==WM_MBUTTONDBLCLK||code==WM_XBUTTONDBLCLK||code==WM_LBUTTONUP||code==WM_RBUTTONUP||code==WM_MBUTTONUP||code==WM_XBUTTONUP){
            // Promoted pen messages are already delivered with pressure below.
            if((GetMessageExtraInfo()&0xffffff00)==0xff515700)return true;
            if(!tracking_mouse){
                TRACKMOUSEEVENT tracking{sizeof(TRACKMOUSEEVENT),TME_LEAVE,parent,0};
                tracking_mouse=TrackMouseEvent(&tracking)!=FALSE;
            }
            const bool doubled=code==WM_LBUTTONDBLCLK||code==WM_RBUTTONDBLCLK||code==WM_MBUTTONDBLCLK||code==WM_XBUTTONDBLCLK;
            const bool down=doubled||code==WM_LBUTTONDOWN||code==WM_RBUTTONDOWN||code==WM_MBUTTONDOWN||code==WM_XBUTTONDOWN;
            const bool up=code==WM_LBUTTONUP||code==WM_RBUTTONUP||code==WM_MBUTTONUP||code==WM_XBUTTONUP;
            auto input=event(down?WidgetInputKind::pointer_down:up?WidgetInputKind::pointer_up:WidgetInputKind::pointer_move);input.x=GET_X_LPARAM(l)/dpi;input.y=GET_Y_LPARAM(l)/dpi;
            if(down)input.native_click_count=doubled?2:1;
            input.buttons=((w&MK_LBUTTON)?1:0)|((w&MK_RBUTTON)?2:0)|((w&MK_MBUTTON)?4:0)|((w&MK_XBUTTON1)?8:0)|((w&MK_XBUTTON2)?16:0);
            if(down){SetFocus(parent);const bool already_captured=GetCapture()==parent;SetCapture(parent);if(!wake||!already_captured)owned_capture=true;}send(std::move(input));
            if(up&&owned_capture&&GetCapture()==parent){releasing_capture=true;ReleaseCapture();releasing_capture=false;owned_capture=false;}caret();return true;
        }
        if(code==WM_POINTERDOWN||code==WM_POINTERUPDATE||code==WM_POINTERUP){POINTER_PEN_INFO pen{};const auto id=GET_POINTERID_WPARAM(w);if(!GetPointerPenInfo(id,&pen))return false;POINT point=pen.pointerInfo.ptPixelLocation;ScreenToClient(parent,&point);auto input=event(code==WM_POINTERDOWN?WidgetInputKind::pointer_down:code==WM_POINTERUP?WidgetInputKind::pointer_up:WidgetInputKind::pointer_move);input.x=point.x/dpi;input.y=point.y/dpi;input.device=(pen.penFlags&PEN_FLAG_ERASER)?PointerDevice::eraser:PointerDevice::pen;input.device_id=id;input.pressure=(pen.penMask&PEN_MASK_PRESSURE)?std::clamp(pen.pressure/1024.,0.,1.):1;input.tilt_x=pen.tiltX;input.tilt_y=pen.tiltY;input.rotation=pen.rotation;input.buttons=(pen.pointerInfo.pointerFlags&POINTER_FLAG_FIRSTBUTTON)?1:0;send(std::move(input));return true;}
        if(code==WM_MOUSEWHEEL||code==WM_MOUSEHWHEEL){POINT p{GET_X_LPARAM(l),GET_Y_LPARAM(l)};ScreenToClient(parent,&p);auto input=event(WidgetInputKind::scroll);input.x=p.x/dpi;input.y=p.y/dpi;if(code==WM_MOUSEWHEEL)input.scroll_y=GET_WHEEL_DELTA_WPARAM(w)*48./WHEEL_DELTA;else input.scroll_x=GET_WHEEL_DELTA_WPARAM(w)*48./WHEEL_DELTA;send(std::move(input));return true;}
        if(code==WM_KEYDOWN||code==WM_SYSKEYDOWN||code==WM_KEYUP||code==WM_SYSKEYUP){
            auto input=event((code==WM_KEYUP||code==WM_SYSKEYUP)?WidgetInputKind::key_up:WidgetInputKind::key_down);
            input.key=key(w);
            // The previous-key-state bit identifies auto-repeat. WM_CHAR
            // remains responsible for entering characters into an editor.
            input.key_repeat=input.kind==WidgetInputKind::key_down && (l & (LPARAM{1} << 30)) != 0;
            input.numeric_keypad=(w>=VK_NUMPAD0&&w<=VK_DIVIDE)||w==VK_SEPARATOR;
            if(w>='0'&&w<='9')input.text=std::string(1,char(w));
            if(w>='A'&&w<='Z')input.text=std::string(1,char('a'+w-'A'));
            if(w==VK_OEM_PLUS)input.text="+";
            if(w==VK_OEM_MINUS)input.text="-";
            if(input.control&&input.kind==WidgetInputKind::key_down)if(auto field=editor()){
                if(w=='A')input.key=WidgetKey::select_all;
                else if(w=='V'){
                    // Clipboard rendering can reenter the window and move focus.
                    const auto owner=win32_text_owner(*field);
                    auto content=read_clipboard();
                    if(!content)return true;
                    auto current=editor();
                    if(!current||win32_text_owner(*current)!=owner)return true;
                    if(current->kind==WidgetKind::input_field)send({.kind=WidgetInputKind::text,.text=content->text});
                    else send({.kind=WidgetInputKind::text,.content=std::make_shared<const ClipboardContent>(std::move(*content))});
                    return true;
                }
                else if(w=='C'||w=='X'){if(field->kind!=WidgetKind::input_field){input.key=w=='C'?WidgetKey::copy:WidgetKey::cut;send(std::move(input));return true;}if(!field->password){const int count=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,field->text.data(),int(field->text.size()),nullptr,0);std::wstring wide(std::size_t(count),L'\0');MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,field->text.data(),int(field->text.size()),wide.data(),count);const auto r=field->text_selection;if(r.location<=wide.size()&&r.length<=wide.size()-r.location)(void)write_clipboard({.text=utf8(std::wstring_view(wide).substr(r.location,r.length))});}if(w=='C')return true;input.key=WidgetKey::cut;}
            }send(std::move(input));caret();return true;}
        if(code==WM_CHAR){
            Win32ImeHost host{callbacks};auto text=text_input.accept(char16_t(w),host.focus());
            if(text&&*text){send({.kind=WidgetInputKind::text,.text=std::move(**text)});caret();}return true;
        }
        if(code==WM_IME_STARTCOMPOSITION){text_input.clear();Win32ImeHost host{callbacks};(void)ime.start(host);return false;}
        if(code==WM_IME_COMPOSITION){
            text_input.clear();
            Win32ImeHost host{callbacks};
            if(!l){Win32ImeMessage cancel;cancel.cancel=true;ime_result(ime.apply(host,cancel));caret();return true;}
            HIMC context=ImmGetContext(parent);if(!context)return false;
            auto capture=[&] {
                struct Release final{HWND parent;HIMC context;~Release(){ImmReleaseContext(parent,context);}} release{parent,context};
                auto read=[context](std::uint32_t flag,void* output,std::uint32_t bytes)->std::int32_t{
                    return std::int32_t(ImmGetCompositionStringW(context,DWORD(flag),output,DWORD(bytes)));
                };
                return win32_ime_capture(read,std::uint32_t(l));
            };
            auto message=capture();
            if(message)ime_result(ime.apply(host,*message));caret();return true;
        }
        if(code==WM_IME_ENDCOMPOSITION){Win32ImeHost host{callbacks};ime_result(ime.end(host));return false;}
        return canvas->native_event(&message);
    }
};
NativeWidgetSurface::NativeWidgetSurface(void* p,WidgetSurfaceCallbacks callbacks):impl_(std::make_unique<Impl>(static_cast<HWND>(p),std::move(callbacks))){}
NativeWidgetSurface::NativeWidgetSurface(void* p,WidgetSurfaceCallbacks callbacks,std::shared_ptr<NativeCanvas> canvas,std::function<void()> wake)
    :impl_(std::make_unique<Impl>(static_cast<HWND>(p),std::move(callbacks),std::move(canvas),std::move(wake))){}
NativeWidgetSurface::~NativeWidgetSurface(){if(impl_)impl_->accessibility.retire();}
void NativeWidgetSurface::invalidate(){impl_->invalidate();}
void NativeWidgetSurface::accessibility_changed(){auto held=impl_;held->accessibility.structure_changed();}
void NativeWidgetSurface::accessibility_value_changed(std::string_view id){auto held=impl_;held->accessibility.value_changed(id);}
void NativeWidgetSurface::set_frame_paced(bool value){impl_->frame_paced=value;}
void NativeWidgetSurface::flush(){auto held=impl_;held->flush();}
Size NativeWidgetSurface::size()const{return impl_->size();}
double NativeWidgetSurface::backing_scale()const{return impl_->scale();}
std::string NativeWidgetSurface::resolve_font_family(std::string_view value)const{return FontDatabase::application()->resolve_family(value);}
GraphicsInfo NativeWidgetSurface::info(){return impl_->canvas->info();}
PixelBuffer NativeWidgetSurface::capture(){impl_->flush();return impl_->canvas->capture();}
bool NativeWidgetSurface::native_event(const void* value){auto held=impl_;try{return held->process(*static_cast<const MSG*>(value));}catch(...){if(held->callbacks.failure)held->callbacks.failure(std::current_exception());return true;}}
void NativeWidgetSurface::set_native_pointer_hidden(bool hidden){impl_->set_pointer_hidden(hidden);}
std::optional<std::intptr_t> NativeWidgetSurface::native_result(const void* value){
    auto held=impl_;const auto& message=*static_cast<const MSG*>(value);
    if(message.message==WM_SETCURSOR&&LOWORD(message.lParam)==HTCLIENT&&held->native_pointer_hidden){
        SetCursor(nullptr);
        return TRUE;
    }
    return held->accessibility.result(value);
}
}
