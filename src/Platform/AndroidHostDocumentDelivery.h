#pragma once

#include <iiGUI/AndroidDocumentPicker.h>
#include <memory>
#include <mutex>
#include <optional>

namespace ii::gui::detail {

// Shared only between a picker worker and the owning Host thread. The worker
// publishes data under the mutex; only the Host invokes the completion. Closing
// claims the completion first and leaves any late result with the worker so its
// newly created temporary files can be retired without touching caller data.
struct AndroidHostDocumentPending final {
    std::mutex mutex;
    bool retired=false;
    AndroidDocumentCompletion completion;
    std::optional<core::Result<AndroidDocumentSelection>> result;
    std::string directory;
};
struct AndroidHostDocumentDelivery final {
    AndroidDocumentCompletion completion;
    core::Result<AndroidDocumentSelection> result=AndroidDocumentSelection{.canceled=true};
    std::optional<core::Result<AndroidDocumentSelection>> abandoned;
    std::string directory;
};

[[nodiscard]] inline bool receive_android_host_document(
    const std::shared_ptr<AndroidHostDocumentPending>& pending,
    core::Result<AndroidDocumentSelection>& result) {
    std::lock_guard lock(pending->mutex);
    if (pending->retired || pending->result) return false;
    pending->result.emplace(std::move(result));
    return true;
}

[[nodiscard]] inline AndroidHostDocumentDelivery take_android_host_document(
    const std::shared_ptr<AndroidHostDocumentPending>& pending) {
    std::lock_guard lock(pending->mutex);
    AndroidHostDocumentDelivery delivery;
    if (pending->retired || !pending->result) return delivery;
    pending->retired=true;
    delivery.completion=std::move(pending->completion);
    delivery.directory=std::move(pending->directory);
    delivery.result=std::move(*pending->result);
    pending->result.reset();
    return delivery;
}

[[nodiscard]] inline AndroidHostDocumentDelivery cancel_android_host_document(
    const std::shared_ptr<AndroidHostDocumentPending>& pending) {
    std::lock_guard lock(pending->mutex);
    AndroidHostDocumentDelivery delivery;
    if (pending->retired) return delivery;
    pending->retired=true;
    delivery.completion=std::move(pending->completion);
    delivery.directory=pending->directory;
    delivery.abandoned=std::move(pending->result);
    pending->result.reset();
    return delivery;
}
} // namespace ii::gui::detail
