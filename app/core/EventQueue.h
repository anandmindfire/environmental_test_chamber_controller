#pragma once
// =============================================================================
// EventQueue.h — a thread-safe queue that one thread waits on.
//
// The controller thread "owns" all hardware. Other threads (the console, the
// safety monitor) never touch hardware directly; they push work into this
// queue and the controller thread runs it. That one rule removes almost all
// locking from the rest of the code.
//
//   producer threads:   queue.push(item)        normal priority, FIFO
//                       queue.pushUrgent(item)  jumps the line (E-stop!)
//   controller thread:  queue.popUntil(deadline)  waits for an item or the
//                                                 deadline (the next 1 s tick)
//
// Built from the classic trio: std::deque + std::mutex + condition_variable.
// =============================================================================

#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <optional>

template <typename T>
class EventQueue {
public:
    void push(T item) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            items_.push_back(std::move(item));
        }
        cv_.notify_one();   // wake the waiting thread (outside the lock)
    }

    void pushUrgent(T item) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            items_.push_front(std::move(item));
        }
        cv_.notify_one();
    }

    // Blocks until an item is available or `deadline` passes.
    // Returns nullopt on timeout or after close().
    template <typename Clock, typename Duration>
    std::optional<T> popUntil(const std::chrono::time_point<Clock, Duration>& deadline) {
        std::unique_lock<std::mutex> lock(mutex_);
        // wait_until re-checks the condition, so spurious wake-ups are harmless.
        if (!cv_.wait_until(lock, deadline, [&] { return closed_ || !items_.empty(); })) {
            return std::nullopt;                 // deadline reached
        }
        if (items_.empty()) return std::nullopt; // closed
        T item = std::move(items_.front());
        items_.pop_front();
        return item;
    }

    std::optional<T> tryPop() {
        std::lock_guard<std::mutex> lock(mutex_);
        if (items_.empty()) return std::nullopt;
        T item = std::move(items_.front());
        items_.pop_front();
        return item;
    }

    // Wakes every waiter; later pops return what is left, then nullopt.
    void close() {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            closed_ = true;
        }
        cv_.notify_all();
    }

    std::size_t size() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return items_.size();
    }

private:
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<T> items_;
    bool closed_ = false;
};
