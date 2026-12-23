#pragma once
#include <iiGUI/Host.h>
#include <atomic>
#include <iiSDKCore/Runtime/TaskScope.h>
#include <mutex>

namespace ii::gui::detail {
struct DispatchState final {
    explicit DispatchState(std::size_t capacity, runtime::EventLoop* external = nullptr)
        : owned_loop(external ? nullptr : std::make_unique<runtime::EventLoop>(capacity)),
          loop(external ? *external : *owned_loop) {}
    std::unique_ptr<runtime::EventLoop> owned_loop;
    runtime::EventLoop& loop;
    std::atomic<bool> accepting{true};
    runtime::TaskScope tasks;
    std::mutex token_mutex;
    std::vector<runtime::TaskToken> tokens;
    std::unique_ptr<runtime::HostLoop> host;
    runtime::HostLoopStats last_host_stats;
    template<class Wake> void connect(Wake wake,runtime::HostLoopOptions options={}) {
        host=std::make_unique<runtime::HostLoop>(loop,std::move(wake),options);
    }
    core::Result<void> disconnect() {
        if (!host) return {};
        auto closed=host->close();
        last_host_stats=host->stats();
        host.reset();
        return closed;
    }
    runtime::HostLoopStats host_stats() const { return host ? host->stats() : last_host_stats; }
    runtime::Submission track(runtime::Submission submitted){
        if(!submitted)return submitted;
        std::unique_lock lock(token_mutex);
        if(!accepting.load(std::memory_order_acquire)){lock.unlock();(void)submitted.token.cancel();return {{},runtime::SubmitError::stopped};}
        std::erase_if(tokens,[](const auto& token){return !token.pending();});tokens.push_back(submitted.token);return submitted;
    }
    void retire(){
        accepting.store(false,std::memory_order_release);tasks.request_close();
        std::vector<runtime::TaskToken> retired;{std::lock_guard lock(token_mutex);retired.swap(tokens);}
        for(const auto& token:retired)(void)token.cancel();
    }
};

// Reserve delivery before publishing a child. The native close callback can
// then wake its existing slot even when input has filled the parent's loop.
// All calls except cancellation are serialized by the host owner thread.
inline core::Result<void> reserve_child_close(const std::shared_ptr<DispatchState>& parent,
                                              runtime::Task& closed) {
    if (!closed) return {};
    if (!parent->accepting.load()) return core::fail(core::ErrorCode::closed,"Parent host retired");
    // Before the wake, discarding the wrapper rolls back an unshown window.
    // After the wake, the parent owns cancellation until delivery starts.
    struct Lease final {
        runtime::TaskToken token;
        bool signaled=false;
        ~Lease() { if (!signaled) (void)token.cancel(); }
    };
    try {
        auto lease=std::make_shared<Lease>();
        auto token=std::make_shared<runtime::TaskToken>();
        auto sender=parent->loop.sender();
        auto delivery=sender.on_signal([weak=std::weak_ptr(parent),token,callback=closed]() mutable {
            (void)token->cancel(); // Retire this reusable signal after its first invocation.
            if (auto owner=weak.lock(); owner && owner->accepting.load())
                (void)owner->tasks.run(std::move(callback));
        });
        if (!delivery)
            return core::fail(delivery.error==runtime::SubmitError::full ? core::ErrorCode::full :
                              core::ErrorCode::closed,"Cannot reserve secondary window close notification");
        *token=lease->token=delivery.token;
        if (!parent->track(delivery)) return core::fail(core::ErrorCode::closed,"Parent host retired");
        closed=[lease,sender] {
            if (!lease->signaled) lease->signaled=sender.signal(lease->token,runtime::Clock::now());
        };
        return {};
    } catch (...) {
        return core::fail(core::ErrorCode::failed,"Cannot prepare secondary window notification",std::current_exception());
    }
}
} // namespace ii::gui::detail
