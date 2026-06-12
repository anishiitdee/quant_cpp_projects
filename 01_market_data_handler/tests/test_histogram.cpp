#include "mdh/latency_histogram.hpp"
#include "test_framework.hpp"

using mdh::LatencyHistogram;

TEST(histogram_empty_is_safe) {
    LatencyHistogram h;
    CHECK_EQ(h.count(), (uint64_t)0);
    CHECK_EQ(h.percentile(50), (uint64_t)0);
    CHECK_EQ(h.min(), (uint64_t)0);
    CHECK_EQ(h.max(), (uint64_t)0);
}

TEST(histogram_uniform_percentiles) {
    LatencyHistogram h(2000, 1);
    for (uint64_t v = 0; v < 1000; ++v) h.record(v);  // uniform 0..999
    CHECK_EQ(h.count(), (uint64_t)1000);
    CHECK_EQ(h.min(), (uint64_t)0);
    CHECK_EQ(h.max(), (uint64_t)999);
    // Exact to bucket width (1ns). p50 ~ 500, p99 ~ 990, p100 = 999.
    CHECK_NEAR(h.percentile(50), 500, 2);
    CHECK_NEAR(h.percentile(90), 900, 2);
    CHECK_NEAR(h.percentile(99), 990, 2);
    CHECK_NEAR(h.percentile(100), 999, 1);
    CHECK_NEAR(h.mean(), 499.5, 0.5);
}

TEST(histogram_constant_value) {
    LatencyHistogram h(1000, 1);
    for (int i = 0; i < 100; ++i) h.record(42);
    CHECK_EQ(h.percentile(1), (uint64_t)42);
    CHECK_EQ(h.percentile(50), (uint64_t)42);
    CHECK_EQ(h.percentile(99), (uint64_t)42);
    CHECK_EQ(h.min(), (uint64_t)42);
    CHECK_EQ(h.max(), (uint64_t)42);
}

TEST(histogram_overflow_clamps) {
    LatencyHistogram h(100, 1);  // ceiling 100ns
    for (int i = 0; i < 10; ++i) h.record(50);
    h.record(10'000'000);  // way over ceiling
    CHECK_EQ(h.overflow(), (uint64_t)1);
    CHECK_EQ(h.max(), (uint64_t)10'000'000);  // true max still tracked
    CHECK_EQ(h.count(), (uint64_t)11);
    // The clamped sample lands in the top bucket -> p100 == ceiling bound.
    CHECK_EQ(h.percentile(100), (uint64_t)100);
}

TEST(histogram_tail_is_visible) {
    // 99 fast samples + 1 slow: the tail must show up at p99.9 but not p50.
    LatencyHistogram h(100000, 1);
    for (int i = 0; i < 9990; ++i) h.record(100);
    for (int i = 0; i < 10; ++i) h.record(50000);
    CHECK_EQ(h.percentile(50), (uint64_t)100);
    CHECK_EQ(h.percentile(99), (uint64_t)100);
    CHECK_EQ(h.percentile(99.95), (uint64_t)50000);
    CHECK_EQ(h.max(), (uint64_t)50000);
}
