#pragma once

#include <httplib.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace qcode::server {

// HTTP task queue whose worker count tracks load.
//
// - `min_threads` core workers are started eagerly and never retire.
// - Extra workers are spawned on demand when queued jobs outnumber idle
//   workers, up to `max_threads`.
// - Extra workers that stay idle for `idle_timeout` retire, so the pool
//   shrinks back to `min_threads` when traffic subsides.
//
// Thread lifetime: every worker's std::thread lives in `workers_` while it is
// running. A retiring worker moves its own handle into `retired_` (under the
// mutex) and exits; retired handles are joined by later enqueue() and by the
// stop path, so no std::thread is destroyed while joinable and no thread is
// detached.
class DynamicThreadPool final : public httplib::TaskQueue {
public:
  explicit DynamicThreadPool(
      size_t min_threads = 4, size_t max_threads = 64,
      std::chrono::milliseconds idle_timeout = std::chrono::seconds(30),
      size_t max_queued_requests = 0)
      : min_threads_(min_threads),
        max_threads_(std::max({max_threads, min_threads, size_t{1}})),
        idle_timeout_(idle_timeout),
        max_queued_requests_(max_queued_requests) {
    std::unique_lock<std::mutex> lock(mutex_);
    for (size_t i = 0; i < min_threads_; ++i) {
      if (!spawn_worker_locked()) { break; }
    }
  }

  DynamicThreadPool(const DynamicThreadPool &) = delete;
  DynamicThreadPool &operator=(const DynamicThreadPool &) = delete;

  ~DynamicThreadPool() override { stop_all(); }

  bool enqueue(std::function<void()> fn) override {
    std::vector<std::thread> finished;
    {
      std::unique_lock<std::mutex> lock(mutex_);
      if (shutdown_ ||
          (max_queued_requests_ > 0 && jobs_.size() >= max_queued_requests_)) {
        return false;
      }
      jobs_.push_back(std::move(fn));

      // Queued jobs not covered by idle workers need a new worker.
      if (jobs_.size() > idle_threads_ && active_threads_ < max_threads_) {
        if (!spawn_worker_locked() && active_threads_ == 0) {
          jobs_.pop_back();
          return false;
        }
      }
      finished.swap(retired_);
    }
    cond_.notify_one();
    join_all(finished);
    return true;
  }

  // Stops accepting work, lets queued jobs drain, and joins every thread.
  void shutdown() override { stop_all(); }

  // Number of live worker threads (including ones not yet retired).
  size_t thread_count() const {
    std::unique_lock<std::mutex> lock(mutex_);
    return active_threads_;
  }

private:
  // Caller must hold mutex_. Returns false if the thread could not be created.
  bool spawn_worker_locked() {
    const uint64_t id = next_id_++;
    try {
      // The new thread blocks on mutex_ until the caller releases it, so it
      // always finds its own entry in workers_.
      workers_.emplace(id, std::thread([this, id] { worker_loop(id); }));
    } catch (const std::system_error &) {
      return false;
    }
    ++active_threads_;
    // A worker that has not picked up a job yet counts as idle, so enqueue()
    // does not over-spawn while freshly created threads are still starting.
    ++idle_threads_;
    return true;
  }

  // Caller must hold mutex_. Moves this worker's handle to retired_.
  void retire_locked(uint64_t id) {
    auto it = workers_.find(id);
    if (it != workers_.end()) {
      retired_.push_back(std::move(it->second));
      workers_.erase(it);
    }
    --active_threads_;
    --idle_threads_;
  }

  // idle_threads_ counts workers that are not executing a job; it is
  // incremented in spawn_worker_locked() and after each finished job, and
  // decremented when a job is taken or the worker exits.
  void worker_loop(uint64_t id) {
    bool running = true;
    bool after_job = false;
    while (running) {
      std::function<void()> fn;
      {
        std::unique_lock<std::mutex> lock(mutex_);
        if (after_job) { ++idle_threads_; }
        for (;;) {
          if (!jobs_.empty()) {
            fn = std::move(jobs_.front());
            jobs_.pop_front();
            --idle_threads_;
            break;
          }
          if (shutdown_) {
            running = false;
            break;
          }
          if (active_threads_ <= min_threads_) {
            cond_.wait(lock);
            continue;
          }
          const auto status = cond_.wait_for(lock, idle_timeout_);
          if (status == std::cv_status::timeout && jobs_.empty() &&
              !shutdown_ && active_threads_ > min_threads_) {
            retire_locked(id);
            running = false;
            break;
          }
        }
      }
      if (fn) {
        fn();
        after_job = true;
      } else {
        after_job = false;
      }
    }

#if defined(CPPHTTPLIB_OPENSSL_SUPPORT) && !defined(OPENSSL_IS_BORINGSSL) &&   \
    !defined(LIBRESSL_VERSION_NUMBER)
    OPENSSL_thread_stop();
#endif
  }

  void stop_all() {
    std::map<uint64_t, std::thread> workers;
    std::vector<std::thread> retired;
    {
      std::unique_lock<std::mutex> lock(mutex_);
      shutdown_ = true;
      active_threads_ = 0;
      workers.swap(workers_);
      retired.swap(retired_);
    }
    cond_.notify_all();
    // Workers drain any queued jobs before exiting.
    join_all(workers);
    join_all(retired);
  }

  static void join_all(std::vector<std::thread> &threads) {
    for (auto &t : threads) {
      if (t.joinable()) { t.join(); }
    }
    threads.clear();
  }

  static void join_all(std::map<uint64_t, std::thread> &threads) {
    for (auto &entry : threads) {
      if (entry.second.joinable()) { entry.second.join(); }
    }
    threads.clear();
  }

  const size_t min_threads_;
  const size_t max_threads_;
  const std::chrono::milliseconds idle_timeout_;
  const size_t max_queued_requests_;

  mutable std::mutex mutex_;
  std::condition_variable cond_;
  std::deque<std::function<void()>> jobs_;
  std::map<uint64_t, std::thread> workers_;
  std::vector<std::thread> retired_;
  uint64_t next_id_ = 0;
  size_t active_threads_ = 0;
  size_t idle_threads_ = 0;
  bool shutdown_ = false;
};

} // namespace qcode::server
