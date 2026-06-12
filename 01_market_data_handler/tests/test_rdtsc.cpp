#include "mdh/rdtsc.hpp"
#include "test_framework.hpp"

using namespace mdh;

TEST(rdtsc_is_monotonic) {
    // Guards the AArch64 inline-asm '; vs newline' trap: a dropped mrs returns
    // an uninitialized register and the counter stops advancing monotonically.
    uint64_t prev = read_tsc();
    bool advanced = false;
    for (int i = 0; i < 1'000'000; ++i) {
        uint64_t now = read_tsc();
        CHECK_TRUE(now >= prev);  // never goes backwards
        if (now > prev) advanced = true;
        prev = now;
    }
    CHECK_TRUE(advanced);  // and it actually moves
}

TEST(rdtsc_frequency_is_sane) {
    // ns/tick must be a small positive number (e.g. ~0.3ns on x86, ~41.7ns on
    // Apple Silicon's 24MHz counter), never zero or absurd.
    double npt = ns_per_tick();
    CHECK_TRUE(npt > 0.0);
    CHECK_TRUE(npt < 1000.0);
    CHECK_TRUE(tsc_ghz() > 0.0);
}

TEST(rdtsc_to_ns_tracks_wall_clock) {
    // ~30ms measured by the TSC should be within 20% of the steady_clock.
    using clk = std::chrono::steady_clock;
    const uint64_t t0 = read_tsc();
    const auto c0 = clk::now();
    while (std::chrono::duration_cast<std::chrono::milliseconds>(clk::now() - c0)
               .count() < 30) {
    }
    const uint64_t t1 = read_tsc();
    const auto c1 = clk::now();
    const double wall_ns =
        (double)std::chrono::duration_cast<std::chrono::nanoseconds>(c1 - c0)
            .count();
    const double tsc_ns = (double)tsc_to_ns(t1 - t0);
    CHECK_NEAR(tsc_ns, wall_ns, wall_ns * 0.20);
}
