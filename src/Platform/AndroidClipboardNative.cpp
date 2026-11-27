#include <iiGUI/CanvasClipboard.h>
#include <iiSDKCore/Core/Text/Text.h>
#include "ClipboardMimeMap.h"
#include <jni.h>
#include <algorithm>
#include <limits>
#include <stdexcept>
#include <utility>

namespace ii::gui {
namespace {
// This scope borrows the caller's VM and Activity; it owns only JNI local
// references and attaches a non-Java caller for the duration of this operation.
class ClipboardJni final {
    JavaVM* vm_;bool attached_=false;
public:
    JNIEnv* env=nullptr;
    explicit ClipboardJni(JavaVM* vm):vm_(vm){
        auto status=vm_->GetEnv(reinterpret_cast<void**>(&env),JNI_VERSION_1_6);
        if(status==JNI_EDETACHED){if(vm_->AttachCurrentThread(&env,nullptr)!=JNI_OK)throw std::runtime_error("Cannot attach clipboard thread");attached_=true;}
        else if(status!=JNI_OK)throw std::runtime_error("Cannot access Android VM");
        if(env->PushLocalFrame(48)<0){if(env->ExceptionCheck())env->ExceptionClear();if(attached_)vm_->DetachCurrentThread();throw std::runtime_error("Cannot allocate JNI references");}
    }
    ~ClipboardJni(){if(env->ExceptionCheck())env->ExceptionClear();env->PopLocalFrame(nullptr);if(attached_)vm_->DetachCurrentThread();}
    void check(){if(env->ExceptionCheck()){env->ExceptionClear();throw std::runtime_error("Android clipboard bridge failed");}}
    jstring text(std::string_view value){
        auto converted=core::to_utf16(value);if(!converted||converted->size()>std::size_t((std::numeric_limits<jsize>::max)()))throw std::invalid_argument("Invalid clipboard text");
        auto result=env->NewString(reinterpret_cast<const jchar*>(converted->data()),jsize(converted->size()));check();
        if(!result)throw std::runtime_error("Cannot allocate clipboard string");return result;
    }
    std::string text(jstring value){
        if(!value)throw std::invalid_argument("Null clipboard format");const auto size=env->GetStringLength(value);
        if(size<1||size>160)throw std::length_error("Invalid clipboard format length");
        const auto* chars=env->GetStringChars(value,nullptr);check();if(!chars)throw std::bad_alloc();
        auto converted=core::to_utf8(std::u16string_view(reinterpret_cast<const char16_t*>(chars),std::size_t(size)));
        env->ReleaseStringChars(value,chars);if(!converted)throw std::invalid_argument("Invalid clipboard format");return std::move(*converted);
    }
    jclass bridge(jobject activity){
        auto context=env->FindClass("android/content/Context");check();
        auto get_loader=env->GetMethodID(context,"getClassLoader","()Ljava/lang/ClassLoader;");check();
        auto loader=env->CallObjectMethod(activity,get_loader);check();
        auto loader_class=env->FindClass("java/lang/ClassLoader");check();
        auto load=env->GetMethodID(loader_class,"loadClass","(Ljava/lang/String;)Ljava/lang/Class;");check();
        auto result=static_cast<jclass>(env->CallObjectMethod(loader,load,text("com.iisacc.iigui.AndroidClipboardBridge")));check();
        if(!result)throw std::runtime_error("Android clipboard bridge is unavailable");return result;
    }
    jobjectArray names(const std::vector<std::string>& values){
        auto string_class=env->FindClass("java/lang/String");check();
        auto array=env->NewObjectArray(jsize(values.size()),string_class,nullptr);check();
        if(!array)throw std::bad_alloc();
        for(std::size_t i=0;i<values.size();++i){auto value=text(values[i]);env->SetObjectArrayElement(array,jsize(i),value);env->DeleteLocalRef(value);check();}
        return array;
    }
};
bool valid_endpoint(const AndroidClipboardEndpoint* value){return value&&value->java_vm&&value->activity;}
}
core::Result<MultiFormatClipboardData> read_multiformat_pasteboard(void* raw,const std::vector<std::string>& requested){
    auto* endpoint=static_cast<AndroidClipboardEndpoint*>(raw);
    if(!valid_endpoint(endpoint))return core::fail(core::ErrorCode::invalid_argument,"Android clipboard endpoint is required");
    if(auto valid=detail::clipboard_mime_decode({},requested);!valid)return std::unexpected(valid.error());
    try{
        std::vector<std::string> names{"text/plain;charset=utf-8","text/plain","text/uri-list","image/png","image/tiff","image/jpeg","image/bmp"};
        for(const auto& name:requested)if(std::ranges::find(names,name)==names.end())names.push_back(name);
        ClipboardJni jni(static_cast<JavaVM*>(endpoint->java_vm));auto* env=jni.env;
        auto type=jni.bridge(static_cast<jobject>(endpoint->activity));
        auto read=env->GetStaticMethodID(type,"read","(Landroid/app/Activity;[Ljava/lang/String;)Lcom/iisacc/iigui/AndroidClipboardBridge$Result;");jni.check();
        auto result=env->CallStaticObjectMethod(type,read,static_cast<jobject>(endpoint->activity),jni.names(names));jni.check();
        if(!result)throw std::runtime_error("Android clipboard returned no result");
        auto result_type=env->GetObjectClass(result);jni.check();
        auto name_field=env->GetFieldID(result_type,"types","[Ljava/lang/String;");jni.check();
        auto data_field=env->GetFieldID(result_type,"data","[[B");jni.check();
        auto type_array=static_cast<jobjectArray>(env->GetObjectField(result,name_field));
        auto data_array=static_cast<jobjectArray>(env->GetObjectField(result,data_field));jni.check();
        if(!type_array||!data_array)throw std::runtime_error("Android clipboard result is incomplete");
        const auto count=env->GetArrayLength(type_array);
        if(count<0||count>40||env->GetArrayLength(data_array)!=count)throw std::length_error("Invalid clipboard result count");
        detail::ClipboardMimeMap values;std::size_t total=0;constexpr std::size_t budget=std::size_t{288}*1024*1024;
        for(jsize i=0;i<count;++i){
            auto name=static_cast<jstring>(env->GetObjectArrayElement(type_array,i));
            auto bytes=static_cast<jbyteArray>(env->GetObjectArrayElement(data_array,i));jni.check();
            auto mime=jni.text(name);if(!bytes)throw std::invalid_argument("Clipboard bytes are missing");
            const auto size=env->GetArrayLength(bytes);
            if(size<0||std::size_t(size)>maximum_clipboard_text_bytes||std::size_t(size)>budget-total)throw std::length_error("Android clipboard exceeds its budget");
            std::vector<std::uint8_t> data(std::size_t(size),0);
            if(size)env->GetByteArrayRegion(bytes,0,size,reinterpret_cast<jbyte*>(data.data()));jni.check();
            total+=std::size_t(size);if(!values.emplace(std::move(mime),std::move(data)).second)throw std::invalid_argument("Duplicate clipboard format");
            env->DeleteLocalRef(name);env->DeleteLocalRef(bytes);
        }
        return detail::clipboard_mime_decode(values,requested);
    }catch(...){return core::fail(core::ErrorCode::failed,"Cannot read Android clipboard formats",std::current_exception());}
}
core::Result<void> write_multiformat_pasteboard(void* raw,const MultiFormatClipboardData& payload){
    auto* endpoint=static_cast<AndroidClipboardEndpoint*>(raw);
    if(!valid_endpoint(endpoint)||endpoint->authority.empty()||endpoint->staging_directory.empty()||endpoint->staging_directory.front()!='/')
        return core::fail(core::ErrorCode::invalid_argument,"Android clipboard authority and private staging directory are required");
    auto encoded=detail::clipboard_mime_encode(payload);if(!encoded)return std::unexpected(encoded.error());
    try{
        ClipboardJni jni(static_cast<JavaVM*>(endpoint->java_vm));auto* env=jni.env;
        auto type=jni.bridge(static_cast<jobject>(endpoint->activity));
        auto write=env->GetStaticMethodID(type,"write","(Landroid/app/Activity;Ljava/lang/String;Ljava/lang/String;[Ljava/lang/String;[[B)V");jni.check();
        std::vector<std::string> names;names.reserve(encoded->size());for(const auto& [name,data]:*encoded)names.push_back(name);
        auto name_array=jni.names(names);auto bytes_type=env->FindClass("[B");jni.check();
        auto arrays=env->NewObjectArray(jsize(names.size()),bytes_type,nullptr);jni.check();if(!arrays)throw std::bad_alloc();
        std::size_t index=0;
        for(const auto& [name,data]:*encoded){
            if(data.size()>std::size_t((std::numeric_limits<jsize>::max)()))throw std::length_error("Android clipboard representation is too large");
            auto bytes=env->NewByteArray(jsize(data.size()));jni.check();if(!bytes)throw std::bad_alloc();
            if(!data.empty())env->SetByteArrayRegion(bytes,0,jsize(data.size()),reinterpret_cast<const jbyte*>(data.data()));
            env->SetObjectArrayElement(arrays,jsize(index++),bytes);env->DeleteLocalRef(bytes);jni.check();
        }
        env->CallStaticVoidMethod(type,write,static_cast<jobject>(endpoint->activity),jni.text(endpoint->authority),
                                  jni.text(endpoint->staging_directory),name_array,arrays);jni.check();return {};
    }catch(...){return core::fail(core::ErrorCode::failed,"Cannot write Android clipboard formats",std::current_exception());}
}
} // namespace ii::gui
