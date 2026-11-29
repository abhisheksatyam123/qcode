#include <qcode/core/in_process_bus.h>
#include <qcode/core/event.h>

#include <algorithm>
#include <utility>

namespace qcode {
namespace bus {

BusRuntime::~BusRuntime() {
    {
        std::lock_guard<std::mutex> lock(queue_mutex_);
        queue_.clear();
        wake_callback_ = nullptr;
    }
    {
        std::lock_guard<std::mutex> lock(drain_callbacks_->mutex);
        drain_callbacks_->callbacks.clear();
    }
}

void BusRuntime::publish_impl(const std::string& type, std::any payload, std::type_index payload_tid) {
    EventEnvelope env{
        .type = type,
        .payload = std::move(payload),
        .payload_type = payload_tid,
    };
    Callback wake;
    {
        std::lock_guard<std::mutex> lock(queue_mutex_);
        const auto was_empty = queue_.empty();
        if (!coalesce_with_back(env)) {
            queue_.emplace_back(std::move(env));
        }
        if (was_empty && !queue_.empty()) {
            wake = wake_callback_;
        }
    }
    if (wake) wake();
}

bool BusRuntime::coalesce_with_back(EventEnvelope& event) {
    if (queue_.empty() || queue_.back().type != event.type) return false;

    using contract::MessageDelta;
    using contract::ReasoningDelta;
    if (event.type == MessageDelta::type) {
        auto* previous =
            std::any_cast<MessageDelta::Payload>(&queue_.back().payload);
        auto* incoming = std::any_cast<MessageDelta::Payload>(&event.payload);
        if (previous == nullptr || incoming == nullptr || previous->done ||
            incoming->done || previous->session_id != incoming->session_id) {
            return false;
        }
        previous->text += incoming->text;
        return true;
    }

    if (event.type == ReasoningDelta::type) {
        auto* previous =
            std::any_cast<ReasoningDelta::Payload>(&queue_.back().payload);
        auto* incoming = std::any_cast<ReasoningDelta::Payload>(&event.payload);
        if (previous == nullptr || incoming == nullptr || previous->done ||
            incoming->done || previous->session_id != incoming->session_id) {
            return false;
        }
        previous->text += incoming->text;
        if (!incoming->signature.empty()) {
            previous->signature = std::move(incoming->signature);
        }
        return true;
    }

    return false;
}

void BusRuntime::set_wake_callback(Callback callback) {
    std::lock_guard<std::mutex> lock(queue_mutex_);
    wake_callback_ = std::move(callback);
}

void BusRuntime::wake() {
    Callback wake;
    {
        std::lock_guard<std::mutex> lock(queue_mutex_);
        wake = wake_callback_;
    }
    if (wake) wake();
}

Subscription BusRuntime::on_drain_complete(Callback callback) {
    const auto id =
        next_drain_callback_id_.fetch_add(1, std::memory_order_relaxed);
    {
        std::lock_guard<std::mutex> lock(drain_callbacks_->mutex);
        drain_callbacks_->callbacks.emplace_back(id, std::move(callback));
    }
    // See subscribe_impl: the token only holds the registry weakly, so it is a
    // no-op when the bus (and with it the registry) is already gone.
    return Subscription([registry = std::weak_ptr<DrainRegistry>(drain_callbacks_), id]() {
        const auto live = registry.lock();
        if (!live) return;
        std::lock_guard<std::mutex> lock(live->mutex);
        const auto it = std::find_if(
            live->callbacks.begin(), live->callbacks.end(),
            [id](const auto& entry) { return entry.first == id; });
        if (it != live->callbacks.end()) live->callbacks.erase(it);
    });
}

void BusRuntime::notify_drain_complete() {
    std::vector<Callback> callbacks;
    {
        std::lock_guard<std::mutex> lock(drain_callbacks_->mutex);
        callbacks.reserve(drain_callbacks_->callbacks.size());
        for (const auto& [id, callback] : drain_callbacks_->callbacks) {
            static_cast<void>(id);
            callbacks.emplace_back(callback);
        }
    }
    for (const auto& callback : callbacks) callback();
}

Subscription BusRuntime::subscribe_impl(
    const std::string& type,
    std::type_index payload_tid,
    EventCallback callback)
{
    static_cast<void>(payload_tid);
    uint64_t id = next_sub_id_.fetch_add(1, std::memory_order_relaxed);

    {
        std::lock_guard<std::mutex> lock(subscribers_->mutex);
        subscribers_->subscribers[type].push_back({id, std::move(callback)});
    }

    // The token keeps the registry weakly: a Subscription that outlives the bus
    // must not touch the registry through a dangling `this` (heap-use-after-free
    // during session/static teardown). Locking the shared_ptr keeps the registry
    // alive while the entry is erased.
    return Subscription([registry = std::weak_ptr<SubscriberRegistry>(subscribers_), type, id]() {
        const auto live = registry.lock();
        if (!live) return;  // the bus is already gone: nothing to unregister
        std::lock_guard<std::mutex> lock(live->mutex);
        const auto it = live->subscribers.find(type);
        if (it == live->subscribers.end()) return;
        auto& vec = it->second;
        for (auto it2 = vec.begin(); it2 != vec.end(); ++it2) {
            if (it2->id == id) {
                vec.erase(it2);
                break;
            }
        }
    });
}

void BusRuntime::register_type(const std::string& type, std::type_index payload_tid) {
    std::lock_guard<std::mutex> lock(types_mutex_);
    types_[type] = {payload_tid};
}

size_t BusRuntime::drain() {
    size_t count = 0;
    constexpr size_t kMaxDrain = 1024;
    is_draining_.store(true, std::memory_order_release);

    try {
        while (count < kMaxDrain) {
            EventEnvelope env;
            {
                std::lock_guard<std::mutex> lock(queue_mutex_);
                if (queue_.empty()) break;
                env = std::move(queue_.front());
                queue_.pop_front();
            }

            // Collect subscribers under lock, invoke outside lock
            std::vector<SubscriberEntry> targets;
            {
                std::lock_guard<std::mutex> lock(subscribers_->mutex);
                auto it = subscribers_->subscribers.find(env.type);
                if (it != subscribers_->subscribers.end()) {
                    targets = it->second;
                }
                // Wildcard subscribers
                auto wit = subscribers_->subscribers.find("*");
                if (wit != subscribers_->subscribers.end()) {
                    for (const auto& sub : wit->second) {
                        targets.push_back(sub);
                    }
                }
            }

            for (const auto& sub : targets) {
                sub.callback(env);
            }
            ++count;
        }
    } catch (...) {
        is_draining_.store(false, std::memory_order_release);
        if (count > 0) notify_drain_complete();
        throw;
    }

    is_draining_.store(false, std::memory_order_release);
    if (count > 0) notify_drain_complete();
    Callback wake;
    {
        std::lock_guard<std::mutex> lock(queue_mutex_);
        if (!queue_.empty()) wake = wake_callback_;
    }
    if (wake) wake();
    return count;
}

size_t BusRuntime::pending() const {
    std::lock_guard<std::mutex> lock(queue_mutex_);
    return queue_.size();
}

} // namespace bus
} // namespace qcode
