#include <atomic>
#include <thread>
#include <vector>

#include "mdh/spsc_ring.hpp"
#include "test_framework.hpp"

using mdh::SpscRing;

TEST(spsc_basic_push_pop) {
    SpscRing<int, 4> r;
    int v = 0;
    CHECK_TRUE(r.empty_approx());
    CHECK_FALSE(r.try_pop(v));

    CHECK_TRUE(r.try_push(10));
    CHECK_TRUE(r.try_push(20));
    CHECK_EQ(r.size_approx(), (std::size_t)2);

    CHECK_TRUE(r.try_pop(v));
    CHECK_EQ(v, 10);
    CHECK_TRUE(r.try_pop(v));
    CHECK_EQ(v, 20);
    CHECK_FALSE(r.try_pop(v));
}

TEST(spsc_full_backpressure) {
    SpscRing<int, 4> r;
    // Capacity is exactly 4 (counter-based, no wasted slot).
    CHECK_TRUE(r.try_push(1));
    CHECK_TRUE(r.try_push(2));
    CHECK_TRUE(r.try_push(3));
    CHECK_TRUE(r.try_push(4));
    CHECK_FALSE(r.try_push(5));  // full -> back-pressure
    CHECK_EQ(r.size_approx(), (std::size_t)4);

    int v;
    CHECK_TRUE(r.try_pop(v));
    CHECK_EQ(v, 1);
    CHECK_TRUE(r.try_push(5));  // room again
}

TEST(spsc_wraparound) {
    SpscRing<int, 4> r;
    int v;
    // Cycle many times to exercise index wrap & mask.
    for (int i = 0; i < 1000; ++i) {
        CHECK_TRUE(r.try_push(i));
        CHECK_TRUE(r.try_pop(v));
        CHECK_EQ(v, i);
    }
    CHECK_TRUE(r.empty_approx());
}

TEST(spsc_front_pop_semantics) {
    SpscRing<int, 4> r;
    CHECK(r.front() == nullptr);
    CHECK_TRUE(r.try_push(7));
    const int* f = r.front();
    CHECK(f != nullptr);
    CHECK_EQ(*f, 7);
    // front() is idempotent: it must not consume.
    CHECK(r.front() != nullptr);
    CHECK_EQ(*r.front(), 7);
    CHECK_EQ(r.size_approx(), (std::size_t)1);
    r.pop();  // commit
    CHECK(r.front() == nullptr);
    CHECK_TRUE(r.empty_approx());
}

TEST(spsc_zero_copy_arena_no_overwrite) {
    // Mirrors the feed handler: the ring carries indices into a recycled arena.
    // front()/pop() must keep the slot alive until the consumer commits; with a
    // plain advance-on-pop this races and the producer overwrites the slot the
    // consumer is still reading. At 2M items the race reliably manifests.
    constexpr uint32_t N = 2'000'000;
    constexpr std::size_t CAP = 64;
    SpscRing<uint32_t, CAP> r;       // ring holds slot indices
    std::vector<uint32_t> arena(CAP);  // each slot holds a value
    std::atomic<bool> ok{true};

    std::thread cons([&] {
        uint32_t got = 0, expect = 0;
        while (got < N) {
            const uint32_t* idx = r.front();
            if (idx) {
                if (arena[*idx] != expect) ok.store(false);
                expect++;
                got++;
                r.pop();  // free slot only after reading the payload
            }
        }
    });
    std::thread prod([&] {
        for (uint32_t i = 0; i < N; ++i) {
            while (r.size_approx() >= CAP) {  // gate == capacity (safe w/ front/pop)
            }
            uint32_t slot = i % CAP;
            arena[slot] = i;  // write payload, then publish its index
            while (!r.try_push(slot)) {
            }
        }
    });
    prod.join();
    cons.join();
    CHECK_TRUE(ok.load());
}

TEST(spsc_threaded_spsc_integrity) {
    // One producer, one consumer, a million items: every item arrives exactly
    // once and in order.
    constexpr int N = 1'000'000;
    SpscRing<uint32_t, 1024> r;
    std::atomic<bool> ok{true};

    std::thread cons([&] {
        uint32_t expect = 0, v;
        int got = 0;
        while (got < N) {
            if (r.try_pop(v)) {
                if (v != expect) ok.store(false);
                expect++;
                got++;
            }
        }
    });
    std::thread prod([&] {
        for (uint32_t i = 0; i < (uint32_t)N; ++i)
            while (!r.try_push(i)) {
            }
    });
    prod.join();
    cons.join();
    CHECK_TRUE(ok.load());
    CHECK_TRUE(r.empty_approx());
}
