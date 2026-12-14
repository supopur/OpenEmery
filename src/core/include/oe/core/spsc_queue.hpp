#pragma once
// SpscQueue<T>: a fixed-capacity, lock-free queue for exactly one producer thread
// and one consumer thread. push and pop never allocate, lock or wait, so the
// consumer may be a real-time thread (the audio mixer). Storage is allocated once
// by the constructor.

#include <atomic>
#include <bit>
#include <cstddef>
#include <memory>
#include <new>
#include <type_traits>

namespace oe {

#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4324) // padded on purpose: indices on separate cache lines
#endif

template <class T> class SpscQueue {
    static_assert(std::is_trivially_copyable_v<T>, "queue items are copied as plain values");

public:
    // Capacity is rounded up to a power of two.
    explicit SpscQueue(std::size_t capacity)
        : mask_(std::bit_ceil(capacity < 2 ? std::size_t{2} : capacity) - 1),
          items_(std::make_unique<T[]>(mask_ + 1)) {}

    SpscQueue(const SpscQueue&) = delete;
    SpscQueue& operator=(const SpscQueue&) = delete;

    std::size_t capacity() const noexcept { return mask_ + 1; }

    // Producer: false if the queue is full (the item is not added).
    bool push(const T& item) noexcept {
        const std::size_t tail = tail_.load(std::memory_order_relaxed);
        if (tail - head_cache_ > mask_) {
            head_cache_ = head_.load(std::memory_order_acquire);
            if (tail - head_cache_ > mask_) {
                return false;
            }
        }
        items_[tail & mask_] = item;
        tail_.store(tail + 1, std::memory_order_release);
        return true;
    }

    // Consumer: false if the queue is empty.
    bool pop(T& out) noexcept {
        const std::size_t head = head_.load(std::memory_order_relaxed);
        if (head == tail_cache_) {
            tail_cache_ = tail_.load(std::memory_order_acquire);
            if (head == tail_cache_) {
                return false;
            }
        }
        out = items_[head & mask_];
        head_.store(head + 1, std::memory_order_release);
        return true;
    }

    // Approximate when called while the other side is active.
    std::size_t size() const noexcept {
        return tail_.load(std::memory_order_acquire) - head_.load(std::memory_order_acquire);
    }

private:
    // Producer and consumer indices on separate cache lines, so the two threads do
    // not invalidate each other's line on every operation.
    static constexpr std::size_t kLine = 64;

    const std::size_t mask_;
    std::unique_ptr<T[]> items_;
    alignas(kLine) std::atomic<std::size_t> tail_{0}; // written by the producer
    std::size_t head_cache_ = 0;                      // producer's view of head_
    alignas(kLine) std::atomic<std::size_t> head_{0}; // written by the consumer
    std::size_t tail_cache_ = 0;                      // consumer's view of tail_
};

#if defined(_MSC_VER)
#pragma warning(pop)
#endif

} // namespace oe
