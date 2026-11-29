#pragma once

#include <qcode/core/bus_port.h>
#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace qcode {
namespace bus {

// ── BusRuntime: in-process event bus ─────────────────────────────────────────
// Uses a mutex-guarded deque for cross-thread event delivery.
// Simple, correct, and fast enough for UI event rates.
class BusRuntime : public BusPort {
public:
    BusRuntime() = default;
    ~BusRuntime() override;

    // BusPort interface
    void publish_impl(const std::string& type, std::any payload, std::type_index payload_tid) override;
    Subscription subscribe_impl(const std::string& type, std::type_index payload_tid, EventCallback callback) override;
    void register_type(const std::string& type, std::type_index payload_tid) override;
    size_t drain() override;
    size_t pending() const override;

    using Callback = std::function<void()>;

    // Called by a producer after it changes the queue from empty to non-empty.
    // The callback runs outside the queue lock and may safely wake a UI loop.
    void set_wake_callback(Callback callback);

    // Explicitly trigger the wake callback (e.g. to notify UI loop on background worker idle)
    void wake();

    // Drain observers are useful for batching work derived from many events.
    Subscription on_drain_complete(Callback callback);
    bool is_draining() const noexcept {
        return is_draining_.load(std::memory_order_acquire);
    }

private:
    struct SubscriberEntry {
        uint64_t id;
        EventCallback callback;
    };

    using SubscriberMap = std::unordered_map<std::string, std::vector<SubscriberEntry>>;

    // The registries live behind shared_ptrs and the RAII tokens returned by
    // subscribe_impl()/on_drain_complete() only keep weak_ptrs to them. A token
    // may outlive the bus (sessions are torn down after static destruction,
    // for example); it then finds the registry expired and does nothing
    // instead of touching freed memory. Locking the shared_ptr keeps the
    // registry alive for the duration of the unregistration.
    struct SubscriberRegistry {
        std::mutex mutex;
        SubscriberMap subscribers;
    };
    struct DrainRegistry {
        std::mutex mutex;
        std::vector<std::pair<uint64_t, Callback>> callbacks;
    };

    // Queue for cross-thread event delivery
    mutable std::mutex queue_mutex_;
    std::deque<EventEnvelope> queue_;
    Callback wake_callback_;

    // Subscriber registry
    std::shared_ptr<SubscriberRegistry> subscribers_ = std::make_shared<SubscriberRegistry>();
    std::atomic<uint64_t> next_sub_id_{1};

    // Type registry
    struct TypeInfo {
        std::type_index payload_tid{typeid(void)};
    };
    mutable std::mutex types_mutex_;
    std::unordered_map<std::string, TypeInfo> types_;

    std::shared_ptr<DrainRegistry> drain_callbacks_ = std::make_shared<DrainRegistry>();
    std::atomic<uint64_t> next_drain_callback_id_{1};
    std::atomic<bool> is_draining_{false};

    bool coalesce_with_back(EventEnvelope& event);
    void notify_drain_complete();
};

} // namespace bus
} // namespace qcode
