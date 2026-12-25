#include "../src/Widgets/WidgetState.h"
#include "../src/Core/DispatchState.h"
#include "../src/Widgets/WidgetSurface.h"

#include <iostream>
#include <memory>
#include <stdexcept>

using namespace ii::gui;
using namespace ii::gui::detail;
namespace {
void check(bool value, const char* message) { if (!value) throw std::runtime_error(message); }
void good(ii::core::Result<void> result) { if (!result) throw std::runtime_error(result.error().message); }

struct Observed final { int invalidations = 0, flushes = 0, destroyed = 0; };
struct Surface final : WidgetSurface {
    explicit Surface(std::shared_ptr<Observed> value) : state(std::move(value)) {}
    ~Surface() override { ++state->destroyed; }
    void invalidate() override { ++state->invalidations; }
    void accessibility_changed() override {}
    void accessibility_value_changed(std::string_view) override {}
    void set_frame_paced(bool) override {}
    void flush() override { ++state->flushes; }
    Size size() const override { return {200, 100}; }
    double backing_scale() const override { return 1; }
    std::string resolve_font_family(std::string_view value) const override { return std::string(value); }
    GraphicsInfo info() override { return {}; }
    PixelBuffer capture() override { return {}; }
    bool native_event(const void*) override { return false; }
#if defined(_WIN32)
    std::optional<std::intptr_t> native_result(const void*) override { return {}; }
#endif
    std::shared_ptr<Observed> state;
};
}
int main() {
    try {
        // Child close must survive a parent whose remaining capacity is
        // consumed by normal input, and must never destroy a child inline.
        auto parent=std::make_shared<DispatchState>(2);
        int closed=0;
        ii::runtime::Task close=[&]{++closed;};
        good(reserve_child_close(parent,close));
        auto occupied=parent->loop.post([]{});
        check(bool(occupied)&&parent->loop.post([]{}).error==ii::runtime::SubmitError::full,
              "Close notification did not reserve bounded capacity");
        ii::runtime::Task other=[]{};
        auto refused=reserve_child_close(parent,other);
        check(!refused&&refused.error().code==ii::core::ErrorCode::full,
              "An additional window was admitted without capacity");
        close();close();close={};
        check(!closed&&parent->loop.state()==ii::runtime::LoopState::ready,"Child close stopped the parent");
        check(parent->loop.poll()==2&&closed==1&&!parent->loop.stats().pending,"Child close was not delivered once");
        good(reserve_child_close(parent,other));
        other={};
        check(!parent->loop.stats().pending,"Opening rollback leaked a slot");
        other=[&]{++closed;};
        good(reserve_child_close(parent,other));
        other();
        parent->retire();
        check(!parent->loop.poll()&&closed==1&&!parent->loop.stats().pending,"Retired parent delivered stale close");
        auto observed=std::make_shared<Observed>();
        auto tree=std::make_shared<WidgetState>([](ii::runtime::Task task){task();});
        good(tree->construct([](WidgetBuilder& b) -> ii::core::Result<void> {
            auto root=b.vstack({},"root"); if(!root)return std::unexpected(root.error());
            auto label=b.label(*root,"label",{.text="Before"});
            return label ? ii::core::Result<void>{} : std::unexpected(label.error());
        }));
        ii::runtime::EventLoop loop(4);
        WidgetSurfaceCallbacks native;
        int calls=0;
        good(tree->attach(nullptr, [&](void*, WidgetSurfaceCallbacks callbacks) -> std::unique_ptr<WidgetSurface> {
            check(bool(callbacks.frame) && bool(callbacks.input), "Surface received no frame or input callback");
            native=std::move(callbacks); ++calls; return std::make_unique<Surface>(observed);
        }));
        check(calls==1 && observed->flushes==1, "Explicit surface factory was not used exactly once");
        auto label=tree->find("label"); check(bool(label), "Label missing");
        good(label->set_text("After")); check(observed->invalidations>0, "Surface did not receive invalidation");
        // Use the native surface ingress, including its exception boundary.
        // Each press submits distinct work. A rejected press must not replay.
        int accepted=0, rejected=0, completed=0;
        auto root=tree->find("root");
        check(bool(root),"Missing root");
        good(root->set_input_handler([&](const WidgetInput& e)->ii::core::Result<bool>{
            if(e.kind!=WidgetInputKind::pointer_down)return false;
            auto submission=loop.post([&]{++completed;});
            if(submission){++accepted;return true;}
            check(submission.error==ii::runtime::SubmitError::full,"Unexpected submission failure");
            ++rejected;
            return ii::core::fail(ii::core::ErrorCode::full,"Input work queue full");
        }));
        const auto press=[&]{
            native.input({.kind=WidgetInputKind::pointer_down,.x=5,.y=5,.buttons=1});
            native.input({.kind=WidgetInputKind::pointer_up,.x=5,.y=5});
        };
        for(int i=0;i<4096;++i)press();
        check(accepted==4&&rejected==4092&&loop.stats().rejected==4092,"Unexpected admission counts");
        check(loop.poll()==4&&completed==4,"Accepted input was lost");
        press();
        check(loop.poll()==1&&completed==5&&loop.state()==ii::runtime::LoopState::ready,
              "Input did not recover after saturation");
        good(root->set_input_handler([](const WidgetInput&)->ii::core::Result<bool>{
            return ii::core::fail(ii::core::ErrorCode::failed,"Non-capacity input error");
        }));
        bool propagated=false;
        try{press();}catch(const std::runtime_error&){propagated=true;}
        check(propagated,"Unrelated input failure was hidden");
        tree->close(); check(observed->destroyed==1, "Closing the tree did not destroy its surface");

        // The OS-facing route has a diagnostic channel. The same error
        // must be inspectable without crossing the void native callback.
        WidgetFrameHooks hooks;
        hooks.events=[&]()->ii::core::Result<ii::runtime::EventLoop*>{return &loop;};
        tree=std::make_shared<WidgetState>([](ii::runtime::Task task){task();},WidgetAppearance{},std::move(hooks));
        good(tree->construct([](WidgetBuilder& b)->ii::core::Result<void>{
            auto root=b.vstack({},"root");if(!root)return std::unexpected(root.error());
            auto label=b.label(*root,"label",{.text="Hosted"});
            return label ? ii::core::Result<void>{} : std::unexpected(label.error());
        }));
        good(tree->attach(nullptr,[&](void*,WidgetSurfaceCallbacks callbacks)->std::unique_ptr<WidgetSurface>{
            native=std::move(callbacks);return std::make_unique<Surface>(observed);
        }));
        auto hosted=tree->find("root");
        check(bool(hosted),"Hosted root unavailable");
        unsigned downs=0;
        good(hosted->set_input_handler([&](const WidgetInput& e)->ii::core::Result<bool>{
            if(e.kind!=WidgetInputKind::pointer_down)return false;
            if(++downs==1)return ii::core::fail(ii::core::ErrorCode::failed,"Hosted input failure");
            return true;
        }));
        press();press();
        check(downs==2 && loop.failure_count()==1 && loop.take_failure(),
              "Hosted input failure escaped, disappeared or blocked the next press");
        tree->close();
        return 0;
    } catch(const std::exception& error) { std::cerr << error.what() << '\n'; return 1; }
}
