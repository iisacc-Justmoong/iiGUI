#include <iiGUI/AndroidSecondaryWindowHost.h>
#include <iiSDKCore/Core/Text/Text.h>
#include <android/native_window_jni.h>
#include <jni.h>
#include <mutex>
#include <stdexcept>
#include <utility>

namespace ii::gui {
namespace {
class JniScope final {
    JavaVM* vm_; bool attached_ = false;
public:
    JNIEnv* env = nullptr;
    explicit JniScope(JavaVM* vm):vm_(vm) {
        const auto result=vm_->GetEnv(reinterpret_cast<void**>(&env),JNI_VERSION_1_6);
        if (result==JNI_EDETACHED) {
            if (vm_->AttachCurrentThread(&env,nullptr)!=JNI_OK) throw std::runtime_error("Cannot attach Android window thread");
            attached_=true;
        } else if (result!=JNI_OK) throw std::runtime_error("Cannot access Android VM");
        if (env->PushLocalFrame(32)<0) {
            if (env->ExceptionCheck()) env->ExceptionClear();
            if (attached_) vm_->DetachCurrentThread();
            throw std::runtime_error("Cannot allocate Android window references");
        }
    }
    ~JniScope() { if (env->ExceptionCheck()) env->ExceptionClear();env->PopLocalFrame(nullptr);if (attached_) vm_->DetachCurrentThread(); }
    void check() { if (env->ExceptionCheck()) { env->ExceptionClear();throw std::runtime_error("Android window bridge failed"); } }
    jstring string(std::string_view text) {
        auto converted=core::to_utf16(text);if (!converted) throw std::invalid_argument("Android window text is invalid");
        auto result=env->NewString(reinterpret_cast<const jchar*>(converted->data()),jsize(converted->size()));
        check();if (!result) throw std::runtime_error("Cannot allocate Android window text");return result;
    }
};
std::string read_string(JNIEnv* env,jstring text) {
    if (!text) return {};
    auto length=env->GetStringLength(text);if (length<0 || length>4096) return "Android window error";
    const auto* chars=env->GetStringChars(text,nullptr);
    if (!chars) { if (env->ExceptionCheck()) env->ExceptionClear();return "Android window error"; }
    auto value=core::to_utf8(std::u16string_view(reinterpret_cast<const char16_t*>(chars),std::size_t(length)));
    env->ReleaseStringChars(text,chars);return value?std::move(*value):"Android window error";
}
}
namespace detail {
struct AndroidSecondaryWindowState final {
    JavaVM* vm=nullptr;
    jobject java_session=nullptr;
    std::mutex mutex;
    bool closed=false;
    AndroidSecondaryWindowEvents events;
    ~AndroidSecondaryWindowState() {
        if (!vm || !java_session) return;
        try { JniScope scope(vm);scope.env->DeleteGlobalRef(java_session); } catch (...) {}
    }
};
}
namespace {
// The Java session serializes every callback on the UI thread and destroys
// this token only for its final event. The shared state may outlive that event.
struct Peer final { std::shared_ptr<detail::AndroidSecondaryWindowState> state; };
void JNICALL native_event(JNIEnv* env,jclass,jlong token,jint type,jobject surface,jobject parent,
                          jint a,jint b,jint c,jint d,jfloat x,jfloat y,jfloat pressure,
                          jlong time,jstring message) noexcept {
    auto* peer=reinterpret_cast<Peer*>(static_cast<std::uintptr_t>(token));
    if (!peer || type<0 || type>6) return;
    const bool final=type==5 || type==6;
    std::unique_ptr<Peer> retirement(final?peer:nullptr);
    try {
        auto state=peer->state;
        AndroidSecondaryWindowEvents deliver;
        {
            std::lock_guard lock(state->mutex);
            if (state->closed) return;
            if (final) state->closed=true;
            deliver=state->events;
            if (final) state->events={};
        }
        AndroidSecondaryWindowEvent event;
        event.kind=static_cast<AndroidSecondaryWindowEventKind>(type);
        event.message=read_string(env,message);
        if (type==0 || type==1) {
            event.width=b;event.height=c;event.density_dpi=d;
            if (surface) {
                auto* window=ANativeWindow_fromSurface(env,surface);
                if (window) event.native_window=std::shared_ptr<void>(window,[](void* value) { ANativeWindow_release(static_cast<ANativeWindow*>(value)); });
            }
            if (!event.native_window) event.message="Android surface did not provide a native window";
            if (parent) {
                auto retained=env->NewGlobalRef(parent);
                if (!retained) throw std::runtime_error("Cannot retain Android surface parent");
                event.native_parent=std::shared_ptr<void>(retained,[vm=state->vm](void* value) {
                    try { JniScope scope(vm);scope.env->DeleteGlobalRef(static_cast<jobject>(value)); } catch (...) {}
                });
            }
        } else if (type==3) {
            event.action=a;event.pointer_id=b;event.tool=c;event.buttons=d;
            event.x=x;event.y=y;event.pressure=pressure;event.event_time_ms=time;
        } else if (type==4) {
            event.action=a;event.key_code=b;event.modifiers=c;event.unicode=d;event.event_time_ms=time;
        }
        if (deliver) deliver(event);
    } catch (...) { if (env->ExceptionCheck()) env->ExceptionClear(); }
}
void JNICALL native_motion(JNIEnv* env,jclass,jlong token,jint action,jint index,jint device,jint source,
                           jint buttons,jint modifiers,jint flags,jlong time,jfloat scroll_x,jfloat scroll_y,
                           jintArray ids,jintArray tools,jfloatArray values) noexcept {
    auto* peer=reinterpret_cast<Peer*>(static_cast<std::uintptr_t>(token));
    if (!peer || !ids || !tools || !values) return;
    try {
        const auto count=env->GetArrayLength(ids);
        if(count<1 || count>32 || env->GetArrayLength(tools)!=count || env->GetArrayLength(values)!=count*5 || index<0 || index>=count)return;
        std::vector<jint> id_values(std::size_t(count),0),tool_values(std::size_t(count),0);
        std::vector<jfloat> axes(std::size_t(count)*5,0);
        env->GetIntArrayRegion(ids,0,count,id_values.data());env->GetIntArrayRegion(tools,0,count,tool_values.data());
        env->GetFloatArrayRegion(values,0,count*5,axes.data());
        if(env->ExceptionCheck()){env->ExceptionClear();return;}
        AndroidSecondaryWindowEvent event;event.kind=AndroidSecondaryWindowEventKind::pointer;
        event.action=action;event.action_index=index;event.device=device;event.source=source;
        event.buttons=buttons;event.modifiers=modifiers;event.flags=flags;event.event_time_ms=time;
        event.scroll_x=scroll_x;event.scroll_y=scroll_y;event.samples.reserve(std::size_t(count));
        for(jsize i=0;i<count;++i){const auto n=std::size_t(i)*5;
            event.samples.push_back({id_values[std::size_t(i)],tool_values[std::size_t(i)],axes[n],axes[n+1],axes[n+2],axes[n+3],axes[n+4]});}
        const auto& current=event.samples[std::size_t(index)];
        event.pointer_id=current.id;event.tool=current.tool;event.x=current.x;event.y=current.y;event.pressure=current.pressure;
        AndroidSecondaryWindowEvents deliver;
        {std::lock_guard lock(peer->state->mutex);if(peer->state->closed)return;deliver=peer->state->events;}
        if(deliver)deliver(event);
    } catch (...) {if(env->ExceptionCheck())env->ExceptionClear();}
}
void JNICALL native_key(JNIEnv* env,jclass,jlong token,jint action,jint code,jint modifiers,jint unicode,
                        jint shortcut,jint device,jint flags,jlong time) noexcept {
    auto* peer=reinterpret_cast<Peer*>(static_cast<std::uintptr_t>(token));if(!peer)return;
    try {
        AndroidSecondaryWindowEvent event;event.kind=AndroidSecondaryWindowEventKind::key;
        event.action=action;event.key_code=code;event.modifiers=modifiers;event.unicode=unicode;
        event.shortcut=shortcut;event.device=device;event.flags=flags;event.event_time_ms=time;
        AndroidSecondaryWindowEvents deliver;
        {std::lock_guard lock(peer->state->mutex);if(peer->state->closed)return;deliver=peer->state->events;}
        if(deliver)deliver(event);
    } catch (...) {if(env->ExceptionCheck())env->ExceptionClear();}
}
}
core::Result<std::shared_ptr<AndroidSecondaryWindowSession>> start_android_secondary_window(
    AndroidSecondaryWindowRequest request, AndroidSecondaryWindowEvents events) {
    try {
        auto state=std::make_shared<detail::AndroidSecondaryWindowState>();
        state->vm=static_cast<JavaVM*>(request.java_vm);state->events=std::move(events);
        JniScope scope(state->vm);auto* env=scope.env;
        auto context=env->FindClass("android/content/Context");scope.check();
        auto get_loader=env->GetMethodID(context,"getClassLoader","()Ljava/lang/ClassLoader;");scope.check();
        auto loader=env->CallObjectMethod(static_cast<jobject>(request.activity),get_loader);scope.check();
        auto loader_class=env->FindClass("java/lang/ClassLoader");scope.check();
        auto load=env->GetMethodID(loader_class,"loadClass","(Ljava/lang/String;)Ljava/lang/Class;");scope.check();
        auto bridge=static_cast<jclass>(env->CallObjectMethod(loader,load,scope.string("com.iisacc.iigui.AndroidSecondaryWindowBridge")));scope.check();
        if (!bridge) throw std::runtime_error("Android secondary window bridge is missing from the application");
        JNINativeMethod methods[]={
            {const_cast<char*>("nativeEvent"),const_cast<char*>("(JILandroid/view/Surface;Landroid/view/ViewGroup;IIIIFFFJLjava/lang/String;)V"),reinterpret_cast<void*>(&native_event)},
            {const_cast<char*>("nativeMotion"),const_cast<char*>("(JIIIIIIIJFF[I[I[F)V"),reinterpret_cast<void*>(&native_motion)},
            {const_cast<char*>("nativeKey"),const_cast<char*>("(JIIIIIIIJ)V"),reinterpret_cast<void*>(&native_key)}};
        if (env->RegisterNatives(bridge,methods,3)!=JNI_OK) { scope.check();throw std::runtime_error("Cannot register Android window callback"); }
        auto create=env->GetStaticMethodID(bridge,"create", "(Landroid/app/Activity;JIIIILjava/lang/String;)Lcom/iisacc/iigui/AndroidSecondaryWindowBridge$WindowSession;");scope.check();
        auto peer=std::make_unique<Peer>(Peer{state});
        const auto token=static_cast<jlong>(reinterpret_cast<std::uintptr_t>(peer.get()));
        auto java_session=env->CallStaticObjectMethod(bridge,create,static_cast<jobject>(request.activity),token,
            jint(request.kind),jint(request.display_id),jint(request.width),jint(request.height),scope.string(request.title));scope.check();
        if (!java_session) throw std::runtime_error("Cannot create Android window session");
        state->java_session=env->NewGlobalRef(java_session);scope.check();
        if (!state->java_session) throw std::runtime_error("Cannot retain Android window session");
        auto java_class=env->GetObjectClass(java_session);scope.check();
        auto start=env->GetMethodID(java_class,"start","()V");scope.check();
        auto session=std::make_shared<AndroidSecondaryWindowSession>();session->state=state;
        // Posting can run immediately on the UI thread, so it must own the
        // token before start returns. A throwing start means no post occurred.
        auto* transferred=peer.release();
        env->CallVoidMethod(java_session,start);
        try { scope.check(); } catch (...) { delete transferred;throw; }
        return session;
    } catch (...) {
        return core::fail(core::ErrorCode::failed,"Cannot start Android secondary window",std::current_exception());
    }
}
core::Result<void> close_android_secondary_window(const std::shared_ptr<AndroidSecondaryWindowSession>& session) {
    try {
        auto state=session->state;JniScope scope(state->vm);auto* env=scope.env;
        jobject local=nullptr;
        {
            std::lock_guard lock(state->mutex);
            if (state->closed) return {};
            local=env->NewLocalRef(state->java_session);scope.check();
        }
        if (!local) return core::fail(core::ErrorCode::closed,"Android window session has retired");
        auto type=env->GetObjectClass(local);scope.check();
        auto close=env->GetMethodID(type,"close","()V");scope.check();
        env->CallVoidMethod(local,close);scope.check();return {};
    } catch (...) {
        return core::fail(core::ErrorCode::failed,"Cannot close Android secondary window",std::current_exception());
    }
}
} // namespace ii::gui
