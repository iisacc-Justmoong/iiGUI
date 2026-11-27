#pragma once
#include <iiGUI/AndroidSecondaryWindowHost.h>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>

namespace ii::gui::detail {
// Surface destruction is acknowledged only after the owner has stopped all
// rendering. The UI producer may then return from surfaceDestroyed safely.
struct AndroidSecondaryFence final {std::mutex mutex;std::condition_variable changed;bool finished=false;};
struct AndroidSecondaryQueuedEvent final {AndroidSecondaryWindowEvent value;std::shared_ptr<AndroidSecondaryFence> fence;};
struct AndroidSecondaryQueue final {
    std::mutex mutex;
    std::deque<AndroidSecondaryQueuedEvent> pending;
    bool accepting=true,overflowed=false;
};
struct AndroidSecondaryAdmission final {bool accepted=false;std::shared_ptr<AndroidSecondaryFence> fence;};

// The caller supplies the queue and wakes its owner after successful admission.
// An overloaded input queue reports one terminal error instead of silently
// dropping an arbitrary release. Destruction fences are always retained.
[[nodiscard]] inline AndroidSecondaryAdmission enqueue_android_secondary(
    AndroidSecondaryQueue& queue,const AndroidSecondaryWindowEvent& value,std::size_t capacity=2048){
    auto fence=value.kind==AndroidSecondaryWindowEventKind::surface_destroyed?std::make_shared<AndroidSecondaryFence>():nullptr;
    std::lock_guard lock(queue.mutex);
    if(!queue.accepting)return {};
    if(queue.pending.size()>=capacity&&!fence){
        if(!queue.overflowed){
            AndroidSecondaryWindowEvent error;error.kind=AndroidSecondaryWindowEventKind::error;error.message="Android secondary input queue overflow";
            queue.pending.push_back({std::move(error),{}});queue.overflowed=true;
        }
    }else queue.pending.push_back({value,fence});
    return {true,std::move(fence)};
}
// Only the owner thread consumes events; the queue continues accepting input.
[[nodiscard]] inline std::deque<AndroidSecondaryQueuedEvent> take_android_secondary(AndroidSecondaryQueue& queue){
    std::lock_guard lock(queue.mutex);std::deque<AndroidSecondaryQueuedEvent> result;result.swap(queue.pending);return result;
}
// Stop admission before returning queued work to the retiring owner.
[[nodiscard]] inline std::deque<AndroidSecondaryQueuedEvent> retire_android_secondary(AndroidSecondaryQueue& queue){
    std::lock_guard lock(queue.mutex);queue.accepting=false;std::deque<AndroidSecondaryQueuedEvent> result;result.swap(queue.pending);return result;
}
inline void finish_android_secondary_fence(const std::shared_ptr<AndroidSecondaryFence>& fence)noexcept{
    if(!fence)return;{std::lock_guard lock(fence->mutex);fence->finished=true;}fence->changed.notify_all();
}
inline void wait_android_secondary_fence(const std::shared_ptr<AndroidSecondaryFence>& fence){
    if(!fence)return;std::unique_lock lock(fence->mutex);fence->changed.wait(lock,[&]{return fence->finished;});
}
}
