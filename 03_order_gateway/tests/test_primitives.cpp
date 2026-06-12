// Smoke tests for the primitives shared with System 1 (re-namespaced to gw):
// the SPSC ring, the latency histogram, and the timestamp counter.
#include "gw/latency_histogram.hpp"
#include "gw/rdtsc.hpp"
#include "gw/spsc_ring.hpp"
#include "test_framework.hpp"

using namespace gw;

TEST(prim_ring_push_pop) {
    SpscRing<int, 8> r;
    int v;
    CHECK_FALSE(r.try_pop(v));
    for (int i = 0; i < 8; ++i) CHECK_TRUE(r.try_push(i));
    CHECK_FALSE(r.try_push(99));  // full
    for (int i = 0; i < 8; ++i) {
        CHECK_TRUE(r.try_pop(v));
        CHECK_EQ(v, i);
    }
}

TEST(prim_histogram_percentiles) {
    LatencyHistogram h(2000, 1);
    for (uint64_t v = 0; v < 1000; ++v) h.record(v);
    CHECK_NEAR(h.percentile(50), 500, 2);
    CHECK_NEAR(h.percentile(99), 990, 2);
    CHECK_EQ(h.max(), (uint64_t)999);
}

TEST(prim_rdtsc_monotonic) {
    uint64_t prev = read_tsc();
    for (int i = 0; i < 100000; ++i) {
        uint64_t now = read_tsc();
        CHECK_TRUE(now >= prev);
        prev = now;
    }
    CHECK_TRUE(ns_per_tick() > 0.0);
}
