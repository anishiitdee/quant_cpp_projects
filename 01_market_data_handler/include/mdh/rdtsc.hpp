// Portable hardware timestamp counter.
//
// HFT code measures latency by reading a CPU cycle/tick counter directly
// instead of calling clock_gettime / std::chrono (which is a function call,
// sometimes a syscall, costing 20-50ns and polluting the measurement).
//
//   x86-64 : RDTSC  -> invariant TSC, counts reference cycles, synced across
//            cores on modern CPUs (constant_tsc + nonstop_tsc).
//   aarch64: CNTVCT_EL0 virtual count, frequency in CNTFRQ_EL0 (24MHz on Apple
//            Silicon), system-wide synchronized -> valid across cores.
//
// We expose read_tsc() and a calibrated tsc_to_ns() so producer/consumer on
// different cores can compute wire-to-parse latency.
#pragma once
#include <cstdint>
#include <chrono>

#if defined(__x86_64__) || defined(_M_X64)
#include <x86intrin.h>
#endif

namespace mdh {

#if defined(__x86_64__) || defined(_M_X64)

inline uint64_t read_tsc() {
    _mm_lfence();  // serialize: stop later instructions executing before RDTSC
    uint64_t t = __rdtsc();
    _mm_lfence();
    return t;
}

#elif defined(__aarch64__)

inline uint64_t read_tsc() {
    uint64_t v;
    // Read the virtual counter. isb prevents speculative reordering. NOTE: the
    // two instructions MUST be separated by a newline -- on AArch64 ';' begins
    // a comment, so "isb; mrs ..." silently drops the mrs and returns garbage.
    asm volatile("isb\n\tmrs %0, cntvct_el0" : "=r"(v)::"memory");
    return v;
}
inline uint64_t arm_cntfrq() {
    uint64_t f;
    asm volatile("mrs %0, cntfrq_el0" : "=r"(f));
    return f;
}

#else  // portable fallback

inline uint64_t read_tsc() {
    return (uint64_t)std::chrono::steady_clock::now().time_since_epoch().count();
}

#endif

// Nanoseconds-per-tick, calibrated once. On aarch64 we read the architected
// frequency exactly; on x86 / fallback we time a short busy interval against a
// steady clock.
inline double ns_per_tick() {
    static const double v = [] {
#if defined(__aarch64__)
        return 1e9 / (double)arm_cntfrq();
#else
        using clk = std::chrono::steady_clock;
        const uint64_t t0 = read_tsc();
        const auto c0 = clk::now();
        // Busy-wait ~20ms so the ratio is stable.
        while (std::chrono::duration_cast<std::chrono::milliseconds>(
                   clk::now() - c0).count() < 20) {
        }
        const uint64_t t1 = read_tsc();
        const auto c1 = clk::now();
        const double ns =
            (double)std::chrono::duration_cast<std::chrono::nanoseconds>(c1 - c0)
                .count();
        const double ticks = (double)(t1 - t0);
        return ticks > 0 ? ns / ticks : 1.0;
#endif
    }();
    return v;
}

inline uint64_t tsc_to_ns(uint64_t ticks) {
    return (uint64_t)((double)ticks * ns_per_tick());
}

inline double tsc_ghz() { return 1.0 / ns_per_tick(); }

}  // namespace mdh
