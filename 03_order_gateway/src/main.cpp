// Order-gateway demo.
//
//   1. zero-copy serialization (struct cast over a pre-allocated arena),
//   2. deterministic O(1) risk checks (flat arrays, cache-aligned counters),
//   3. tick-to-trade measurement: rdtsc at Ingress/Risk/Dispatch, raw cycles
//      pushed to a lock-free SPSC queue, and a BACKGROUND thread that builds the
//      latency histograms off the hot path.
//
// Build: make    Run: make run    Test: make test
#include <atomic>
#include <cstdio>
#include <memory>
#include <thread>

#include "gw/gateway.hpp"
#include "gw/latency_histogram.hpp"

#if defined(__linux__)
#include <pthread.h>
#include <sched.h>
#endif

using namespace gw;

namespace {

inline void cpu_relax() {
#if defined(__x86_64__)
    __builtin_ia32_pause();
#elif defined(__aarch64__)
    asm volatile("yield");
#endif
}

inline bool pin(int core) {
#if defined(__linux__)
    cpu_set_t set;
    CPU_ZERO(&set);
    CPU_SET(core, &set);
    return pthread_setaffinity_np(pthread_self(), sizeof(set), &set) == 0;
#else
    (void)core;
    return false;
#endif
}

// Simulated socket: touch every byte so the serialization cannot be optimized
// away and we pay a realistic "hand to the NIC" cost. In production this is the
// send()/io_uring submit.
struct ChecksumDispatcher {
    uint64_t* sink;
    void operator()(const WireMsg& m) {
        uint64_t c = 0;
        for (uint16_t i = 0; i < m.len; ++i) c = c * 131 + m.data[i];
        *sink += c;
    }
};

constexpr std::size_t kRingCap = 1 << 18;  // timing-sample queue

}  // namespace

static void demo_serialize_and_risk() {
    std::printf("== Zero-copy serialization ==\n");
    WireArena arena(1 << 20);
    OrderSerializer ser(arena);
    WireMsg m = ser.enter(1, 9001, 7, Side::Buy, 10050, 100);
    std::printf("  EnterOrder built in place: %u bytes at arena offset, type='%c'\n",
                m.len, (char)m.data[0]);
    std::printf("  (pointer is INTO the pre-allocated block; no new, no memcpy)\n\n");

    std::printf("== Deterministic O(1) risk checks ==\n");
    RiskEngine risk(8);
    RiskLimits L;
    L.max_order_qty = 1000;
    L.band_lo = 9000;
    L.band_hi = 11000;
    L.max_position = 5000;
    for (Ticker t = 0; t < 8; ++t) risk.set_limits(t, L);

    struct Case { Ticker t; Side s; Price p; Qty q; };
    const Case cases[] = {
        {0, Side::Buy, 10000, 100},   // ok
        {0, Side::Buy, 10000, 5000},  // oversize
        {0, Side::Buy, 20000, 100},   // out of band
        {99, Side::Buy, 10000, 100},  // bad ticker
    };
    for (auto& c : cases)
        std::printf("  ticker=%-2u %s px=%-6d qty=%-5u -> %s\n", c.t,
                    c.s == Side::Buy ? "BUY " : "SELL", c.p, c.q,
                    reject_str(risk.check(c.t, c.s, c.p, c.q)));
    std::printf("  (each counter is alignas(64) on its own cache line:"
                " no false sharing)\n\n");
}

static void demo_tick_to_trade(uint64_t n_orders) {
    std::printf("== Tick-to-trade under load (%llu orders) ==\n",
                (unsigned long long)n_orders);

    RiskEngine risk(16);
    RiskLimits L;
    L.max_order_qty = 1000;
    L.band_lo = 9000;
    L.band_hi = 11000;
    L.max_position = 100000;
    for (Ticker t = 0; t < 16; ++t) risk.set_limits(t, L);

    WireArena arena(1 << 22);
    OrderSerializer ser(arena);
    // The sample ring holds 2^18 * 32B = 8MB inline; heap-allocate it so it does
    // not blow the thread stack.
    auto ring_owner = std::make_unique<SampleRing<kRingCap>>();
    SampleRing<kRingCap>& ring = *ring_owner;
    uint64_t sink = 0;
    auto gw = make_gateway(risk, ser, ring, ChecksumDispatcher{&sink});

    std::atomic<bool> done{false};
    uint64_t recorded = 0, rejects = 0;

    // Background sampler: drains raw cycle counts and builds the histograms.
    std::thread sampler([&] {
        pin(3);
        LatencyHistogram t2t(1 << 16, 1);   // tick-to-trade (ingress->dispatch)
        LatencyHistogram t2r(1 << 16, 1);   // ingress->risk
        LatencyHistogram r2d(1 << 16, 1);   // risk->dispatch
        TickToTrade s;
        for (;;) {
            if (ring.try_pop(s)) {
                t2t.record(tsc_to_ns(s.t_dispatch - s.t_ingress));
                t2r.record(tsc_to_ns(s.t_risk - s.t_ingress));
                r2d.record(tsc_to_ns(s.t_dispatch - s.t_risk));
                recorded++;
                if (s.reject != 0) rejects++;
            } else if (done.load(std::memory_order_acquire) &&
                       ring.empty_approx()) {
                break;
            } else {
                cpu_relax();
            }
        }
        std::printf("  TSC clock        : %.3f GHz (%.2f ns/tick)\n", tsc_ghz(),
                    ns_per_tick());
        std::printf("  samples recorded : %llu  (rejects %llu)\n",
                    (unsigned long long)recorded, (unsigned long long)rejects);
        std::printf("  tick-to-trade ns : p50=%llu p90=%llu p99=%llu "
                    "p99.9=%llu max=%llu\n",
                    (unsigned long long)t2t.percentile(50),
                    (unsigned long long)t2t.percentile(90),
                    (unsigned long long)t2t.percentile(99),
                    (unsigned long long)t2t.percentile(99.9),
                    (unsigned long long)t2t.max());
        std::printf("    ingress->risk  : p50=%llu p99=%llu\n",
                    (unsigned long long)t2r.percentile(50),
                    (unsigned long long)t2r.percentile(99));
        std::printf("    risk->dispatch : p50=%llu p99=%llu\n",
                    (unsigned long long)r2d.percentile(50),
                    (unsigned long long)r2d.percentile(99));
    });

    // Trading thread: the hot path.
    const uint64_t t_start = read_tsc();
    pin(2);
    for (uint64_t i = 0; i < n_orders; ++i) {
        const Ticker tk = (Ticker)(i & 15);
        const Side side = (i & 1) ? Side::Buy : Side::Sell;
        // ~2% deliberately oversize to exercise the reject path under load.
        const Qty qty = (i % 50 == 0) ? 5000 : (1 + (i % 100));
        gw.on_signal((uint32_t)i, (OrderId)i, tk, side, 10000, qty);
    }
    const uint64_t t_end = read_tsc();
    done.store(true, std::memory_order_release);
    sampler.join();

    const double secs = (double)tsc_to_ns(t_end - t_start) / 1e9;
    std::printf("  throughput       : %.1f M orders/sec  (sink=%llu)\n",
                (double)n_orders / 1e6 / secs, (unsigned long long)sink);
    std::printf("  (p99 stays tight => deterministic, the whole point: no\n"
                "   allocation or branchy lookups to create jitter spikes.)\n");
}

int main(int argc, char** argv) {
    uint64_t n = 5'000'000;
    if (argc >= 2) n = std::strtoull(argv[1], nullptr, 10);
    demo_serialize_and_risk();
    demo_tick_to_trade(n);
    return 0;
}
