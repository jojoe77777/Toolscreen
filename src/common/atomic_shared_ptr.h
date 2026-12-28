#pragma once

#include <atomic>
#include <memory>
#include <mutex>
#include <utility>
#include <version>

// std::atomic<std::shared_ptr<T>>, which libc++ does not have.
#if defined(__cpp_lib_atomic_shared_ptr)

template <typename T> using AtomicSharedPtr = std::atomic<std::shared_ptr<T>>;

#else

template <typename T> class AtomicSharedPtr {
  public:
    AtomicSharedPtr() = default;
    AtomicSharedPtr(std::shared_ptr<T> value) : value_(std::move(value)) {}
    AtomicSharedPtr(const AtomicSharedPtr&) = delete;
    AtomicSharedPtr& operator=(const AtomicSharedPtr&) = delete;

    std::shared_ptr<T> load(std::memory_order = std::memory_order_seq_cst) const {
        const std::lock_guard<std::mutex> lock(mutex_);
        return value_;
    }

    // The parameter releases the old value after the lock.
    void store(std::shared_ptr<T> value, std::memory_order = std::memory_order_seq_cst) {
        const std::lock_guard<std::mutex> lock(mutex_);
        value_.swap(value);
    }

    bool compare_exchange_strong(std::shared_ptr<T>& expected, std::shared_ptr<T> desired,
                                 std::memory_order = std::memory_order_seq_cst,
                                 std::memory_order = std::memory_order_seq_cst) {
        std::shared_ptr<T> released; // Destroyed after the lock.
        const std::lock_guard<std::mutex> lock(mutex_);
        const bool same = value_ == expected && !value_.owner_before(expected) && !expected.owner_before(value_);
        if (same) {
            value_.swap(desired);
        } else {
            released = std::move(expected);
            expected = value_;
        }
        return same;
    }

  private:
    mutable std::mutex mutex_;
    std::shared_ptr<T> value_;
};

#endif
