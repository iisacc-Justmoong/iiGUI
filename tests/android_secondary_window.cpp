#include <iiGUI/AndroidSecondaryWindowHost.h>
#include "../src/Platform/AndroidSecondaryEvents.h"
#include <chrono>
#include <future>
#include <thread>
#include <stdexcept>

namespace {
using namespace ii::gui;
void check(bool condition, const char* message) { if (!condition) throw std::runtime_error(message); }
void run() {
    AndroidSecondaryWindowHost host;
    AndroidSecondaryWindowRequest request;
    auto callback=[](const AndroidSecondaryWindowEvent&) {};
    check(!host.execute(request,callback),"Activity and VM are mandatory");
    request.java_vm=reinterpret_cast<void*>(1);request.activity=reinterpret_cast<void*>(2);
    check(!host.execute(request,{}),"Window events require a receiver");
    request.kind=AndroidSecondaryWindowKind::external_display;request.display_id=-1;
    check(!host.execute(request,callback),"External display requires an explicit display identifier");
    request.kind=AndroidSecondaryWindowKind::activity;request.width=-1;
    check(!host.execute(request,callback),"Negative dimensions are invalid");
    request.operation=AndroidSecondaryWindowOperation::close;
    check(!host.execute(request,{}),"Closing requires an existing session");

    using namespace ii::gui::detail;
    AndroidSecondaryQueue queue;
    AndroidSecondaryWindowEvent destroyed;destroyed.kind=AndroidSecondaryWindowEventKind::surface_destroyed;
    auto entry=enqueue_android_secondary(queue,destroyed,8);
    check(entry.accepted && bool(entry.fence),"Surface destruction requires an owner-thread acknowledgment");
    std::promise<void> started;auto ready=started.get_future();
    std::promise<void> finished;auto completion=finished.get_future();
    std::thread worker([&]{started.set_value();wait_android_secondary_fence(entry.fence);finished.set_value();});
    ready.wait();check(completion.wait_for(std::chrono::milliseconds(10))==std::future_status::timeout,
                       "The surface cannot retire before rendering is stopped");
    auto events=take_android_secondary(queue);
    check(events.size()==1 && events.front().value.kind==AndroidSecondaryWindowEventKind::surface_destroyed,
          "The owner receives the surface retirement");
    finish_android_secondary_fence(events.front().fence);worker.join();
    check(completion.wait_for(std::chrono::milliseconds(0))==std::future_status::ready,"Retirement releases the UI thread");
    AndroidSecondaryWindowEvent pointer;pointer.kind=AndroidSecondaryWindowEventKind::pointer;
    check(enqueue_android_secondary(queue,pointer,1).accepted,"The first input frame is accepted");
    check(enqueue_android_secondary(queue,pointer,1).accepted,"Input overload schedules an error");
    check(enqueue_android_secondary(queue,pointer,1).accepted,"Repeated overload does not grow the queue");
    events=retire_android_secondary(queue);
    check(events.size()==2 && events.back().value.kind==AndroidSecondaryWindowEventKind::error,
          "Input overflow produces one failure rather than losing releases silently");
    check(!enqueue_android_secondary(queue,pointer,1).accepted,"Retired windows reject late input");
}
}
int main() { run(); }
