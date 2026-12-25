#pragma once
#include <iiGUI/Host.h>
#include <atomic>
#include <iiSDKCore/Runtime/TaskScope.h>
#include <mutex>
#include <optional>

namespace ii::gui::detail {
// Active native handles may be released by one of their own callbacks or
// by a worker. Hold the state until the owner's next native drain, even if
// its normal task queue is full. The wake object is independent of the
// public handle. All close/cleanup paths disarm the hold outside callbacks.
template<class Impl> class NativeRetirement final {
public:
    void bind(const std::shared_ptr<Impl>& value) { weak_=value; }
    std::shared_ptr<Impl> pin() const noexcept { return weak_.lock(); }
    void arm(std::function<void()> wake) {
        std::lock_guard lock(mutex_);
        wake_=std::move(wake);
    }
    bool request() noexcept {
        std::function<void()> wake;
        {
            std::lock_guard lock(mutex_);
            if(!wake_)return false;
            hold_=pin();
            wake.swap(wake_);
            requested_.store(true,std::memory_order_release);
        }
        try { wake(); } catch (...) {}
        return true;
    }
    bool requested()const noexcept{return requested_.load(std::memory_order_acquire);}
    // The returned pin lives in the owner cleanup stack until native links
    // and parent/child pointers have been detached.
    std::shared_ptr<Impl> finish() noexcept {
        std::function<void()> wake;
        std::shared_ptr<Impl> keep;
        {
            std::lock_guard lock(mutex_);
            wake.swap(wake_);
            keep.swap(hold_);
            requested_.store(false,std::memory_order_release);
        }
        return keep;
    }
private:
    std::weak_ptr<Impl> weak_;
    std::shared_ptr<Impl> hold_;
    std::atomic_bool requested_{false};
    std::function<void()> wake_;
    std::mutex mutex_;
};

struct DispatchState final {
    explicit DispatchState(std::size_t capacity, runtime::EventLoop* external = nullptr)
        : owned_loop(external ? nullptr : std::make_unique<runtime::EventLoop>(capacity)),
          loop(external ? *external : *owned_loop),producer(loop.sender()) {}
    std::unique_ptr<runtime::EventLoop> owned_loop;
    runtime::EventLoop& loop;
    runtime::EventLoop::Sender producer;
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
        try {
            std::erase_if(tokens,[](const auto& token){return !token.pending();});
            tokens.push_back(submitted.token);
            return submitted;
        } catch (...) {
            // Cancellation may release a capture that reenters this endpoint.
            // Never call it while holding the token registry lock.
            lock.unlock();
            (void)producer.report_failure(std::current_exception());
            if (submitted.token.cancel()) return {{},runtime::SubmitError::unavailable};
            // Work already running must not be reported as safe to retry.
            return submitted;
        }
    }
    // Recoverable native notifications have no Result channel. Preserve a
    // bounded diagnostic on the associated loop and keep lifecycle errors
    // (initialization, surface creation and shutdown) on the host's own path.
    template<class Work> void event(Work&& work) const noexcept {
        const auto sender=producer;
        try { std::forward<Work>(work)(); }
        catch (...) { (void)sender.report_failure(std::current_exception()); }
    }
    HostCallbacks protect(HostCallbacks callbacks) const {
        if(callbacks.resized) callbacks.resized=[sender=producer,call=std::move(callbacks.resized)](Size size){
            try { call(size); } catch (...) { (void)sender.report_failure(std::current_exception()); }
        };
        if(callbacks.files_opened) callbacks.files_opened=[sender=producer,call=std::move(callbacks.files_opened)](std::vector<std::string> paths){
            try { call(std::move(paths)); } catch (...) { (void)sender.report_failure(std::current_exception()); }
        };
        if(callbacks.close_requested) callbacks.close_requested=[sender=producer,call=std::move(callbacks.close_requested)]{
            try { return call(); } catch (...) {
                (void)sender.report_failure(std::current_exception());
                return false; // A failed confirmation never authorizes closing.
            }
        };
        return callbacks;
    }
    void retire(){
        accepting.store(false,std::memory_order_release);tasks.request_close();
        std::vector<runtime::TaskToken> retired;{std::lock_guard lock(token_mutex);retired.swap(tokens);}
        for(const auto& token:retired)(void)token.cancel();
    }
};

// Reserve before starting a native operation. The returned task can signal
// once from the platform thread, even if the owner queue has since filled.
// Dropping an unstarted operation releases its slot and callback captures.
inline core::Result<void> reserve_notification(const std::shared_ptr<DispatchState>& parent,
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
        auto sender=parent->producer;
        auto delivery=sender.on_signal([weak=std::weak_ptr(parent),token,callback=closed]() mutable {
            (void)token->cancel(); // Retire this reusable signal after its first invocation.
            if (auto owner=weak.lock(); owner && owner->accepting.load())
                (void)owner->tasks.run(std::move(callback));
        });
        if (!delivery)
            return core::fail(delivery.error==runtime::SubmitError::full ? core::ErrorCode::full :
                              core::ErrorCode::closed,"Cannot reserve native notification");
        *token=lease->token=delivery.token;
        if (!parent->track(delivery)) return core::fail(core::ErrorCode::closed,"Parent host retired");
        closed=[lease,sender] {
            if (!lease->signaled) lease->signaled=sender.signal(lease->token,runtime::Clock::now());
        };
        return {};
    } catch (...) {
        return core::fail(core::ErrorCode::failed,"Cannot prepare native notification",std::current_exception());
    }
}
inline core::Result<void> reserve_child_close(const std::shared_ptr<DispatchState>& parent,
                                              runtime::Task& closed) {
    return reserve_notification(parent,closed);
}

// Native picker backends only publish a result. The host slot owns the
// user callback, so cancellation revokes it even if a native reply arrives
// after shutdown. Signal synchronization publishes the moved result.
inline core::Result<FileDialogCompletion> reserve_file_dialog(
    const std::shared_ptr<DispatchState>& state, FileDialogCompletion completion) {
    if(!completion)return core::fail(core::ErrorCode::invalid_argument,"Missing file dialog receiver");
    struct Pending final {
        std::atomic_flag claimed{};
        std::optional<core::Result<FileDialogSelection>> result;
    };
    try {
        auto pending=std::make_shared<Pending>();
        runtime::Task notify=[pending,callback=std::move(completion)]()mutable{
            if(pending->result)callback(std::move(*pending->result));
        };
        if(auto reserved=reserve_notification(state,notify);!reserved)
            return std::unexpected(reserved.error());
        return FileDialogCompletion{[pending,notify=std::move(notify),sender=state->producer]
                                    (core::Result<FileDialogSelection> value)noexcept{
            if(pending->claimed.test_and_set(std::memory_order_acq_rel))return;
            try {
                pending->result.emplace(std::move(value));
                notify();
            } catch (...) {
                (void)sender.report_failure(std::current_exception());
            }
        }};
    } catch (...) {
        return core::fail(core::ErrorCode::failed,"Cannot prepare native file picker",std::current_exception());
    }
}
} // namespace ii::gui::detail
