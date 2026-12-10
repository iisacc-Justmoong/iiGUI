#include <iiGUI/WaylandConnection.h>
#include <iiGUI/WaylandPolicy.h>
#include "DisplayPixelsPolicy.h"
#include "DesktopFunctionKeys.h"
#include <iiGUI/DesktopCommon.h>
#include <iiGUI/PipeWrite.h>
#include "WaylandPoll.h"
#include "WaylandConnectionRegistry.h"
#include "WaylandTouch.h"
#include "WaylandFileDrop.h"
#include "WaylandColorOutput.h"
#include "color-management-v1-client-protocol.h"
#include "ClipboardMimeMap.h"
#include "WindowChromeGeometry.h"
#include "xdg-shell-client-protocol.h"
#include "text-input-unstable-v3-client-protocol.h"
#include "fractional-scale-v1-client-protocol.h"
#include "viewporter-client-protocol.h"
#include <wayland-client.h>
#include <wayland-cursor.h>
#include <xkbcommon/xkbcommon.h>
#include <sys/mman.h>
#include <poll.h>
#include <unistd.h>
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstring>
#include <limits>
#include <map>
#include <set>
#include <thread>
#include <utility>

namespace ii::gui::detail {
namespace {
thread_local WaylandConnectionRegistry<WaylandConnection> connections;
WidgetKey key(xkb_keysym_t value){switch(value){case XKB_KEY_Tab:case XKB_KEY_ISO_Left_Tab:return WidgetKey::tab;case XKB_KEY_Return:case XKB_KEY_KP_Enter:return WidgetKey::enter;case XKB_KEY_Escape:return WidgetKey::escape;case XKB_KEY_space:return WidgetKey::space;case XKB_KEY_Left:return WidgetKey::left;case XKB_KEY_Right:return WidgetKey::right;case XKB_KEY_Up:return WidgetKey::up;case XKB_KEY_Down:return WidgetKey::down;case XKB_KEY_Home:return WidgetKey::home;case XKB_KEY_End:return WidgetKey::end;case XKB_KEY_BackSpace:return WidgetKey::backspace;case XKB_KEY_Delete:return WidgetKey::delete_forward;case XKB_KEY_Page_Up:return WidgetKey::page_up;case XKB_KEY_Page_Down:return WidgetKey::page_down;default:return WidgetKey::character;}}
void nonblocking(int fd){const auto flags=fcntl(fd,F_GETFL);if(flags<0||fcntl(fd,F_SETFL,flags|O_NONBLOCK)<0)throw std::runtime_error("Cannot make Wayland transfer nonblocking");}
std::uint32_t resize_edge(WindowResizeEdge edge){
    switch(edge){
    case WindowResizeEdge::top_left:return XDG_TOPLEVEL_RESIZE_EDGE_TOP_LEFT;
    case WindowResizeEdge::top:return XDG_TOPLEVEL_RESIZE_EDGE_TOP;
    case WindowResizeEdge::top_right:return XDG_TOPLEVEL_RESIZE_EDGE_TOP_RIGHT;
    case WindowResizeEdge::right:return XDG_TOPLEVEL_RESIZE_EDGE_RIGHT;
    case WindowResizeEdge::bottom_right:return XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM_RIGHT;
    case WindowResizeEdge::bottom:return XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM;
    case WindowResizeEdge::bottom_left:return XDG_TOPLEVEL_RESIZE_EDGE_BOTTOM_LEFT;
    case WindowResizeEdge::left:return XDG_TOPLEVEL_RESIZE_EDGE_LEFT;
    case WindowResizeEdge::none:return XDG_TOPLEVEL_RESIZE_EDGE_NONE;
    }
    return XDG_TOPLEVEL_RESIZE_EDGE_NONE;
}
}
struct WaylandConnection::Impl final : WaylandWaitSource {
    WaylandConnection* connection=nullptr;
    wl_display* display=nullptr;wl_registry* registry=nullptr;wl_compositor* compositor=nullptr;
    xdg_wm_base* shell=nullptr;wl_surface* surface=nullptr;xdg_surface* role=nullptr;xdg_toplevel* top=nullptr;
    wl_seat* seat=nullptr;wl_pointer* pointer=nullptr;wl_keyboard* keyboard=nullptr;wl_touch* touch=nullptr;
    WaylandTouchState touches;
    zwp_text_input_manager_v3* text_manager=nullptr;zwp_text_input_v3* text_input=nullptr;
    wp_fractional_scale_manager_v1* fractional_manager=nullptr;wp_fractional_scale_v1* fractional_surface=nullptr;
    wp_viewporter* viewporter=nullptr;wp_viewport* viewport=nullptr;
    wp_color_manager_v1* color_manager=nullptr;std::uint32_t color_manager_global=0;
    std::size_t color_budget=0;
    std::uint32_t fractional_global=0,viewporter_global=0;
    WaylandScaleState display_scale;
    std::uint32_t text_manager_global=0,text_serial=0;
    std::uint64_t text_epoch=0,text_claim=0;
    std::vector<std::uint64_t> text_claims;
    bool text_entered=false,text_enabled=false;
    WaylandImeCapture text_pending;
    wl_shm* shm=nullptr;wl_cursor_theme* cursor_theme=nullptr;wl_surface* cursor_surface=nullptr;
    int cursor_scale=0;std::uint32_t pointer_serial=0;
    bool native_pointer_hidden=false;
    wl_data_device_manager* manager=nullptr;wl_data_device* device=nullptr;wl_callback* frame=nullptr;
    xkb_context* xkb=nullptr;xkb_keymap* keymap=nullptr;xkb_state* keys=nullptr;
    struct Output {Impl* owner;wl_output* native;int scale=1;int width=0,height=0,transform=0;
        int physical_width=0,physical_height=0;
        int pending_width=0,pending_height=0,pending_transform=0,pending_physical_width=0,pending_physical_height=0;
        std::unique_ptr<WaylandColorOutput> color;std::size_t color_budget=0;};
    std::map<std::uint32_t,std::unique_ptr<Output>> outputs;std::set<wl_output*> entered;
    struct Offer {wl_data_offer* native=nullptr;std::set<std::string> types;std::uint32_t action=0;~Offer(){if(native)wl_data_offer_destroy(native);}};
    std::map<wl_data_offer*,std::unique_ptr<Offer>> offers;Offer* selected=nullptr;Offer* dragging=nullptr;
    // Keep the offer alive until the asynchronous URI-list pipe reaches EOF.
    struct DropReceive final {
        int fd=-1;wl_data_offer* offer=nullptr;double x=0,y=0;std::string bytes;
        runtime::Clock::time_point expires=runtime::Clock::now()+std::chrono::seconds(2);
    };
    std::optional<DropReceive> drop_receive;
    struct Source {Impl* owner;wl_data_source* native=nullptr;std::map<std::string,std::shared_ptr<const std::string>,std::less<>> formats;~Source(){if(native)wl_data_source_destroy(native);}};
    std::vector<std::unique_ptr<Source>> sources;
    struct Send {int fd;std::shared_ptr<const std::string> bytes;std::size_t offset=0;runtime::Clock::time_point expires=runtime::Clock::now()+std::chrono::seconds(2);};
    std::vector<Send> sends;
    WaylandCallbacks callbacks;Size extent{640,420};double scale=1;std::uint32_t serial=0;
    double x=0,y=0;unsigned buttons=0;bool configured=false,fullscreen=false,maximized=false,custom_chrome=false,active=false,commit_pending=false;std::optional<bool> requested_maximize;std::optional<std::string> failure;
    int repeat_rate=0,repeat_delay=0;std::optional<std::uint32_t> repeat_key;runtime::Clock::time_point repeat_at;
    const std::thread::id owner=std::this_thread::get_id();
    void require()const{if(owner!=std::this_thread::get_id())throw std::logic_error("Wayland access requires its owner thread");}
    template<class F>void guard(F&& work)noexcept{try{work();}catch(const std::exception& e){failure=e.what();}catch(...){failure="Wayland callback failed";}}
    ~Impl(){
        cancel_frame();for(const auto& send:sends)::close(send.fd);if(drop_receive)::close(drop_receive->fd);sources.clear();offers.clear();
        if(text_input)zwp_text_input_v3_destroy(text_input);if(text_manager)zwp_text_input_manager_v3_destroy(text_manager);
        if(device)wl_data_device_release(device);if(manager)wl_data_device_manager_destroy(manager);
        if(pointer)wl_pointer_release(pointer);if(keyboard)wl_keyboard_release(keyboard);if(touch)wl_touch_release(touch);if(seat)wl_seat_release(seat);
        if(cursor_surface)wl_surface_destroy(cursor_surface);if(cursor_theme)wl_cursor_theme_destroy(cursor_theme);if(shm)wl_shm_destroy(shm);
        if(keys)xkb_state_unref(keys);if(keymap)xkb_keymap_unref(keymap);if(xkb)xkb_context_unref(xkb);
        if(fractional_surface)wp_fractional_scale_v1_destroy(fractional_surface);if(viewport)wp_viewport_destroy(viewport);
        if(fractional_manager)wp_fractional_scale_manager_v1_destroy(fractional_manager);if(viewporter)wp_viewporter_destroy(viewporter);
        if(top)xdg_toplevel_destroy(top);if(role)xdg_surface_destroy(role);if(surface)wl_surface_destroy(surface);
        for(auto& [id,out]:outputs){out->color.reset();wl_output_destroy(out->native);}
        if(color_manager)wp_color_manager_v1_destroy(color_manager);
        if(shell)xdg_wm_base_destroy(shell);if(compositor)wl_compositor_destroy(compositor);if(registry)wl_registry_destroy(registry);
        if(display)wl_display_disconnect(display);
    }
    void emit(WidgetInput value){if(callbacks.input)callbacks.input(std::move(value));}
    WidgetInput input(WidgetInputKind kind,double time=0){WidgetInput value{.kind=kind};value.x=x;value.y=y;value.buttons=buttons;value.timestamp=time/1000.;value.device=PointerDevice::mouse;
        if(keys){value.shift=xkb_state_mod_name_is_active(keys,XKB_MOD_NAME_SHIFT,XKB_STATE_MODS_EFFECTIVE)>0;value.control=xkb_state_mod_name_is_active(keys,XKB_MOD_NAME_CTRL,XKB_STATE_MODS_EFFECTIVE)>0;value.alt=xkb_state_mod_name_is_active(keys,XKB_MOD_NAME_ALT,XKB_STATE_MODS_EFFECTIVE)>0;value.meta=xkb_state_mod_name_is_active(keys,XKB_MOD_NAME_LOGO,XKB_STATE_MODS_EFFECTIVE)>0;}return value;}
    void emit_touch(std::optional<WidgetInput> value){if(!value)return;const auto modifiers=input(value->kind);
        value->shift=modifiers.shift;value->control=modifiers.control;value->alt=modifiers.alt;value->meta=modifiers.meta;emit(std::move(*value));}
    // Compositor events describe physical presses. Locally generated repeats
    // carry the same logical text and a separate repeat flag.
    void key_event(std::uint32_t code,bool down,double time,bool repeating=false){
        if(!keys)return;const auto symbol=xkb_state_key_get_one_sym(keys,code+8);
        auto value=input(down?WidgetInputKind::key_down:WidgetInputKind::key_up,time);value.key=key(symbol);
        value.key_repeat=repeating;
        value.numeric_keypad=symbol>=XKB_KEY_KP_Space&&symbol<=XKB_KEY_KP_Equal;
        char name[64]{};const auto name_count=xkb_keysym_to_utf8(symbol,name,sizeof(name));
        if(const auto function=xkb_function_key(symbol))value.text=*function;
        else if(name_count>1&&name_count<=int(sizeof(name))&&static_cast<unsigned char>(name[0])>=32)value.text.assign(name,std::size_t(name_count-1));
        std::string text;
        if(down&&!value.control&&!value.alt&&!value.meta&&value.key!=WidgetKey::space){
            const auto count=xkb_state_key_get_utf8(keys,code+8,nullptr,0);
            if(count>0&&count<=64){text.resize(std::size_t(count)+1);xkb_state_key_get_utf8(keys,code+8,text.data(),text.size());text.resize(count);if(static_cast<unsigned char>(text.front())<32)text.clear();}
        }
        emit(std::move(value));if(!text.empty())emit({.kind=WidgetInputKind::text,.text=std::move(text)});
    }
    void cursor(){
        if(!pointer||!pointer_serial)return;
        if(native_pointer_hidden){
            wl_pointer_set_cursor(pointer,pointer_serial,nullptr,0,0);
            return;
        }
        if(!compositor||!shm)return;
        const int density=display_scale.cursor_scale();
        if(!cursor_theme||cursor_scale!=density){if(cursor_theme)wl_cursor_theme_destroy(cursor_theme);cursor_theme=wl_cursor_theme_load(nullptr,24*density,shm);cursor_scale=density;}
        if(!cursor_theme)return;auto* cursor=wl_cursor_theme_get_cursor(cursor_theme,"left_ptr");if(!cursor||!cursor->image_count)return;
        auto* image=cursor->images[0];auto* buffer=wl_cursor_image_get_buffer(image);if(!buffer)return;
        if(!cursor_surface)cursor_surface=wl_compositor_create_surface(compositor);
        wl_surface_set_buffer_scale(cursor_surface,density);wl_pointer_set_cursor(pointer,pointer_serial,cursor_surface,int(image->hotspot_x/density),int(image->hotspot_y/density));
        wl_surface_attach(cursor_surface,buffer,0,0);wl_surface_damage(cursor_surface,0,0,INT32_MAX,INT32_MAX);wl_surface_commit(cursor_surface);
    }
    void viewport_size(){
        if(viewport&&display_scale.fractional())
            wp_viewport_set_destination(viewport,std::max(1,int(std::lround(extent.width))),std::max(1,int(std::lround(extent.height))));
    }
    void apply_scale(bool changed){
        if(!changed)return;
        scale=display_scale.scale();
        if(surface)wl_surface_set_buffer_scale(surface,display_scale.buffer_scale());
        if(viewport){if(display_scale.fractional())viewport_size();else wp_viewport_set_destination(viewport,-1,-1);}
        cursor();
        if(configured){
            const bool scheduled=callbacks.configure&&callbacks.configure(extent,scale);
            // A pending renderer commit also applies the viewport and buffer
            // scale; otherwise commit the unchanged buffer after this batch.
            commit_pending=!scheduled;
        }
    }
    void update_scale(){int next=1;for(const auto& [id,out]:outputs)if(entered.contains(out->native))next=std::max(next,out->scale);apply_scale(display_scale.output(next));}
    void profile_changed(){if(callbacks.display_profile_changed)callbacks.display_profile_changed();}
    void setup_color(Output& out,std::size_t maximum){
        if(!color_manager || !maximum || (out.color && out.color_budget>=maximum))return;
        out.color.reset();out.color_budget=maximum;
        out.color=std::make_unique<WaylandColorOutput>(color_manager,out.native,maximum,[this,&out]{
            if(entered.contains(out.native))profile_changed();
        });
    }
    void setup_fractional(){
        if(!surface||!fractional_manager||!viewporter||fractional_surface||viewport)return;
        viewport=wp_viewporter_get_viewport(viewporter,surface);
        if(!viewport)throw std::runtime_error("Cannot create Wayland viewport");
        fractional_surface=wp_fractional_scale_manager_v1_get_fractional_scale(fractional_manager,surface);
        if(!fractional_surface)throw std::runtime_error("Cannot create Wayland fractional scale");
        static const wp_fractional_scale_v1_listener listener{+[](void* raw,wp_fractional_scale_v1*,std::uint32_t value){
            auto& self=*static_cast<Impl*>(raw);self.guard([&]{self.apply_scale(self.display_scale.preferred(value));});}};
        wp_fractional_scale_v1_add_listener(fractional_surface,&listener,this);
    }
    void remove_fractional(){
        if(fractional_surface){wp_fractional_scale_v1_destroy(fractional_surface);fractional_surface=nullptr;}
        if(viewport){wp_viewport_destroy(viewport);viewport=nullptr;}
        apply_scale(display_scale.clear_preferred());
    }
    void cancel_frame(){if(frame){wl_callback_destroy(frame);frame=nullptr;}}
    void request_frame(){if(frame||!surface||!configured)return;frame=wl_surface_frame(surface);static const wl_callback_listener listener{+[](void* raw,wl_callback* callback,std::uint32_t){auto& self=*static_cast<Impl*>(raw);wl_callback_destroy(callback);self.frame=nullptr;self.guard([&]{if(self.callbacks.frame)self.callbacks.frame();});}};wl_callback_add_listener(frame,&listener,this);wl_surface_commit(surface);}
    void bind_seat(){if(!seat)return;
        static const wl_seat_listener listener{.capabilities=+[](void* raw,wl_seat* seat,std::uint32_t capabilities){auto& self=*static_cast<Impl*>(raw);self.guard([&]{
            if((capabilities&WL_SEAT_CAPABILITY_POINTER)&&!self.pointer){self.pointer=wl_seat_get_pointer(seat);wl_pointer_add_listener(self.pointer,&pointer_listener,&self);}
            if(!(capabilities&WL_SEAT_CAPABILITY_POINTER)&&self.pointer){wl_pointer_release(self.pointer);self.pointer=nullptr;self.buttons=0;}
            if((capabilities&WL_SEAT_CAPABILITY_KEYBOARD)&&!self.keyboard){self.keyboard=wl_seat_get_keyboard(seat);wl_keyboard_add_listener(self.keyboard,&keyboard_listener,&self);}
            if(!(capabilities&WL_SEAT_CAPABILITY_KEYBOARD)&&self.keyboard){wl_keyboard_release(self.keyboard);self.keyboard=nullptr;self.repeat_key.reset();self.emit(self.input(WidgetInputKind::focus_lost));}
            if((capabilities&WL_SEAT_CAPABILITY_TOUCH)&&!self.touch){self.touch=wl_seat_get_touch(seat);wl_touch_add_listener(self.touch,&touch_listener,&self);}
            if(!(capabilities&WL_SEAT_CAPABILITY_TOUCH)&&self.touch){self.emit_touch(self.touches.cancel());wl_touch_release(self.touch);self.touch=nullptr;}
        });},.name=+[](void*,wl_seat*,const char*){}};
        wl_seat_add_listener(seat,&listener,this);
    }
    static const wl_pointer_listener pointer_listener;
    static const wl_keyboard_listener keyboard_listener;
    static const wl_touch_listener touch_listener;
    static const wl_data_device_listener device_listener;
    static const zwp_text_input_v3_listener text_listener;
    void bind_data(){if(!device&&manager&&seat){device=wl_data_device_manager_get_data_device(manager,seat);wl_data_device_add_listener(device,&device_listener,this);}}
    void bind_text(){if(!text_input&&text_manager&&seat){text_input=zwp_text_input_manager_v3_get_text_input(text_manager,seat);if(!text_input)throw std::runtime_error("Cannot create Wayland text input");zwp_text_input_v3_add_listener(text_input,&text_listener,this);}}
    void text_leave(){
        if(text_entered&&callbacks.ime)callbacks.ime({.kind=WaylandImeEventKind::leave,.epoch=text_epoch});
        text_entered=false;text_enabled=false;text_pending.reset();
        if(text_epoch==std::numeric_limits<std::uint64_t>::max())throw std::overflow_error("Wayland text focus generation exhausted");++text_epoch;
    }
    void open(const HostOptions& options,WaylandCallbacks value){
        require();if(options.title.size()>8192)throw std::invalid_argument("Wayland title exceeds protocol budget");callbacks=std::move(value);custom_chrome=options.chrome==WindowChrome::custom;extent=wayland_surface_size(options.size);display=wl_display_connect(nullptr);if(!display)throw std::runtime_error("Cannot connect to WAYLAND_DISPLAY");
        xkb=xkb_context_new(XKB_CONTEXT_NO_FLAGS);if(!xkb)throw std::runtime_error("Cannot create xkbcommon context");registry=wl_display_get_registry(display);
        static const wl_registry_listener globals{+[](void* raw,wl_registry* registry,std::uint32_t id,const char* interface,std::uint32_t version){auto& self=*static_cast<Impl*>(raw);self.guard([&]{
            if(!std::strcmp(interface,wl_compositor_interface.name)&&version>=3)self.compositor=static_cast<wl_compositor*>(wl_registry_bind(registry,id,&wl_compositor_interface,std::min(version,4u)));
            else if(!std::strcmp(interface,xdg_wm_base_interface.name)){self.shell=static_cast<xdg_wm_base*>(wl_registry_bind(registry,id,&xdg_wm_base_interface,std::min(version,3u)));static const xdg_wm_base_listener ping{+[](void*,xdg_wm_base* shell,std::uint32_t serial){xdg_wm_base_pong(shell,serial);}};xdg_wm_base_add_listener(self.shell,&ping,&self);}
            else if(!std::strcmp(interface,wl_seat_interface.name)&&!self.seat&&version>=5){self.seat=static_cast<wl_seat*>(wl_registry_bind(registry,id,&wl_seat_interface,std::min(version,7u)));self.bind_seat();self.bind_data();self.bind_text();}
            else if(!std::strcmp(interface,wl_data_device_manager_interface.name)&&version>=3){self.manager=static_cast<wl_data_device_manager*>(wl_registry_bind(registry,id,&wl_data_device_manager_interface,3));self.bind_data();}
            else if(!std::strcmp(interface,wp_fractional_scale_manager_v1_interface.name)&&!self.fractional_manager&&version>=1){self.fractional_manager=static_cast<wp_fractional_scale_manager_v1*>(wl_registry_bind(registry,id,&wp_fractional_scale_manager_v1_interface,1));self.fractional_global=id;self.setup_fractional();}
            else if(!std::strcmp(interface,wp_viewporter_interface.name)&&!self.viewporter&&version>=1){self.viewporter=static_cast<wp_viewporter*>(wl_registry_bind(registry,id,&wp_viewporter_interface,1));self.viewporter_global=id;self.setup_fractional();}
            else if(!std::strcmp(interface,wp_color_manager_v1_interface.name)&&!self.color_manager&&version>=1){
                self.color_manager=static_cast<wp_color_manager_v1*>(wl_registry_bind(registry,id,&wp_color_manager_v1_interface,1));self.color_manager_global=id;
                static const wp_color_manager_v1_listener listener{
                    .supported_intent=+[](void*,wp_color_manager_v1*,std::uint32_t){},
                    .supported_feature=+[](void*,wp_color_manager_v1*,std::uint32_t){},
                    .supported_tf_named=+[](void*,wp_color_manager_v1*,std::uint32_t){},
                    .supported_primaries_named=+[](void*,wp_color_manager_v1*,std::uint32_t){},
                    .done=+[](void*,wp_color_manager_v1*){}};
                wp_color_manager_v1_add_listener(self.color_manager,&listener,&self);
                for(auto& [key,out]:self.outputs){(void)key;self.setup_color(*out,self.color_budget);}
            }
            else if(!std::strcmp(interface,zwp_text_input_manager_v3_interface.name)&&!self.text_manager&&version>=1){self.text_manager=static_cast<zwp_text_input_manager_v3*>(wl_registry_bind(registry,id,&zwp_text_input_manager_v3_interface,1));self.text_manager_global=id;self.bind_text();}
            else if(!std::strcmp(interface,wl_shm_interface.name)){self.shm=static_cast<wl_shm*>(wl_registry_bind(registry,id,&wl_shm_interface,1));static const wl_shm_listener listener{+[](void*,wl_shm*,std::uint32_t){}};wl_shm_add_listener(self.shm,&listener,&self);}
            else if(!std::strcmp(interface,wl_output_interface.name)&&version>=2){auto output=std::make_unique<Output>(Output{&self,static_cast<wl_output*>(wl_registry_bind(registry,id,&wl_output_interface,2))});static const wl_output_listener listener{
                .geometry=+[](void* raw,wl_output*,int,int,int width_mm,int height_mm,int,const char*,const char*,int transform){auto& out=*static_cast<Output*>(raw);out.pending_transform=transform;out.pending_physical_width=width_mm;out.pending_physical_height=height_mm;},
                .mode=+[](void* raw,wl_output*,std::uint32_t flags,int width,int height,int){if(flags&WL_OUTPUT_MODE_CURRENT){auto& out=*static_cast<Output*>(raw);out.pending_width=width;out.pending_height=height;}},
                .done=+[](void* raw,wl_output*){auto& out=*static_cast<Output*>(raw);out.owner->guard([&]{out.width=out.pending_width;out.height=out.pending_height;out.transform=out.pending_transform;out.physical_width=out.pending_physical_width;out.physical_height=out.pending_physical_height;out.owner->update_scale();});},
                .scale=+[](void* raw,wl_output*,int scale){auto& out=*static_cast<Output*>(raw);out.owner->guard([&]{out.scale=wayland_buffer_scale(scale);});}};wl_output_add_listener(output->native,&listener,output.get());self.setup_color(*output,self.color_budget);self.outputs.emplace(id,std::move(output));}
        });},+[](void* raw,wl_registry*,std::uint32_t id){auto& self=*static_cast<Impl*>(raw);self.guard([&]{
            if(id==self.fractional_global&&self.fractional_manager){self.remove_fractional();wp_fractional_scale_manager_v1_destroy(self.fractional_manager);self.fractional_manager=nullptr;self.fractional_global=0;}
            if(id==self.viewporter_global&&self.viewporter){self.remove_fractional();wp_viewporter_destroy(self.viewporter);self.viewporter=nullptr;self.viewporter_global=0;}
            if(id==self.color_manager_global&&self.color_manager){for(auto& [key,out]:self.outputs){(void)key;out->color.reset();out->color_budget=0;}wp_color_manager_v1_destroy(self.color_manager);self.color_manager=nullptr;self.color_manager_global=0;self.profile_changed();}
            if(id==self.text_manager_global&&self.text_manager){self.text_leave();if(self.text_input)zwp_text_input_v3_destroy(self.text_input);self.text_input=nullptr;zwp_text_input_manager_v3_destroy(self.text_manager);self.text_manager=nullptr;self.text_manager_global=0;self.text_serial=0;}
            if(auto found=self.outputs.find(id);found!=self.outputs.end()){self.entered.erase(found->second->native);found->second->color.reset();wl_output_destroy(found->second->native);self.outputs.erase(found);self.update_scale();self.profile_changed();}
        });}};
        wl_registry_add_listener(registry,&globals,this);
        if(wl_display_roundtrip(display)<0)throw std::runtime_error("Wayland registry negotiation failed");
        if(!compositor||!shell)throw std::runtime_error("Wayland compositor requires wl_compositor and xdg_wm_base");
        surface=wl_compositor_create_surface(compositor);static const wl_surface_listener surface_listener{.enter=+[](void* raw,wl_surface*,wl_output* output){auto& self=*static_cast<Impl*>(raw);self.entered.insert(output);self.guard([&]{self.update_scale();self.profile_changed();});},.leave=+[](void* raw,wl_surface*,wl_output* output){auto& self=*static_cast<Impl*>(raw);self.entered.erase(output);self.guard([&]{self.update_scale();self.profile_changed();});}};
        wl_surface_add_listener(surface,&surface_listener,this);setup_fractional();role=xdg_wm_base_get_xdg_surface(shell,surface);top=xdg_surface_get_toplevel(role);
        static const xdg_surface_listener configure{+[](void* raw,xdg_surface* role,std::uint32_t serial){auto& self=*static_cast<Impl*>(raw);xdg_surface_ack_configure(role,serial);self.configured=true;self.guard([&]{self.viewport_size();if(self.active)(void)connections.select(self.connection);if(self.callbacks.activity)self.callbacks.activity(self.active);const bool scheduled=self.callbacks.configure&&self.callbacks.configure(self.extent,self.scale);self.commit_pending=!scheduled;});}};xdg_surface_add_listener(role,&configure,this);
        static const xdg_toplevel_listener top_listener{.configure=+[](void* raw,xdg_toplevel*,int width,int height,wl_array* states){auto& self=*static_cast<Impl*>(raw);self.guard([&]{self.extent=wayland_configure_size(self.extent,width,height);self.fullscreen=false;self.maximized=false;self.active=false;if(states->size%sizeof(std::uint32_t)||states->size>4096)throw std::runtime_error("Invalid xdg toplevel state list");const auto* values=static_cast<const std::uint32_t*>(states->data);for(std::size_t i=0;i<states->size/sizeof(std::uint32_t);++i){if(values[i]==XDG_TOPLEVEL_STATE_FULLSCREEN)self.fullscreen=true;if(values[i]==XDG_TOPLEVEL_STATE_MAXIMIZED)self.maximized=true;if(values[i]==XDG_TOPLEVEL_STATE_ACTIVATED)self.active=true;}if(self.requested_maximize&&*self.requested_maximize==self.maximized)self.requested_maximize.reset();});},.close=+[](void* raw,xdg_toplevel*){auto& self=*static_cast<Impl*>(raw);self.guard([&]{if(self.callbacks.close)self.callbacks.close();});},.configure_bounds=+[](void*,xdg_toplevel*,int,int){},.wm_capabilities=+[](void*,xdg_toplevel*,wl_array*){}};
        xdg_toplevel_add_listener(top,&top_listener,this);xdg_toplevel_set_title(top,options.title.c_str());xdg_toplevel_set_app_id(top,"com.iisacc.iiGUI");xdg_toplevel_set_min_size(top,int(options.minimum_size.width),int(options.minimum_size.height));wl_surface_commit(surface);dispatch();
    }
    // Retire a data offer only when neither clipboard nor a drag owns it.
    void release_offer(wl_data_offer* value){
        if(!value||(selected&&selected->native==value)||(dragging&&dragging->native==value)||
           (drop_receive&&drop_receive->offer==value))return;
        offers.erase(value);
    }
    void cancel_drop(){
        if(!drop_receive)return;
        const auto offer=drop_receive->offer;::close(drop_receive->fd);drop_receive.reset();release_offer(offer);
    }
    void expire_transfers(){const auto now=runtime::Clock::now();
        for(auto it=sends.begin();it!=sends.end();){
            if(now>=it->expires){::close(it->fd);it=sends.erase(it);}else ++it;
        }
        if(drop_receive&&now>=drop_receive->expires)cancel_drop();
    }
    int descriptor() const override { require(); if(!display)throw std::logic_error("Wayland connection is not open");return wl_display_get_fd(display); }
    void dispatch() override {require();if(wl_display_dispatch_pending(display)<0)throw std::runtime_error("Wayland dispatch failed");
        // Defer no-redraw commits until all pending xdg configure events have
        // been acknowledged; never commit halfway through a protocol batch.
        if(std::exchange(commit_pending,false)&&configured&&surface)wl_surface_commit(surface);
        expire_transfers();if(repeat_key&&runtime::Clock::now()>=repeat_at){key_event(*repeat_key,true,0,true);repeat_at=runtime::Clock::now()+std::chrono::milliseconds(std::max(1,1000/repeat_rate));}if(failure)throw std::runtime_error(*failure);}
    void prepare() override { require();while(wl_display_prepare_read(display)!=0)dispatch(); }
    bool flush() override {
        require();
        for (;;) {
            if(wl_display_flush(display)>=0)return false;
            if(errno==EINTR)continue;
            if(errno==EAGAIN)return true;
            throw std::runtime_error("Wayland connection flush failed");
        }
    }
    int limit_timeout(int timeout) const override {
        if(repeat_key){const auto repeat=deadline_timeout(repeat_at);timeout=timeout<0?repeat:std::min(timeout,repeat);}
        const auto now=runtime::Clock::now();
        for(const auto& send:sends)timeout=limit_wayland_deadline(timeout,now,send.expires);
        if(drop_receive)timeout=limit_wayland_deadline(timeout,now,drop_receive->expires);
        return timeout;
    }
    void append_writable(std::vector<WaylandWaitFd>& fds) const override {
        for(const auto& send:sends)fds.push_back({.fd=send.fd,.write=true});
    }
    void append_readable(std::vector<WaylandWaitFd>& fds) const override {
        if(drop_receive)fds.push_back({.fd=drop_receive->fd,.read=true});
    }
    void writable(int fd,bool error) override {
        const auto it=std::find_if(sends.begin(),sends.end(),[fd](const Send& value){return value.fd==fd;});
        if(it==sends.end())return;
        bool finished=error||runtime::Clock::now()>=it->expires;
        if(!finished){
            const auto count=pipe_write(it->fd,it->bytes->data()+it->offset,it->bytes->size()-it->offset);
            if(count>0){it->offset+=std::size_t(count);it->expires=runtime::Clock::now()+std::chrono::seconds(2);}
            else if(count<0&&errno!=EINTR&&errno!=EAGAIN)finished=true;
            finished=finished||it->offset==it->bytes->size();
        }
        if(finished){::close(it->fd);sends.erase(it);}
    }
    // Read every available byte before treating a pipe hangup as end of input.
    // No partial list is emitted on timeout, invalid data, or transfer failure.
    void readable(int fd,bool error) override {
        if(!drop_receive||drop_receive->fd!=fd)return;
        char buffer[16384];
        for(;;){
            const auto count=::read(fd,buffer,sizeof(buffer));
            if(count>0){
                constexpr std::size_t maximum=8*1024*1024;
                if(std::size_t(count)>maximum-drop_receive->bytes.size()){cancel_drop();return;}
                drop_receive->bytes.append(buffer,std::size_t(count));
                drop_receive->expires=runtime::Clock::now()+std::chrono::seconds(2);
                continue;
            }
            if(count==0){
                auto completed=std::move(*drop_receive);::close(completed.fd);drop_receive.reset();
                const auto paths=wayland_file_uris(completed.bytes);
                ClipboardContent content;if(paths)content.files=*paths;
                const bool accepted=paths&&!content.files.empty()&&valid_clipboard(content);
                // A COPY action was negotiated before receiving, even when
                // the application rejects malformed or empty content.
                wl_data_offer_finish(completed.offer);
                release_offer(completed.offer);
                if(accepted){WidgetInput input{.kind=WidgetInputKind::drop,.x=completed.x,.y=completed.y};
                    input.content=std::make_shared<ClipboardContent>(std::move(content));emit(std::move(input));}
                return;
            }
            if(errno==EINTR)continue;
            if(errno==EAGAIN&&!error)return;
            cancel_drop();return;
        }
    }
    void read_events() override { if(wl_display_read_events(display)<0)throw std::runtime_error("Wayland read failed"); }
    void cancel() noexcept override { wl_display_cancel_read(display); }
    void wait(int wake,int timeout){
        WaylandWaitSource* source=this;
        wait_wayland(std::span<WaylandWaitSource* const>(&source,1),wake,timeout,
                     [wake](auto descriptors,int limit){return native_wayland_poll(descriptors,limit,wake);});
    }
};
const zwp_text_input_v3_listener WaylandConnection::Impl::text_listener{
    .enter=+[](void* raw,zwp_text_input_v3*,wl_surface* surface){auto& self=*static_cast<Impl*>(raw);self.guard([&]{
        if(surface!=self.surface)return;if(self.text_epoch==std::numeric_limits<std::uint64_t>::max())throw std::overflow_error("Wayland text focus generation exhausted");
        ++self.text_epoch;self.text_entered=true;self.text_enabled=false;self.text_pending.reset();
        if(self.callbacks.ime)self.callbacks.ime({.kind=WaylandImeEventKind::enter,.epoch=self.text_epoch});});},
    .leave=+[](void* raw,zwp_text_input_v3*,wl_surface* surface){auto& self=*static_cast<Impl*>(raw);self.guard([&]{if(surface==self.surface)self.text_leave();});},
    .preedit_string=+[](void* raw,zwp_text_input_v3*,const char* text,std::int32_t begin,std::int32_t end){auto& self=*static_cast<Impl*>(raw);self.guard([&]{if(auto result=self.text_pending.preedit(text,begin,end);!result)throw std::runtime_error(result.error().message);});},
    .commit_string=+[](void* raw,zwp_text_input_v3*,const char* text){auto& self=*static_cast<Impl*>(raw);self.guard([&]{if(auto result=self.text_pending.commit(text);!result)throw std::runtime_error(result.error().message);});},
    .delete_surrounding_text=+[](void* raw,zwp_text_input_v3*,std::uint32_t before,std::uint32_t after){auto& self=*static_cast<Impl*>(raw);self.text_pending.erase(before,after);},
    .done=+[](void* raw,zwp_text_input_v3*,std::uint32_t serial){auto& self=*static_cast<Impl*>(raw);self.guard([&]{auto batch=self.text_pending.done();
        if(self.text_entered&&self.callbacks.ime)self.callbacks.ime({.kind=WaylandImeEventKind::done,.epoch=self.text_epoch,.serial=serial,.batch=std::move(batch)});});}
};
const wl_pointer_listener WaylandConnection::Impl::pointer_listener{
    .enter=+[](void* raw,wl_pointer*,std::uint32_t serial,wl_surface*,wl_fixed_t x,wl_fixed_t y){auto& self=*static_cast<Impl*>(raw);self.serial=serial;self.pointer_serial=serial;self.x=wl_fixed_to_double(x);self.y=wl_fixed_to_double(y);(void)connections.select(self.connection);self.guard([&]{self.cursor();});},
    .leave=+[](void* raw,wl_pointer*,std::uint32_t,wl_surface*){auto& self=*static_cast<Impl*>(raw);self.pointer_serial=0;self.guard([&]{self.emit(self.input(WidgetInputKind::pointer_leave));});},
    .motion=+[](void* raw,wl_pointer*,std::uint32_t time,wl_fixed_t x,wl_fixed_t y){auto& self=*static_cast<Impl*>(raw);self.x=wl_fixed_to_double(x);self.y=wl_fixed_to_double(y);self.guard([&]{self.emit(self.input(WidgetInputKind::pointer_move,time));});},
    .button=+[](void* raw,wl_pointer*,std::uint32_t serial,std::uint32_t time,std::uint32_t button,std::uint32_t state){
        auto& self=*static_cast<Impl*>(raw);self.serial=serial;
        const auto mask=button==BTN_LEFT?1u:button==BTN_RIGHT?2u:button==BTN_MIDDLE?4u:0u;
        self.guard([&]{
            if(state && button==BTN_LEFT && self.custom_chrome && !self.fullscreen &&
               !self.maximized && !self.requested_maximize.value_or(false) && self.seat && self.top){
                const auto edge=window_resize_edge(self.x,self.y,self.extent.width,self.extent.height,6,6);
                if(edge!=WindowResizeEdge::none){
                    self.buttons&=~mask;xdg_toplevel_resize(self.top,self.seat,serial,resize_edge(edge));
                    wl_display_flush(self.display);return;
                }
            }
            if(state)self.buttons|=mask;else self.buttons&=~mask;
            auto value=self.input(state?WidgetInputKind::pointer_down:WidgetInputKind::pointer_up,time);
            if(state && button==BTN_LEFT && self.callbacks.pointer_press)
                self.callbacks.pointer_press(std::move(value),serial);
            else self.emit(std::move(value));
        });
    },
    .axis=+[](void* raw,wl_pointer*,std::uint32_t time,std::uint32_t axis,wl_fixed_t value){auto& self=*static_cast<Impl*>(raw);self.guard([&]{auto input=self.input(WidgetInputKind::scroll,time);if(axis==WL_POINTER_AXIS_VERTICAL_SCROLL)input.scroll_y=-wl_fixed_to_double(value);else input.scroll_x=-wl_fixed_to_double(value);self.emit(std::move(input));});},
    .frame=+[](void*,wl_pointer*){},.axis_source=+[](void*,wl_pointer*,std::uint32_t){},.axis_stop=+[](void*,wl_pointer*,std::uint32_t,std::uint32_t){},.axis_discrete=+[](void*,wl_pointer*,std::uint32_t,std::int32_t){}
};
const wl_keyboard_listener WaylandConnection::Impl::keyboard_listener{
    .keymap=+[](void* raw,wl_keyboard*,std::uint32_t format,int fd,std::uint32_t size){auto& self=*static_cast<Impl*>(raw);self.guard([&]{struct Close{int fd;~Close(){::close(fd);}}close{fd};if(format!=WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1||!size||size>4*1024*1024)throw std::runtime_error("Invalid Wayland XKB keymap");auto* data=static_cast<char*>(mmap(nullptr,size,PROT_READ,MAP_PRIVATE,fd,0));if(data==MAP_FAILED)throw std::runtime_error("Cannot map XKB keymap");struct Unmap{char* p;std::size_t n;~Unmap(){munmap(p,n);}}unmap{data,size};if(data[size-1]!='\0')throw std::runtime_error("XKB keymap lacks NUL terminator");auto* map=xkb_keymap_new_from_string(self.xkb,data,XKB_KEYMAP_FORMAT_TEXT_V1,XKB_KEYMAP_COMPILE_NO_FLAGS);if(!map)throw std::runtime_error("Cannot compile XKB keymap");auto* state=xkb_state_new(map);if(!state){xkb_keymap_unref(map);throw std::runtime_error("Cannot create XKB state");}if(self.keys)xkb_state_unref(self.keys);if(self.keymap)xkb_keymap_unref(self.keymap);self.keymap=map;self.keys=state;});},
    .enter=+[](void* raw,wl_keyboard*,std::uint32_t serial,wl_surface*,wl_array*){auto& self=*static_cast<Impl*>(raw);self.serial=serial;(void)connections.select(self.connection);},
    .leave=+[](void* raw,wl_keyboard*,std::uint32_t,wl_surface*){auto& self=*static_cast<Impl*>(raw);self.repeat_key.reset();self.guard([&]{self.emit(self.input(WidgetInputKind::focus_lost));});},
    .key=+[](void* raw,wl_keyboard*,std::uint32_t serial,std::uint32_t time,std::uint32_t code,std::uint32_t state){auto& self=*static_cast<Impl*>(raw);self.serial=serial;self.guard([&]{self.key_event(code,state==WL_KEYBOARD_KEY_STATE_PRESSED,time);if(state&&self.repeat_rate>0&&self.keymap&&xkb_keymap_key_repeats(self.keymap,code+8)){self.repeat_key=code;self.repeat_at=runtime::Clock::now()+std::chrono::milliseconds(self.repeat_delay);}else if(!state&&self.repeat_key==code)self.repeat_key.reset();});},
    .modifiers=+[](void* raw,wl_keyboard*,std::uint32_t serial,std::uint32_t depressed,std::uint32_t latched,std::uint32_t locked,std::uint32_t group){auto& self=*static_cast<Impl*>(raw);self.serial=serial;if(self.keys)xkb_state_update_mask(self.keys,depressed,latched,locked,0,0,group);},
    .repeat_info=+[](void* raw,wl_keyboard*,int rate,int delay){auto& self=*static_cast<Impl*>(raw);self.repeat_rate=std::clamp(rate,0,100);self.repeat_delay=std::clamp(delay,0,10000);if(!self.repeat_rate)self.repeat_key.reset();}
};
const wl_touch_listener WaylandConnection::Impl::touch_listener{
    .down=+[](void* raw,wl_touch*,std::uint32_t serial,std::uint32_t time,wl_surface* surface,std::int32_t id,wl_fixed_t x,wl_fixed_t y){auto& self=*static_cast<Impl*>(raw);self.guard([&]{if(surface!=self.surface)return;self.serial=serial;(void)connections.select(self.connection);self.emit_touch(self.touches.down(id,wl_fixed_to_double(x),wl_fixed_to_double(y),time));});},
    .up=+[](void* raw,wl_touch*,std::uint32_t serial,std::uint32_t time,std::int32_t id){auto& self=*static_cast<Impl*>(raw);self.guard([&]{self.serial=serial;self.emit_touch(self.touches.up(id,time));});},
    .motion=+[](void* raw,wl_touch*,std::uint32_t time,std::int32_t id,wl_fixed_t x,wl_fixed_t y){auto& self=*static_cast<Impl*>(raw);self.guard([&]{self.emit_touch(self.touches.motion(id,wl_fixed_to_double(x),wl_fixed_to_double(y),time));});},
    .frame=+[](void*,wl_touch*){},
    .cancel=+[](void* raw,wl_touch*){auto& self=*static_cast<Impl*>(raw);self.guard([&]{self.emit_touch(self.touches.cancel());});},
    .shape=+[](void*,wl_touch*,std::int32_t,wl_fixed_t,wl_fixed_t){},
    .orientation=+[](void*,wl_touch*,std::int32_t,wl_fixed_t){}
};
const wl_data_device_listener WaylandConnection::Impl::device_listener{
    .data_offer=+[](void* raw,wl_data_device*,wl_data_offer* native){auto& self=*static_cast<Impl*>(raw);self.guard([&]{if(self.offers.size()>=32)throw std::runtime_error("Too many Wayland offers");auto offer=std::make_unique<Offer>();offer->native=native;static const wl_data_offer_listener listener{.offer=+[](void* raw,wl_data_offer*,const char* mime){auto& offer=*static_cast<Offer*>(raw);if(offer.types.size()<128&&mime&&std::strlen(mime)<128)offer.types.insert(mime);},.source_actions=+[](void*,wl_data_offer*,std::uint32_t){},.action=+[](void* raw,wl_data_offer*,std::uint32_t action){static_cast<Offer*>(raw)->action=action;}};wl_data_offer_add_listener(native,&listener,offer.get());self.offers.emplace(native,std::move(offer));});},
    .enter=+[](void* raw,wl_data_device*,std::uint32_t serial,wl_surface* surface,wl_fixed_t x,wl_fixed_t y,wl_data_offer* offer){
        auto& self=*static_cast<Impl*>(raw);self.guard([&]{
            const auto previous=self.dragging?self.dragging->native:nullptr;self.dragging=nullptr;self.release_offer(previous);
            auto it=self.offers.find(offer);
            if(surface!=self.surface||self.drop_receive||it==self.offers.end()||!it->second->types.contains("text/uri-list")){
                if(offer)wl_data_offer_accept(offer,serial,nullptr);self.release_offer(offer);return;
            }
            self.dragging=it->second.get();self.x=wl_fixed_to_double(x);self.y=wl_fixed_to_double(y);
            wl_data_offer_set_actions(offer,WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY,WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY);
            wl_data_offer_accept(offer,serial,"text/uri-list");
        });
    },
    .leave=+[](void* raw,wl_data_device*){auto& self=*static_cast<Impl*>(raw);self.guard([&]{const auto offer=self.dragging?self.dragging->native:nullptr;self.dragging=nullptr;self.release_offer(offer);});},
    .motion=+[](void* raw,wl_data_device*,std::uint32_t,wl_fixed_t x,wl_fixed_t y){auto& self=*static_cast<Impl*>(raw);if(self.dragging){self.x=wl_fixed_to_double(x);self.y=wl_fixed_to_double(y);}},
    .drop=+[](void* raw,wl_data_device*){auto& self=*static_cast<Impl*>(raw);self.guard([&]{
        if(!self.dragging||self.drop_receive)return;
        auto* offer=self.dragging->native;const auto action=self.dragging->action;self.dragging=nullptr;
        if(action!=WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY){self.release_offer(offer);return;}
        int pipes[2];if(::pipe(pipes)<0){self.release_offer(offer);return;}
        struct Close{int fd;~Close(){if(fd>=0)::close(fd);}} reader{pipes[0]},writer{pipes[1]};
        nonblocking(reader.fd);
        self.drop_receive.emplace(DropReceive{reader.fd,offer,self.x,self.y});reader.fd=-1;
        wl_data_offer_receive(offer,"text/uri-list",writer.fd);
        if(wl_display_flush(self.display)<0&&errno!=EAGAIN)self.cancel_drop();
    });},
    .selection=+[](void* raw,wl_data_device*,wl_data_offer* offer){auto& self=*static_cast<Impl*>(raw);self.guard([&]{
        const auto previous=self.selected?self.selected->native:nullptr;self.selected=nullptr;
        if(auto it=self.offers.find(offer);it!=self.offers.end())self.selected=it->second.get();
        if(previous!=offer)self.release_offer(previous);
    });}
};
WaylandConnection::WaylandConnection():impl_(std::make_unique<Impl>()){impl_->connection=this;}
WaylandConnection::~WaylandConnection(){connections.remove(this);}
WaylandConnection* wayland_connection()noexcept{return connections.current();}
void WaylandConnection::open(const HostOptions& options,WaylandCallbacks callbacks){if(impl_->display)throw std::logic_error("Wayland connection is single use");impl_->open(options,std::move(callbacks));connections.add(this);if(impl_->active||impl_->pointer_serial)(void)connections.select(this);}
void WaylandConnection::wait(int fd,int timeout){impl_->wait(fd,timeout);}
void WaylandConnection::wait_many(std::span<WaylandConnection* const> connections,int wake,int timeout){
    std::vector<WaylandWaitSource*> sources;
    sources.reserve(connections.size());
    for(auto* connection:connections)sources.push_back(connection?connection->impl_.get():nullptr);
    wait_wayland(sources,wake,timeout,[wake](auto descriptors,int limit){return native_wayland_poll(descriptors,limit,wake);});
}
void WaylandConnection::dispatch(){impl_->dispatch();}
void WaylandConnection::title(std::string_view value){impl_->require();std::string text(value);xdg_toplevel_set_title(impl_->top,text.c_str());}
void WaylandConnection::minimum(Size size){impl_->require();xdg_toplevel_set_min_size(impl_->top,int(std::ceil(size.width)),int(std::ceil(size.height)));}
void WaylandConnection::resize(Size size){impl_->require();impl_->extent=wayland_surface_size(size);impl_->viewport_size();xdg_surface_set_window_geometry(impl_->role,0,0,int(impl_->extent.width),int(impl_->extent.height));if(impl_->callbacks.configure)impl_->callbacks.configure(impl_->extent,impl_->scale);}
void WaylandConnection::action(WindowAction action){
    impl_->require();
    const auto maximize=[&](bool value){impl_->requested_maximize=value;if(value)xdg_toplevel_set_maximized(impl_->top);else xdg_toplevel_unset_maximized(impl_->top);};
    switch(action){
    case WindowAction::minimize:xdg_toplevel_set_minimized(impl_->top);break;
    case WindowAction::maximize:maximize(true);break;
    case WindowAction::restore:maximize(false);xdg_toplevel_unset_fullscreen(impl_->top);break;
    case WindowAction::toggle_maximize:maximize(!impl_->requested_maximize.value_or(impl_->maximized));break;
    case WindowAction::toggle_fullscreen:if(impl_->fullscreen)xdg_toplevel_unset_fullscreen(impl_->top);else xdg_toplevel_set_fullscreen(impl_->top,nullptr);break;
    case WindowAction::raise:throw std::invalid_argument("Wayland activation requires a user activation token");
    default:throw std::invalid_argument("Unknown window action");
    }
    wl_display_flush(impl_->display);
}
void WaylandConnection::begin_move(std::uint32_t serial){
    impl_->require();
    if(!impl_->top||!impl_->seat)throw std::logic_error("Wayland pointer seat is unavailable");
    xdg_toplevel_move(impl_->top,impl_->seat,serial);wl_display_flush(impl_->display);
}
void WaylandConnection::request_frame(){impl_->request_frame();}
void WaylandConnection::set_native_pointer_hidden(bool hidden){
    if(impl_->native_pointer_hidden==hidden)return;
    impl_->native_pointer_hidden=hidden;
    impl_->cursor();
}
void WaylandConnection::cancel_frame(){impl_->cancel_frame();}
std::uint64_t WaylandConnection::claim_text_input(){
    impl_->require();
    if(impl_->text_claim==std::numeric_limits<std::uint64_t>::max())throw std::overflow_error("Wayland text surface generation exhausted");
    if(impl_->text_entered&&impl_->text_epoch==std::numeric_limits<std::uint64_t>::max())throw std::overflow_error("Wayland text focus generation exhausted");
    if(impl_->text_claims.size()>=512)throw std::overflow_error("Too many Wayland text surfaces");
    const auto next=impl_->text_claim+1;impl_->text_claims.push_back(next);
    if(impl_->text_input&&impl_->text_entered&&impl_->text_enabled){zwp_text_input_v3_disable(impl_->text_input);zwp_text_input_v3_commit(impl_->text_input);++impl_->text_serial;impl_->text_enabled=false;}
    impl_->text_claim=next;if(impl_->text_entered)++impl_->text_epoch;impl_->text_pending.reset();return next;
}
void WaylandConnection::release_text_input(std::uint64_t claim){
    impl_->require();auto found=std::find(impl_->text_claims.begin(),impl_->text_claims.end(),claim);if(found==impl_->text_claims.end())return;
    const bool active=found+1==impl_->text_claims.end();
    if(active&&impl_->text_entered&&impl_->text_epoch==std::numeric_limits<std::uint64_t>::max())throw std::overflow_error("Wayland text focus generation exhausted");
    if(active&&impl_->text_input&&impl_->text_entered&&impl_->text_enabled){zwp_text_input_v3_disable(impl_->text_input);zwp_text_input_v3_commit(impl_->text_input);++impl_->text_serial;impl_->text_enabled=false;}
    impl_->text_claims.erase(found);if(active&&impl_->text_entered)++impl_->text_epoch;if(active)impl_->text_pending.reset();
}
std::optional<std::uint64_t> WaylandConnection::text_input_focus(std::uint64_t claim)const{
    impl_->require();if(impl_->text_claims.empty()||claim!=impl_->text_claims.back()||!impl_->text_input||!impl_->text_entered)return {};return impl_->text_epoch;
}
std::optional<std::uint32_t> WaylandConnection::text_input_publish(std::uint64_t claim,std::uint64_t epoch,const WaylandImePublication& value){
    impl_->require();if(text_input_focus(claim)!=epoch)return {};
    if(value.surrounding&&(value.password||value.surrounding->text.size()>4000||value.surrounding->text.find('\0')!=std::string::npos||
       value.surrounding->cursor<0||value.surrounding->anchor<0||std::size_t(value.surrounding->cursor)>value.surrounding->text.size()||
       std::size_t(value.surrounding->anchor)>value.surrounding->text.size()))throw std::invalid_argument("Invalid Wayland surrounding text");
    const auto rect=value.caret;
    if(!std::isfinite(rect.x)||!std::isfinite(rect.y)||!std::isfinite(rect.width)||!std::isfinite(rect.height)||rect.width<0||rect.height<0)
        throw std::invalid_argument("Invalid Wayland text cursor rectangle");
    const auto integer=[](double x){return static_cast<std::int32_t>(std::clamp(x,double(std::numeric_limits<std::int32_t>::min()),double(std::numeric_limits<std::int32_t>::max())));};
    auto* input=impl_->text_input;
    if(value.enable||!impl_->text_enabled)zwp_text_input_v3_enable(input);
    if(value.surrounding)zwp_text_input_v3_set_surrounding_text(input,value.surrounding->text.c_str(),value.surrounding->cursor,value.surrounding->anchor);
    std::uint32_t hint=value.multiline?ZWP_TEXT_INPUT_V3_CONTENT_HINT_MULTILINE:ZWP_TEXT_INPUT_V3_CONTENT_HINT_NONE;
    if(value.password)hint|=ZWP_TEXT_INPUT_V3_CONTENT_HINT_HIDDEN_TEXT|ZWP_TEXT_INPUT_V3_CONTENT_HINT_SENSITIVE_DATA;
    zwp_text_input_v3_set_content_type(input,hint,value.password?ZWP_TEXT_INPUT_V3_CONTENT_PURPOSE_PASSWORD:ZWP_TEXT_INPUT_V3_CONTENT_PURPOSE_NORMAL);
    zwp_text_input_v3_set_cursor_rectangle(input,integer(std::floor(rect.x)),integer(std::floor(rect.y)),integer(std::ceil(rect.width)),integer(std::ceil(rect.height)));
    if(value.external)zwp_text_input_v3_set_text_change_cause(input,ZWP_TEXT_INPUT_V3_CHANGE_CAUSE_OTHER);
    zwp_text_input_v3_commit(input);impl_->text_enabled=true;return ++impl_->text_serial;
}
std::optional<std::uint32_t> WaylandConnection::text_input_disable(std::uint64_t claim,std::uint64_t epoch){
    impl_->require();if(text_input_focus(claim)!=epoch||!impl_->text_enabled)return {};
    zwp_text_input_v3_disable(impl_->text_input);zwp_text_input_v3_commit(impl_->text_input);impl_->text_enabled=false;return ++impl_->text_serial;
}
wl_display* WaylandConnection::display()const{return impl_->display;}
wl_surface* WaylandConnection::surface()const{return impl_->surface;}
bool WaylandConnection::configured()const{return impl_->configured;}
Size WaylandConnection::size()const{return impl_->extent;}
double WaylandConnection::scale()const{return impl_->scale;}
std::optional<DisplayPixels> WaylandConnection::display_pixels()const{
    impl_->require();
    // The protocol supplies overlap, not the dominant output. Registry order
    // gives stable selection if the surface intersects several displays.
    for(const auto& [id,value]:impl_->outputs){(void)id;const auto& out=*value;
        if(!impl_->entered.contains(out.native) || out.width<=0 || out.height<=0)continue;
        int width=out.width,height=out.height;
        if(out.transform==WL_OUTPUT_TRANSFORM_90 || out.transform==WL_OUTPUT_TRANSFORM_270 ||
           out.transform==WL_OUTPUT_TRANSFORM_FLIPPED_90 || out.transform==WL_OUTPUT_TRANSFORM_FLIPPED_270)
            std::swap(width,height);
        return checked_display_pixels(std::uint64_t(width),std::uint64_t(height));
    }
    return {};
}
std::optional<DisplayPhysicalSize> WaylandConnection::display_physical_size()const{
    impl_->require();
    // Select exactly the output used by display_pixels; do not pair pixel
    // dimensions from one monitor with millimetres from another.
    for(const auto& [id,value]:impl_->outputs){(void)id;const auto& out=*value;
        if(!impl_->entered.contains(out.native) || out.width<=0 || out.height<=0)continue;
        if(out.physical_width<=0 || out.physical_height<=0)return {};
        auto width=out.physical_width,height=out.physical_height;
        if(out.transform==WL_OUTPUT_TRANSFORM_90 || out.transform==WL_OUTPUT_TRANSFORM_270 ||
           out.transform==WL_OUTPUT_TRANSFORM_FLIPPED_90 || out.transform==WL_OUTPUT_TRANSFORM_FLIPPED_270)
            std::swap(width,height);
        return DisplayPhysicalSize{double(width),double(height)};
    }
    return {};
}
core::Result<DisplayColorProfile> WaylandConnection::display_color_profile(std::size_t maximum_bytes)const{
    impl_->require();
    if(!maximum_bytes)return core::fail(core::ErrorCode::invalid_argument,"A display profile byte limit is required");
    impl_->color_budget=std::max(impl_->color_budget,maximum_bytes);
    if(!impl_->color_manager)return core::fail(core::ErrorCode::unsupported,"The Wayland compositor does not expose color management");
    if(impl_->entered.empty())return core::fail(core::ErrorCode::busy,"The Wayland surface has not entered a display");
    if(impl_->entered.size()!=1)return core::fail(core::ErrorCode::unsupported,"The Wayland surface intersects multiple displays");
    for(const auto& [id,out]:impl_->outputs){(void)id;if(!impl_->entered.contains(out->native))continue;
        try {impl_->setup_color(*out,maximum_bytes);}
        catch (...) {return core::fail(core::ErrorCode::failed,"Cannot request the Wayland display profile",std::current_exception());}
        if(!out->color)return core::fail(core::ErrorCode::unsupported,"The Wayland output has no color description");
        return out->color->profile(maximum_bytes);
    }
    return core::fail(core::ErrorCode::busy,"The Wayland display is no longer available");
}
core::Result<ClipboardContent> WaylandConnection::clipboard(){
    impl_->require();if(!impl_->selected)return ClipboardContent{};auto* offer=impl_->selected;
    const char* mime=offer->types.contains("text/plain;charset=utf-8")?"text/plain;charset=utf-8":offer->types.contains("text/plain")?"text/plain":nullptr;
    if(!mime)return core::fail(core::ErrorCode::unsupported,"Clipboard offer has no UTF-8 text representation");
    int pipes[2];if(pipe2(pipes,O_CLOEXEC|O_NONBLOCK)<0)return core::fail(core::ErrorCode::failed,"Cannot create clipboard transfer pipe");
    struct Close{int fd;~Close(){::close(fd);}}close{pipes[0]};wl_data_offer_receive(offer->native,mime,pipes[1]);::close(pipes[1]);
    std::string bytes;auto limit=runtime::Clock::now()+std::chrono::seconds(2);char buffer[8192];
    while(runtime::Clock::now()<limit){const auto count=::read(pipes[0],buffer,sizeof(buffer));if(count>0){if(std::size_t(count)>maximum_clipboard_text_bytes-bytes.size())return core::fail(core::ErrorCode::out_of_range,"Clipboard exceeds the text limit");bytes.append(buffer,std::size_t(count));limit=runtime::Clock::now()+std::chrono::seconds(2);}else if(count==0){ClipboardContent result;result.text=std::move(bytes);if(!valid_clipboard(result))return core::fail(core::ErrorCode::invalid_argument,"Clipboard is not valid UTF-8");return result;}else if(errno!=EINTR&&errno!=EAGAIN)return core::fail(core::ErrorCode::failed,"Clipboard pipe failed");else impl_->wait(pipes[0],deadline_timeout(limit));}
    return core::fail(core::ErrorCode::failed,"Wayland clipboard owner timed out");
}
core::Result<void> WaylandConnection::clipboard(const ClipboardContent& value){
    impl_->require();if(!valid_clipboard(value))return core::fail(core::ErrorCode::invalid_argument,"Invalid clipboard data");
    if(!value.files.empty()||!value.image.empty())return core::fail(core::ErrorCode::unsupported,"Wayland clipboard currently supports UTF-8 text and URLs");
    MultiFormatClipboardData payload;payload.content=value;
    if(payload.content.text.empty()&&!payload.content.url.empty())payload.content.text=payload.content.url;
    return clipboard_formats(payload);
}
core::Result<MultiFormatClipboardData> WaylandConnection::clipboard_formats(const std::vector<std::string>& names){
    impl_->require();
    if(auto probe=clipboard_mime_decode({},names);!probe)return std::unexpected(probe.error());
    if(!impl_->selected)return MultiFormatClipboardData{};
    const auto identity=impl_->selected->native;
    std::vector<std::string> wanted{"text/plain;charset=utf-8","text/plain","text/uri-list","image/png","image/tiff","image/jpeg","image/bmp"};
    for(const auto& name:names)if(std::ranges::find(wanted,name)==wanted.end())wanted.push_back(name);
    ClipboardMimeMap values;std::size_t total=0;constexpr std::size_t budget=std::size_t{288}*1024*1024;
    for(const auto& mime:wanted){
        if(!impl_->selected||impl_->selected->native!=identity)return core::fail(core::ErrorCode::busy,"Wayland clipboard changed during reading");
        if(!impl_->selected->types.contains(mime))continue;
        int pipes[2];if(pipe2(pipes,O_CLOEXEC|O_NONBLOCK)<0)return core::fail(core::ErrorCode::failed,"Cannot create clipboard transfer pipe");
        struct Close{int fd;~Close(){if(fd>=0)::close(fd);}}reader{pipes[0]},writer{pipes[1]};
        wl_data_offer_receive(identity,mime.c_str(),writer.fd);::close(writer.fd);writer.fd=-1;
        std::vector<std::uint8_t> bytes;auto limit=runtime::Clock::now()+std::chrono::seconds(2);char buffer[8192];bool complete=false;
        while(runtime::Clock::now()<limit){
            const auto count=::read(reader.fd,buffer,sizeof(buffer));
            if(count>0){
                if(std::size_t(count)>budget-total||std::size_t(count)>maximum_clipboard_text_bytes-bytes.size())
                    return core::fail(core::ErrorCode::out_of_range,"Wayland clipboard exceeds its byte budget");
                bytes.insert(bytes.end(),buffer,buffer+count);total+=std::size_t(count);limit=runtime::Clock::now()+std::chrono::seconds(2);
            }else if(count==0){complete=true;break;}
            else if(errno!=EINTR&&errno!=EAGAIN)return core::fail(core::ErrorCode::failed,"Wayland clipboard pipe failed");
            else impl_->wait(reader.fd,deadline_timeout(limit));
        }
        if(!complete)return core::fail(core::ErrorCode::failed,"Wayland clipboard owner timed out");
        if(!impl_->selected||impl_->selected->native!=identity)return core::fail(core::ErrorCode::busy,"Wayland clipboard changed during reading");
        values.emplace(mime,std::move(bytes));
    }
    return clipboard_mime_decode(values,names);
}
core::Result<void> WaylandConnection::clipboard_formats(const MultiFormatClipboardData& value){
    impl_->require();auto encoded=clipboard_mime_encode(value);if(!encoded)return std::unexpected(encoded.error());
    if(!impl_->device||!impl_->serial)return core::fail(core::ErrorCode::busy,"Wayland clipboard requires a seat input serial");
    if(encoded->empty()){wl_data_device_set_selection(impl_->device,nullptr,impl_->serial);wl_display_flush(impl_->display);return {};}
    if(impl_->sources.size()>=16)return core::fail(core::ErrorCode::busy,"Too many active clipboard sources");
    auto source=std::make_unique<Impl::Source>();source->owner=impl_.get();
    for(const auto& [name,bytes]:*encoded)source->formats.emplace(name,std::make_shared<const std::string>(bytes.begin(),bytes.end()));
    source->native=wl_data_device_manager_create_data_source(impl_->manager);
    if(!source->native)return core::fail(core::ErrorCode::failed,"Cannot create Wayland clipboard source");
    static const wl_data_source_listener listener{.target=+[](void*,wl_data_source*,const char*){},.send=+[](void* raw,wl_data_source*,const char* mime,int fd){auto& source=*static_cast<Impl::Source*>(raw);source.owner->guard([&]{
        struct Close{int fd;~Close(){if(fd>=0)::close(fd);}}close{fd};
        if(!mime||source.owner->sends.size()>=16)return;auto found=source.formats.find(mime);if(found==source.formats.end())return;
        nonblocking(fd);source.owner->sends.push_back({fd,found->second});close.fd=-1;
    });},.cancelled=+[](void* raw,wl_data_source*){auto& source=*static_cast<Impl::Source*>(raw);auto* owner=source.owner;std::erase_if(owner->sources,[&](const auto& p){return p.get()==&source;});},.dnd_drop_performed=+[](void*,wl_data_source*){},.dnd_finished=+[](void*,wl_data_source*){},.action=+[](void*,wl_data_source*,std::uint32_t){}};
    wl_data_source_add_listener(source->native,&listener,source.get());
    for(const auto& [mime,bytes]:source->formats)wl_data_source_offer(source->native,mime.c_str());
    wl_data_device_set_selection(impl_->device,source->native,impl_->serial);impl_->sources.push_back(std::move(source));wl_display_flush(impl_->display);return {};
}
}
