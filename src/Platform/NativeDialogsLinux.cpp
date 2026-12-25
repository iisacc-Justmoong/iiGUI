#include <iiGUI/NativeDesktop_p.hpp>
#include <iiGUI/DesktopCommon.h>
#include "DesktopFunctionKeys.h"
#include <gio/gio.h>
#if !defined(IIGUI_WAYLAND)
#include <X11/Xlib.h>
#include <X11/Xatom.h>
#include <X11/keysym.h>
#endif
#include <atomic>
#include <sstream>

namespace ii::gui::detail {
namespace {
struct Portal final:std::enable_shared_from_this<Portal>{
    GDBusConnection* bus=nullptr;GCancellable* cancellation=nullptr;guint subscription=0;runtime::TaskToken pulse;FileDialogCompletion completion;std::string request;bool complete=false;
    void cancel(){if(complete)return;complete=true;if(cancellation)g_cancellable_cancel(cancellation);if(bus&&!request.empty())g_dbus_connection_call(bus,"org.freedesktop.portal.Desktop",request.c_str(),"org.freedesktop.portal.Request","Close",nullptr,nullptr,G_DBUS_CALL_FLAGS_NONE,1000,nullptr,nullptr,nullptr);}
    ~Portal(){cancel();(void)pulse.cancel();if(bus&&subscription)g_dbus_connection_signal_unsubscribe(bus,subscription);if(cancellation)g_object_unref(cancellation);if(bus)g_object_unref(bus);}
    // The host has already reserved its owner slot. Publishing only wakes
    // that slot, so a portal response cannot compete with pending input.
    void finish(core::Result<FileDialogSelection> selection) noexcept {
        if(complete)return;
        complete=true;
        completion(std::move(selection));
    }
};
using PortalWeak=std::weak_ptr<Portal>;
// GLib owns both callback stacks. Keep all native buffers scoped and
// convert malformed replies or allocation failures to a single result.
void response(GDBusConnection*,const gchar*,const gchar*,const gchar*,const gchar*,
              GVariant* parameters,gpointer raw) noexcept {
    auto state=static_cast<PortalWeak*>(raw)->lock();
    if(!state||state->complete)return;
    try {
        if(!parameters||!g_variant_is_of_type(parameters,G_VARIANT_TYPE("(ua{sv})"))){
            state->finish(core::fail(core::ErrorCode::invalid_argument,"Invalid portal reply"));
            return;
        }
        guint code=2;
        GVariant* values=nullptr;
        g_variant_get(parameters,"(u@a{sv})",&code,&values);
        std::unique_ptr<GVariant,decltype(&g_variant_unref)> reply(values,&g_variant_unref);
        if(code==1){state->finish(FileDialogSelection{.canceled=true});return;}
        if(code){state->finish(core::fail(core::ErrorCode::failed,"Desktop portal failed"));return;}
        gchar** uris=nullptr;
        if(!g_variant_lookup(values,"uris","^as",&uris)||!uris){
            state->finish(core::fail(core::ErrorCode::invalid_argument,"Missing portal selection"));
            return;
        }
        std::unique_ptr<gchar*,decltype(&g_strfreev)> list(uris,&g_strfreev);
        FileDialogSelection selected;
        for(std::size_t i=0;uris[i];++i){
            if(i>=256){
                state->finish(core::fail(core::ErrorCode::out_of_range,"Portal selection exceeds 256 files"));
                return;
            }
            std::unique_ptr<gchar,decltype(&g_free)> filename(
                g_filename_from_uri(uris[i],nullptr,nullptr),&g_free);
            if(!filename){
                state->finish(core::fail(core::ErrorCode::invalid_argument,"Portal returned a nonlocal URI"));
                return;
            }
            const std::string_view path(filename.get());
            if(path.empty()||path.size()>32768||!valid_title(path)){
                state->finish(core::fail(core::ErrorCode::invalid_argument,"Portal returned an invalid UTF-8 path"));
                return;
            }
            selected.paths.emplace_back(path);
        }
        state->finish(std::move(selected));
    } catch (...) {
        state->finish(std::unexpected(core::Error{core::ErrorCode::failed,{},std::current_exception()}));
    }
}
void opened(GObject* object,GAsyncResult* result,gpointer raw) noexcept {
    std::unique_ptr<PortalWeak> weak(static_cast<PortalWeak*>(raw));
    auto state=weak->lock();
    GError* error=nullptr;
    std::unique_ptr<GVariant,decltype(&g_variant_unref)> reply(
        g_dbus_connection_call_finish(G_DBUS_CONNECTION(object),result,&error),&g_variant_unref);
    std::unique_ptr<GError,decltype(&g_error_free)> failure(error,&g_error_free);
    if(!state||state->complete)return;
    try {
        if(!reply){
            state->finish(core::fail(core::ErrorCode::failed,error?error->message:"Desktop portal failed"));
            return;
        }
        const gchar* path=nullptr;
        g_variant_get(reply.get(),"(&o)",&path);
        if(path)state->request=path;
    } catch (...) {
        state->finish(std::unexpected(core::Error{core::ErrorCode::failed,{},std::current_exception()}));
    }
}
}
core::Result<std::shared_ptr<NativeDialog>> portal_file_dialog(std::string parent,FileDialogOptions options,UiExecutor executor,FileDialogCompletion completion){
    if(!valid_dialog(options)||!completion)return core::fail(core::ErrorCode::invalid_argument,"Invalid native file dialog options");
    try{auto state=std::make_shared<Portal>();GError* error=nullptr;state->bus=g_bus_get_sync(G_BUS_TYPE_SESSION,nullptr,&error);if(!state->bus){std::string message=error?error->message:"Session bus unavailable";if(error)g_error_free(error);return core::fail(core::ErrorCode::failed,std::move(message));}state->cancellation=g_cancellable_new();state->completion=std::move(completion);
        static std::atomic<std::uint64_t> serial=0;const auto token="iigui"+std::to_string(++serial);std::string sender=g_dbus_connection_get_unique_name(state->bus);if(sender.starts_with(':'))sender.erase(0,1);std::replace(sender.begin(),sender.end(),'.','_');state->request="/org/freedesktop/portal/desktop/request/"+sender+"/"+token;
        state->subscription=g_dbus_connection_signal_subscribe(state->bus,"org.freedesktop.portal.Desktop","org.freedesktop.portal.Request","Response",state->request.c_str(),nullptr,G_DBUS_SIGNAL_FLAGS_NONE,response,new PortalWeak(state),[](gpointer p){delete static_cast<PortalWeak*>(p);});
        GVariantBuilder parameters;g_variant_builder_init(&parameters,G_VARIANT_TYPE_VARDICT);g_variant_builder_add(&parameters,"{sv}","handle_token",g_variant_new_string(token.c_str()));g_variant_builder_add(&parameters,"{sv}","modal",g_variant_new_boolean(TRUE));g_variant_builder_add(&parameters,"{sv}","multiple",g_variant_new_boolean(options.multiple));g_variant_builder_add(&parameters,"{sv}","directory",g_variant_new_boolean(options.mode==FileDialogMode::directory));if(!options.filename.empty())g_variant_builder_add(&parameters,"{sv}","current_name",g_variant_new_string(options.filename.c_str()));if(!options.initial_directory.empty()){auto folder=options.initial_directory+std::string(1,'\0');g_variant_builder_add(&parameters,"{sv}","current_folder",g_variant_new_fixed_array(G_VARIANT_TYPE_BYTE,folder.data(),folder.size(),1));}
        if(!options.filters.empty()){GVariantBuilder filters;g_variant_builder_init(&filters,G_VARIANT_TYPE("a(sa(us))"));for(const auto& filter:options.filters){GVariantBuilder patterns;g_variant_builder_init(&patterns,G_VARIANT_TYPE("a(us)"));for(const auto& extension:filter.extensions)g_variant_builder_add(&patterns,"(us)",0u,("*."+extension).c_str());g_variant_builder_add(&filters,"(s@a(us))",filter.title.c_str(),g_variant_builder_end(&patterns));}g_variant_builder_add(&parameters,"{sv}","filters",g_variant_builder_end(&filters));}
        auto weak=PortalWeak(state);auto scheduled=executor.every(std::chrono::milliseconds(10),[weak]{if(auto state=weak.lock()){if(state->complete){(void)state->pulse.cancel();return;}for(int budget=0;budget<64&&g_main_context_pending(nullptr);++budget)g_main_context_iteration(nullptr,FALSE);}});if(!scheduled)return core::fail(core::ErrorCode::closed,"Native dialog owner is closing");state->pulse=scheduled.token;
        g_dbus_connection_call(state->bus,"org.freedesktop.portal.Desktop","/org/freedesktop/portal/desktop","org.freedesktop.portal.FileChooser",options.mode==FileDialogMode::save?"SaveFile":"OpenFile",g_variant_new("(ss@a{sv})",parent.c_str(),options.title.c_str(),g_variant_builder_end(&parameters)),G_VARIANT_TYPE("(o)"),G_DBUS_CALL_FLAGS_NONE,10000,state->cancellation,opened,new PortalWeak(state));
        auto lease=std::make_shared<NativeDialog>();lease->owner=state;lease->cancel=[weak]{if(auto state=weak.lock())state->cancel();};return lease;
    }catch(...){return core::fail(core::ErrorCode::failed,"Cannot create an XDG desktop file dialog",std::current_exception());}
}
#if !defined(IIGUI_WAYLAND)
core::Result<std::shared_ptr<NativeDialog>> native_file_dialog(void* parent,FileDialogOptions options,UiExecutor executor,FileDialogCompletion completion){
    std::ostringstream window;window<<"x11:"<<std::hex<<reinterpret_cast<std::uintptr_t>(parent);
    return portal_file_dialog(window.str(),std::move(options),std::move(executor),std::move(completion));
}
namespace {
struct Menus final {GDBusConnection* bus=nullptr;GMenu* menu=nullptr;GSimpleActionGroup* actions=nullptr;guint menu_export=0,action_export=0;runtime::TaskToken pulse;std::vector<std::pair<AppShortcut,runtime::Task>> shortcuts;~Menus(){(void)pulse.cancel();if(bus&&menu_export)g_dbus_connection_unexport_menu_model(bus,menu_export);if(bus&&action_export)g_dbus_connection_unexport_action_group(bus,action_export);if(menu)g_object_unref(menu);if(actions)g_object_unref(actions);if(bus)g_object_unref(bus);}};
}
core::Result<NativeMenu> native_app_menu(void* raw,std::uintptr_t window,std::vector<AppMenuItem> items,UiExecutor executor){if(!valid_menu(items))return core::fail(core::ErrorCode::invalid_argument,"Invalid native application menu");try{auto state=std::make_shared<Menus>();state->menu=g_menu_new();state->actions=g_simple_action_group_new();unsigned serial=0;
    const auto build=[&](auto&& self,GMenu* menu,const std::vector<AppMenuItem>& source)->void{for(const auto& item:source){if(item.separator){auto* section=g_menu_new();g_menu_append_section(menu,nullptr,G_MENU_MODEL(section));g_object_unref(section);continue;}if(!item.children.empty()){auto* submenu=g_menu_new();self(self,submenu,item.children);g_menu_append_submenu(menu,item.title.c_str(),G_MENU_MODEL(submenu));g_object_unref(submenu);continue;}auto name="item"+std::to_string(++serial);auto* action=g_simple_action_new_stateful(name.c_str(),nullptr,g_variant_new_boolean(item.checked));g_simple_action_set_enabled(action,item.enabled);auto* callback=new runtime::Task([executor,work=item.triggered]{if(work){auto result=executor.post(work);(void)result;}});g_signal_connect_data(action,"activate",G_CALLBACK(+[](GSimpleAction*,GVariant*,gpointer raw){auto& callback=*static_cast<runtime::Task*>(raw);if(callback)callback();}),callback,[](gpointer p,GClosure*){delete static_cast<runtime::Task*>(p);},static_cast<GConnectFlags>(0));g_action_map_add_action(G_ACTION_MAP(state->actions),G_ACTION(action));g_object_unref(action);g_menu_append(menu,item.title.c_str(),("app."+name).c_str());if(item.shortcut&&item.enabled)state->shortcuts.emplace_back(*item.shortcut,*callback);}};build(build,state->menu,items);
    GError* error=nullptr;state->bus=g_bus_get_sync(G_BUS_TYPE_SESSION,nullptr,&error);if(state->bus){const auto base="/com/iisacc/iigui/window"+std::to_string(window);state->menu_export=g_dbus_connection_export_menu_model(state->bus,(base+"/menu").c_str(),G_MENU_MODEL(state->menu),&error);if(error){g_error_free(error);error=nullptr;}state->action_export=g_dbus_connection_export_action_group(state->bus,base.c_str(),G_ACTION_GROUP(state->actions),&error);if(error){g_error_free(error);error=nullptr;}auto* display=static_cast<Display*>(raw);const auto set=[&](const char* key,std::string text){XChangeProperty(display,window,XInternAtom(display,key,False),XInternAtom(display,"UTF8_STRING",False),8,PropModeReplace,reinterpret_cast<const unsigned char*>(text.data()),int(text.size()));};set("_GTK_UNIQUE_BUS_NAME",g_dbus_connection_get_unique_name(state->bus));set("_GTK_APPLICATION_OBJECT_PATH",base);set("_GTK_WINDOW_OBJECT_PATH",base);set("_GTK_MENUBAR_OBJECT_PATH",base+"/menu");auto weak=std::weak_ptr<Menus>(state);auto timer=executor.every(std::chrono::milliseconds(16),[weak]{if(weak.expired())return;for(int i=0;i<64&&g_main_context_pending(nullptr);++i)g_main_context_iteration(nullptr,FALSE);});if(timer)state->pulse=timer.token;}
    else if(error)g_error_free(error);
    NativeMenu menu;menu.owner=state;menu.key=[weak=std::weak_ptr<Menus>(state)](const void* pointer){auto state=weak.lock();if(!state)return false;auto event=*static_cast<const XEvent*>(pointer);if(event.type!=KeyPress)return false;auto symbol=XLookupKeysym(&event.xkey,0);auto translated=x11_shortcut_key(symbol);char* native=translated?nullptr:XKeysymToString(symbol);std::string key=translated?*translated:(native?native:"");for(const auto& [shortcut,callback]:state->shortcuts){const bool control=(event.xkey.state&ControlMask)!=0,alt=(event.xkey.state&Mod1Mask)!=0,shift=(event.xkey.state&ShiftMask)!=0;if(key==shortcut.key&&control==(shortcut.control||shortcut.meta)&&alt==shortcut.alt&&shift==shortcut.shift){if(callback)callback();return true;}}return false;};return menu;
}catch(...){return core::fail(core::ErrorCode::failed,"Cannot export the native desktop menu",std::current_exception());}}
#endif
}
