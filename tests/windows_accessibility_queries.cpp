#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <oleacc.h>
#include "../src/Widgets/WindowsAccessibility.h"
#include "../src/Widgets/WidgetSurfaceNative.h"
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace {
using namespace ii::gui;
void check(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}
struct Window {
    HWND handle=CreateWindowExW(0,L"STATIC",L"iiGUI",WS_POPUP,0,0,300,200,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    ~Window() { if (handle) DestroyWindow(handle); }
};
struct Release { void operator()(IAccessible* object) const { object->Release(); } };
using Provider=std::unique_ptr<IAccessible,Release>;
Provider resolve(detail::WindowsAccessibility& bridge, HWND window) {
    MSG get{window,WM_GETOBJECT,0,OBJID_CLIENT};
    const auto response=bridge.result(&get);
    check(response && *response,"Missing WM_GETOBJECT result");
    IAccessible* root=nullptr;
    check(SUCCEEDED(ObjectFromLresult(*response,IID_IAccessible,get.wParam,reinterpret_cast<void**>(&root))) && root,
          "Windows could not unmarshal the root provider");
    return Provider(root);
}
void expect_name(IAccessible* root, const wchar_t* expected) {
    VARIANT first{};
    first.vt=VT_I4;
    first.lVal=1;
    BSTR value=nullptr;
    const auto hr=root->get_accName(first,&value);
    const bool ok=hr==S_OK && value && std::wstring_view(value,SysStringLen(value))==expected;
    SysFreeString(value);
    check(ok,"Unexpected name in the published widget tree");
}

#if defined(IIGUI_HEADLESS_WIDGET_TEST_API)
void editor_queries() {
    Window w;
    check(w.handle!=nullptr,"Cannot create a test editor host");
    WidgetSnapshot editor{};
    editor.kind=WidgetKind::input_field;
    editor.id="prompt";
    editor.attached=editor.focused=editor.enabled=editor.visible=editor.text_input=true;
    editor.caret_bounds={8,8,1,12};
    unsigned direct=0,walks=0;
    std::vector<std::string> committed;
    detail::WidgetSurfaceCallbacks callbacks;
    callbacks.accessibility=[&] { ++walks; return std::vector<WidgetSnapshot>{editor}; };
    callbacks.focused_editor=[&]() -> std::optional<WidgetSnapshot> {
        ++direct;
        if (editor.focused) return editor;
        return {};
    };
    callbacks.input=[&](WidgetInput input) {
        if (input.kind==WidgetInputKind::text) committed.push_back(std::move(input.text));
    };
    detail::NativeWidgetSurface surface(w.handle,callbacks,{},[]{});
    const auto initial=walks;
    auto type=[&](char16_t code) {
        MSG event{w.handle,WM_CHAR,WPARAM(code),0};
        check(surface.native_event(&event),"A UTF-16 message was dropped");
    };
    type(u'한');
    type(0xd83d);
    type(0xde00);
    type(0xd83d);
    editor.focused=false;
    type(0xde00);
    check(committed==std::vector<std::string>{"한","😀"},"Text crossed an editor change or failed UTF-16 conversion");
    std::cout<<"WM_CHAR direct editor queries: "<<direct<<", tree walks: "<<walks-initial<<'\n';
    check(direct>=5 && walks==initial,"WM_CHAR walked the widget tree despite a dedicated editor callback");
}
#endif
void run() {
    Window w;
    check(w.handle!=nullptr,"Cannot create a hidden test window");
    WidgetSnapshot action{};
    action.id="generate";
    action.kind=WidgetKind::button;
    action.attached=true;
    action.bounds=action.visual_bounds={0,0,120,24};
    action.text="Generate";
    unsigned reads=0;
    detail::WidgetSurfaceCallbacks callbacks;
    bool fail=false;
    detail::WindowsAccessibility* active=nullptr;
    unsigned reentries=0;
    callbacks.accessibility=[&] {
        ++reads;
        if (fail) throw std::runtime_error("Synthetic provider failure");
        if (reentries) { --reentries; active->invalidate(); }
        return std::vector<WidgetSnapshot>{action};
    };
    detail::WindowsAccessibility bridge(w.handle,callbacks);
    active=&bridge;
    auto first=resolve(bridge,w.handle);
    expect_name(first.get(),L"Generate");
    for (int iteration=0;iteration<24;++iteration)
        expect_name(resolve(bridge,w.handle).get(),L"Generate");
    std::cout<<"WM_GETOBJECT requests: 25, tree reads: "<<reads<<'\n';
    check(reads==1,"Repeated WM_GETOBJECT requests rebuilt the same accessibility tree");
    action.text="Generating";
    bridge.value_changed(action.id);
    expect_name(first.get(),L"Generating");
    expect_name(resolve(bridge,w.handle).get(),L"Generating");
    check(reads==2,"A value change was skipped or rebuilt twice");
    action.id="cancel";
    action.text="Cancel";
    bridge.structure_changed();
    expect_name(resolve(bridge,w.handle).get(),L"Cancel");
    check(reads==3,"Structure change did not replace the published tree exactly once");
    action.text="Retry";
    bridge.invalidate();
    bridge.invalidate();
    expect_name(resolve(bridge,w.handle).get(),L"Retry");
    expect_name(first.get(),L"Retry");
    check(reads==4,"Pre-paint invalidations were lost or replayed");
    MSG get{w.handle,WM_GETOBJECT,0,OBJID_CLIENT};
    fail=true;
    bridge.invalidate();
    check(bridge.result(&get).value_or(0)==0,"An unsuccessful refresh returned stale data");
    fail=false;
    action.text="Ready";
    expect_name(resolve(bridge,w.handle).get(),L"Ready");
    check(reads==6,"An unsuccessful provider read was cached");
    reentries=2;
    bridge.invalidate();
    expect_name(resolve(bridge,w.handle).get(),L"Ready");
    check(reads==8 && reentries==0,"Reentrant refresh was not bounded");
    action.text="Settled";
    expect_name(resolve(bridge,w.handle).get(),L"Settled");
    check(reads==9,"The final invalidation was lost");
    bridge.retire();
    check(bridge.result(&get).value_or(0)==0 && reads==9,"A retired surface was reactivated");
    LONG count=0;
    check(first->get_accChildCount(&count)==CO_E_OBJNOTCONNECTED,"A stale provider remained connected");
}
}
int main() {
    try {
        run();
#if defined(IIGUI_HEADLESS_WIDGET_TEST_API)
        editor_queries();
#endif
        return 0;
    }
    catch (const std::exception& error) { std::cerr<<error.what()<<'\n'; return 1; }
}
