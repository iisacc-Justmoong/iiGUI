#include <iiGUI/Host.h>
#include "../src/Core/DispatchState.h"
#include <iiGUI/Presentation.h>
#include <iiGUI/WidgetState.h>
#include <iiSDKCore/Runtime/EventLoop.h>
#include <iostream>
#include <stdexcept>
#include <thread>

using namespace ii;
namespace {
void check(bool success, const char* message) {
    if (!success) throw std::runtime_error(message);
}
// None of these handles starts an OS host, display link or renderer.
void dialog_delivery() {
    runtime::EventLoop loop(1);
    auto endpoint=std::make_shared<gui::detail::DispatchState>(1,&loop);
    int calls=0;
    auto callback=[&](core::Result<gui::FileDialogSelection> selection) {
        if(selection && selection->paths==std::vector<std::string>{"ok"}) ++calls;
        throw std::runtime_error("picker receiver failed");
    };
    auto result=gui::detail::reserve_file_dialog(endpoint,callback);
    check(bool(result) && !loop.post([]{}),"picker did not reserve its one result slot");
    auto denied=gui::detail::reserve_file_dialog(endpoint,callback);
    check(!denied && denied.error().code==core::ErrorCode::full,"saturation admitted another picker");
    std::thread worker([finish=*result]{
        gui::FileDialogSelection selected;
        selected.paths={"ok"};
        finish(std::move(selected));
        finish(gui::FileDialogSelection{});
    });
    worker.join();
    check(calls==0,"picker ran on the native worker");
    loop.poll();
    check(calls==1 && loop.failure_count()==1 && !loop.stats().pending,
          "picker failed to deliver exactly once or retained its slot");
    {
        auto failed_open=gui::detail::reserve_file_dialog(endpoint,callback);
        check(bool(failed_open),"picker could not recover");
    }
    auto late=gui::detail::reserve_file_dialog(endpoint,callback);
    check(bool(late),"abandoning a picker did not free capacity");
    endpoint->retire();
    (*late)(gui::FileDialogSelection{});
    loop.poll();
    check(calls==1 && !loop.stats().pending,"late picker callback escaped retirement");
}
void native_events() {
    runtime::EventLoop loop(1);
    auto state=std::make_shared<gui::detail::DispatchState>(1,&loop);
    int calls=0;
    gui::HostCallbacks callbacks;
    callbacks.resized=[](auto){throw 3;};
    callbacks.close_requested=[]()->bool{throw std::runtime_error("veto unavailable");};
    callbacks.files_opened=[&](auto){if(++calls==1)throw std::runtime_error("one failed file");};
    auto safe=state->protect(std::move(callbacks));
    safe.resized({10,10});
    check(!safe.close_requested(),"failed veto permitted a close");
    safe.files_opened({"/one"});
    safe.files_opened({"/two"});
    check(calls==2 && loop.failure_count()==3 && bool(loop.take_failure()),"native failure diagnostics or next input lost");
    struct Native final { gui::detail::NativeRetirement<Native> retirement; };
    auto target=std::make_shared<Native>();
    auto& release=target->retirement;
    release.bind(target);
    std::weak_ptr<Native> weak=target;
    int wakes=0;
    release.arm([&]{++wakes;});
    check(bool(loop.post([]{})),"cannot fill queue");
    std::thread worker([handle=std::move(target)]() mutable { (void)handle->retirement.request(); handle.reset(); });
    worker.join();
    check(!weak.expired()&&release.requested()&&wakes==1,"full queue blocked owner retirement");
    auto keep=release.finish();
    check(keep && !release.requested(),"owner did not take the final pin");
    keep.reset();check(weak.expired(),"native retirement retained its own handle");
    loop.poll();
}
void pump() {
    runtime::EventLoop loop(4);
    gui::HostOptions options;
    options.event_loop = &loop;
    gui::Host host(options);
    const auto ui = host.executor();
    int completed = 0;
    check(bool(ui.post([] { throw std::runtime_error("bad UI input"); })), "first admission failed");
    check(bool(ui.post([&] { ++completed; })), "second admission failed");
    // Cold image loading can consume a complete default time slice.
    loop.poll({4,std::chrono::seconds(3)});
    loop.poll({4,std::chrono::seconds(3)});
    check(completed == 1 && loop.failure_count() == 1, "event failure escaped or suppressed the next task");
}
void host_release() {
    runtime::EventLoop loop(4);
    gui::HostOptions options;
    options.event_loop = &loop;
    auto host = std::make_unique<gui::Host>(options);
    auto ui = host->executor();
    int calls = 0;
    check(bool(ui.post([&] { ++calls; })), "idle host rejected task");
    std::thread worker([handle=std::move(host)]() mutable { handle.reset(); });
    worker.join();
    check(bool(loop.post([&] { calls += 10; })), "borrowed loop stopped");
    loop.poll();
    check(calls == 10 && !ui.post([]{}), "retired host delivered work");
}
void presentation_release() {
    runtime::EventLoop loop(4);
    auto source = std::make_unique<gui::PresentationStream>(
        [&](runtime::Task task) { return loop.post(std::move(task)); });
    int calls = 0;
    auto observer = source->observe([&](const auto&) { ++calls; });
    check(bool(observer) && bool(source->queued(runtime::Clock::now(), gui::GraphicsApi::metal)),
          "presentation setup failed");
    std::thread worker([handle=std::move(source)]() mutable { handle->close(); handle.reset(); });
    worker.join();
    loop.poll();
    check(calls == 0, "foreign retirement delivered an observer");
}
void tree_release() {
    auto tree = std::make_shared<gui::detail::WidgetState>([](runtime::Task task) { task(); });
    std::weak_ptr<gui::detail::WidgetState> weak = tree;
    std::thread worker([handle=std::move(tree)]() mutable { handle.reset(); });
    worker.join();
    check(weak.expired(), "headless tree retained");
}
}
int main(int argc, char** argv) {
    try {
        const std::string name = argc > 1 ? argv[1] : "";
        if (name == "pump") pump();
        else if (name == "native") native_events();
        else if (name == "dialog") dialog_delivery();
        else if (name == "host") host_release();
        else if (name == "presentation") presentation_release();
        else if (name == "tree") tree_release();
        else throw std::runtime_error("unknown case");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
