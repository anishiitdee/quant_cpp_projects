// Single-Producer / Single-Consumer lock-free ring buffer.
//
// One network thread (producer) hands packet descriptors to one parsing thread
// (consumer) with zero locking. Correctness rests on two ideas:
//
//   1. Acquire/Release ordering. The producer publishes the write index with
//      memory_order_release; the consumer reads it with memory_order_acquire.
//      That release/acquire pair makes every store the producer did to the slot
//      *before* publishing visible to the consumer *after* it observes the new
//      index -- the standard happens-before that lets us pass raw pointers.
//
//   2. No false sharing. The producer's write index and the consumer's read
//      index live on separate 64-byte cache lines (alignas(64)). If they shared
//      a line, every producer store would invalidate the consumer's cached line
//      and vice-versa -- the cores would ping-pong the line and serialize.
//
// We also keep a thread-local *cached* copy of the opposite index so the hot
// path usually avoids touching the other core's atomic at all.
#pragma once
#include <atomic>
#include <array>
#include <cstddef>
#include <type_traits>

namespace mdh {

constexpr std::size_t kCacheLine = 64;

template <typename T, std::size_t Capacity>
class SpscRing {
    static_assert((Capacity & (Capacity - 1)) == 0,
                  "Capacity must be a power of two");
    static_assert(Capacity >= 2, "Capacity must be >= 2");
    static_assert(std::is_trivially_copyable<T>::value,
                  "T must be trivially copyable (we pass pointers/PODs)");

    static constexpr std::size_t kMask = Capacity - 1;

public:
    SpscRing() = default;
    SpscRing(const SpscRing&) = delete;
    SpscRing& operator=(const SpscRing&) = delete;

    // Producer side. Returns false if the ring is full (back-pressure).
    bool try_push(const T& value) {
        const std::size_t w = write_.load(std::memory_order_relaxed);
        if (w - read_cached_ >= Capacity) {
            // Refresh our view of the consumer; maybe it drained slots.
            read_cached_ = read_.load(std::memory_order_acquire);
            if (w - read_cached_ >= Capacity) return false;  // genuinely full
        }
        buf_[w & kMask] = value;
        write_.store(w + 1, std::memory_order_release);  // publish
        return true;
    }

    // Consumer side. Copies the front element out and frees its slot. Safe for
    // self-contained values; for zero-copy where T points at an external buffer
    // (e.g. an arena), prefer front()/pop() so the slot is not recycled until
    // you have finished reading what it points to.
    bool try_pop(T& out) {
        const std::size_t r = read_.load(std::memory_order_relaxed);
        if (r == write_cached_) {
            write_cached_ = write_.load(std::memory_order_acquire);
            if (r == write_cached_) return false;  // genuinely empty
        }
        out = buf_[r & kMask];
        read_.store(r + 1, std::memory_order_release);
        return true;
    }

    // Zero-copy consume, part 1: a pointer to the front element WITHOUT freeing
    // its slot, or nullptr if empty. The pointer stays valid until pop().
    const T* front() {
        const std::size_t r = read_.load(std::memory_order_relaxed);
        if (r == write_cached_) {
            write_cached_ = write_.load(std::memory_order_acquire);
            if (r == write_cached_) return nullptr;
        }
        return &buf_[r & kMask];
    }

    // Zero-copy consume, part 2: free the slot returned by the last front().
    // Call exactly once after you are done with that element. Holding the read
    // index until here is what stops the producer recycling the slot mid-read.
    void pop() {
        const std::size_t r = read_.load(std::memory_order_relaxed);
        read_.store(r + 1, std::memory_order_release);
    }

    // Approximate count (safe to call from either thread for metrics).
    std::size_t size_approx() const {
        const std::size_t w = write_.load(std::memory_order_acquire);
        const std::size_t r = read_.load(std::memory_order_acquire);
        return w - r;
    }
    static constexpr std::size_t capacity() { return Capacity; }
    bool empty_approx() const { return size_approx() == 0; }

private:
    // NOTE: buf_ is stored INLINE for cache locality, so sizeof(SpscRing) grows
    // with Capacity. A large ring (e.g. 2^18 * 32B = 8MB) must be heap-allocated
    // by the caller (std::make_unique) -- do not place one on the stack.
    //
    // Each index and each cached value gets its own cache line.
    alignas(kCacheLine) std::atomic<std::size_t> write_{0};
    alignas(kCacheLine) std::atomic<std::size_t> read_{0};
    alignas(kCacheLine) std::size_t read_cached_{0};   // producer-local
    alignas(kCacheLine) std::size_t write_cached_{0};  // consumer-local
    alignas(kCacheLine) std::array<T, Capacity> buf_{};
};

}  // namespace mdh
