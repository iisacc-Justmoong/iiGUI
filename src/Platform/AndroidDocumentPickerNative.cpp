#include <iiGUI/AndroidDocumentPicker.h>
#include <iiSDKCore/Core/Text/Text.h>
#include <jni.h>
#include <memory>
#include <stdexcept>
#include <utility>

namespace ii::gui {
namespace {
// Only the Java request owns this allocation after start. Its atomic token is
// consumed exactly once on completion or Activity retirement; there is no
// global native registry and late worker results cannot reuse the token.
struct Pending final { AndroidDocumentCompletion completion; };

std::string read_string(JNIEnv* env, jstring value) {
    if (!value) return {};
    const auto length = env->GetStringLength(value);
    if (length < 0 || length > 131072) throw std::runtime_error("Android result string exceeds its budget");
    const auto* chars = env->GetStringChars(value, nullptr);
    if (!chars) throw std::runtime_error("Cannot read Android result string");
    auto text = core::to_utf8(std::u16string_view(reinterpret_cast<const char16_t*>(chars), std::size_t(length)));
    env->ReleaseStringChars(value, chars);
    if (!text) throw std::runtime_error("Android result is not valid Unicode");
    return std::move(*text);
}
void JNICALL completed(JNIEnv* env, jclass, jlong token, jobjectArray uris, jobjectArray paths,
                       jintArray grants, jboolean canceled, jstring failure) noexcept {
    std::unique_ptr<Pending> pending(reinterpret_cast<Pending*>(static_cast<std::uintptr_t>(token)));
    if (!pending) return;
    core::Result<AndroidDocumentSelection> result = core::fail(core::ErrorCode::failed, "Android document selection failed");
    try {
        const auto error = read_string(env, failure);
        if (!error.empty()) result = core::fail(core::ErrorCode::failed, error);
        else if (canceled) result = AndroidDocumentSelection{.canceled=true,.entries={}};
        else {
            if (!uris || !paths || !grants) throw std::runtime_error("Android document selection is incomplete");
            const auto count = env->GetArrayLength(uris);
            if (count < 1 || count > 256 || env->GetArrayLength(paths) != count || env->GetArrayLength(grants) != count)
                throw std::runtime_error("Android document selection has an invalid size");
            std::vector<jint> flags(std::size_t(count), 0);
            env->GetIntArrayRegion(grants, 0, count, flags.data());
            if (env->ExceptionCheck()) throw std::runtime_error("Cannot read Android document grants");
            AndroidDocumentSelection selection;
            selection.entries.reserve(std::size_t(count));
            for (jsize i = 0; i < count; ++i) {
                auto uri = static_cast<jstring>(env->GetObjectArrayElement(uris, i));
                auto path = static_cast<jstring>(env->GetObjectArrayElement(paths, i));
                auto uri_value = read_string(env, uri), path_value = read_string(env, path);
                if (uri) env->DeleteLocalRef(uri);
                if (path) env->DeleteLocalRef(path);
                if (!uri_value.starts_with("content://")) throw std::runtime_error("Android provider returned an invalid URI");
                const auto flags_value = flags[std::size_t(i)];
                selection.entries.push_back({std::move(uri_value), std::move(path_value), bool(flags_value & 1),
                                             bool(flags_value & 2), bool(flags_value & 4)});
            }
            result = std::move(selection);
        }
    } catch (...) {
        if (env->ExceptionCheck()) env->ExceptionClear();
        result = core::fail(core::ErrorCode::failed, "Invalid Android document result", std::current_exception());
    }
    auto call = std::move(pending->completion);
    pending.reset();
    if (call) try { call(std::move(result)); } catch (...) {}
}

class JniScope final {
    JavaVM* vm_;
    bool attached_ = false;
public:
    JNIEnv* env = nullptr;
    explicit JniScope(JavaVM* vm):vm_(vm) {
        const auto result = vm_->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6);
        if (result == JNI_EDETACHED) {
            if (vm_->AttachCurrentThread(&env, nullptr) != JNI_OK) throw std::runtime_error("Cannot attach Android picker thread");
            attached_ = true;
        } else if (result != JNI_OK) throw std::runtime_error("Cannot access the Android VM");
        if (env->PushLocalFrame(32) < 0) {
            if (env->ExceptionCheck()) env->ExceptionClear();
            if (attached_) vm_->DetachCurrentThread();
            throw std::runtime_error("Cannot allocate Android picker references");
        }
    }
    ~JniScope() { if (env->ExceptionCheck()) env->ExceptionClear(); env->PopLocalFrame(nullptr); if (attached_) vm_->DetachCurrentThread(); }
    void check() { if (env->ExceptionCheck()) { env->ExceptionClear(); throw std::runtime_error("Android picker bridge failed"); } }
    jstring string(std::string_view input) {
        auto utf16 = core::to_utf16(input);
        if (!utf16) throw std::invalid_argument("Android picker text is not valid UTF-8");
        auto result = env->NewString(reinterpret_cast<const jchar*>(utf16->data()), jsize(utf16->size()));
        check();if (!result) throw std::runtime_error("Cannot allocate Android picker text");return result;
    }
};
}
core::Result<void> start_android_document_picker(AndroidDocumentRequest request, AndroidDocumentCompletion completion) {
    try {
        JniScope scope(static_cast<JavaVM*>(request.java_vm));
        auto* env = scope.env;
        auto activity = static_cast<jobject>(request.activity);
        auto context = env->FindClass("android/content/Context");scope.check();
        auto get_loader = env->GetMethodID(context, "getClassLoader", "()Ljava/lang/ClassLoader;");scope.check();
        auto loader = env->CallObjectMethod(activity, get_loader);scope.check();
        auto loader_class = env->FindClass("java/lang/ClassLoader");scope.check();
        auto load = env->GetMethodID(loader_class, "loadClass", "(Ljava/lang/String;)Ljava/lang/Class;");scope.check();
        auto bridge = static_cast<jclass>(env->CallObjectMethod(loader, load, scope.string("com.iisacc.iigui.AndroidDocumentPickerBridge")));scope.check();
        if (!bridge) throw std::runtime_error("Android document picker bridge is missing from the application");
        JNINativeMethod methods[] = {{const_cast<char*>("nativeComplete"),
            const_cast<char*>("(J[Ljava/lang/String;[Ljava/lang/String;[IZLjava/lang/String;)V"), reinterpret_cast<void*>(&completed)}};
        if (env->RegisterNatives(bridge, methods, 1) != JNI_OK) { scope.check(); throw std::runtime_error("Cannot register Android document picker callback"); }
        auto start = env->GetStaticMethodID(bridge, "start", "(Landroid/app/Activity;JILjava/lang/String;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;Ljava/lang/String;ZJZ)V");scope.check();
        auto mime = scope.string(request.mime_type), name = scope.string(request.suggested_filename), directory = scope.string(request.temporary_directory);
        auto title=scope.string(request.title),initial=scope.string(request.initial_uri);
        auto pending = std::make_unique<Pending>(Pending{std::move(completion)});
        const auto token = static_cast<jlong>(reinterpret_cast<std::uintptr_t>(pending.get()));
        // Java posts the request exactly once; once accepted it owns the token.
        // The UI thread can run the posted callback before JNI returns. Transfer
        // the token first; only a failed post leaves it in native ownership.
        auto* transferred=pending.release();
        env->CallStaticVoidMethod(bridge, start, activity, token, jint(request.mode), mime, name, directory,title,initial,
                                  jboolean(request.multiple), jlong(request.maximum_copy_bytes), jboolean(request.persist_permission));
        try { scope.check(); } catch (...) { delete transferred;throw; }
        return {};
    } catch (...) {
        return core::fail(core::ErrorCode::failed, "Cannot start Android document picker", std::current_exception());
    }
}
} // namespace ii::gui
