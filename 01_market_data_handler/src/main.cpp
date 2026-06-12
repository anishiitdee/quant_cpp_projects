// Market-data handler demo.
//
// Wires the whole pipeline together end-to-end *in process* so it runs anywhere
// (no NIC, no root): a producer thread builds binary datagrams into a hugepage
// arena and hands raw pointers across a lock-free SPSC ring; a consumer thread
// pops them, timestamps wire-to-parse latency with the TSC, parses in place,
// and feeds a latency histogram. It periodically injects a sequence gap to show
// gap detection firing.
//
// On Linux you can instead drive it from a real multicast feed:
//     ./mdh_demo --mcast 239.1.1.1 30001
//
// Build: make    Run: make run    Test: make test
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>

#include "mdh/feed_handler.hpp"
#include "mdh/latency_histogram.hpp"
#include "mdh/parser.hpp"
#include "mdh/protocol.hpp"
#include "mdh/rdtsc.hpp"
#include "mdh/spsc_ring.hpp"

using namespace mdh;

namespace {

inline void cpu_relax() {
#if defined(__x86_64__)
    __builtin_ia32_pause();
#elif defined(__aarch64__)
    asm volatile("yield");
#endif
}

// Tiny deterministic PRNG (xorshift64) -- reproducible runs, no <random> cost.
struct Rng {
    uint64_t s;
    explicit Rng(uint64_t seed) : s(seed ? seed : 0x9E3779B97F4A7C15ull) {}
    uint32_t next() {
        s ^= s << 13;
        s ^= s >> 7;
        s ^= s << 17;
        return (uint32_t)(s >> 32);
    }
};

struct PacketView {
    const uint8_t* data;
    uint32_t len;
};

constexpr std::size_t kRingCap = 4096;  // power of two
using Ring = SpscRing<PacketView, kRingCap>;

// Counts what it parses and checksums fields so -O2 cannot elide the work.
struct CountingHandler {
    uint64_t adds = 0, cancels = 0, trades = 0;
    uint64_t checksum = 0;
    void on_add(const MsgAdd& m) {
        adds++;
        checksum += m.order_id ^ (uint32_t)m.price_ticks;
    }
    void on_cancel(const MsgCancel& m) {
        cancels++;
        checksum += m.order_id;
    }
    void on_trade(const MsgTrade& m) {
        trades++;
        checksum += (uint32_t)m.price_ticks ^ m.qty;
    }
    void on_gap(uint32_t expected, uint32_t got) {
        std::fprintf(stderr, "  [seq-gap] expected=%u got=%u (missed %u msgs)\n",
                     expected, got, got - expected);
    }
};

// Build one datagram into `buf`; returns its byte length. Advances *seq by the
// number of messages, and every `gap_every` packets pretends `gap_size`
// messages were lost in transit (the switch dropped them).
std::size_t build_packet(uint8_t* buf, uint32_t* seq, uint64_t* oid, Rng& rng,
                         uint64_t pkt_idx, uint32_t gap_every,
                         uint32_t gap_size) {
    auto* h = reinterpret_cast<MoldHeader*>(buf);
    const uint16_t m = (uint16_t)(1 + rng.next() % 8);  // 1..8 messages
    h->magic = kMagic;
    h->msg_count = m;
    h->seq = *seq;
    h->send_tsc = read_tsc();

    uint8_t* p = buf + sizeof(MoldHeader);
    for (uint16_t i = 0; i < m; ++i) {
        const uint32_t r = rng.next();
        const uint32_t k = r % 10;
        if (k < 6) {
            auto* a = reinterpret_cast<MsgAdd*>(p);
            a->type = (uint8_t)MsgType::AddOrder;
            a->symbol_id = r % 64;
            a->order_id = ++(*oid);
            a->side = (r & 1) ? (uint8_t)Side::Buy : (uint8_t)Side::Sell;
            a->price_ticks = 10000 + (int32_t)(r % 200) - 100;
            a->qty = 1 + r % 500;
            p += sizeof(MsgAdd);
        } else if (k < 9) {
            auto* c = reinterpret_cast<MsgCancel*>(p);
            c->type = (uint8_t)MsgType::CancelOrder;
            c->symbol_id = r % 64;
            c->order_id = 1 + (r % (*oid ? *oid : 1));
            c->qty = 1 + r % 500;
            p += sizeof(MsgCancel);
        } else {
            auto* t = reinterpret_cast<MsgTrade*>(p);
            t->type = (uint8_t)MsgType::Trade;
            t->symbol_id = r % 64;
            t->price_ticks = 10000 + (int32_t)(r % 200) - 100;
            t->qty = 1 + r % 500;
            p += sizeof(MsgTrade);
        }
    }
    *seq += m;
    if (gap_every && (pkt_idx % gap_every) == (gap_every - 1)) {
        *seq += gap_size;  // simulate a dropped burst
    }
    return (std::size_t)(p - buf);
}

}  // namespace

static int run_simulated(uint64_t total_packets, bool burst) {
    // Zero-copy arena: one slot per ring entry, recycled round-robin.
    constexpr std::size_t kSlotBytes = 256;
    Arena arena = alloc_arena(kRingCap * kSlotBytes);
    if (!arena.base) {
        std::fprintf(stderr, "arena alloc failed\n");
        return 1;
    }
    uint8_t* slots = (uint8_t*)arena.base;

    Ring ring;
    std::atomic<bool> producer_done{false};
    const uint32_t kGapEvery = 50000, kGapSize = 7;
    // burst (default): let the producer fill the ring so the histogram captures
    // end-to-end latency under backlog -- the "jitter under bursty traffic"
    // case. --paced keeps a shallow queue to isolate hand-off+parse latency,
    // which on Apple Silicon sits below the 41.7ns counter resolution.
    const std::size_t kSoftCap = burst ? Ring::capacity() : 9;

    std::printf("Market-Data Handler demo\n");
    std::printf("  TSC clock     : %.3f GHz (%.3f ns/tick)\n", tsc_ghz(),
                ns_per_tick());
    std::printf("  hugepage arena: %s\n", arena.huge ? "yes" : "no (fallback)");
    std::printf("  ring capacity : %zu packets, %llu packets to send\n",
                Ring::capacity(), (unsigned long long)total_packets);
    std::printf("  feed pacing   : %s\n\n",
                burst ? "burst (fill the ring, measure backlog jitter)"
                      : "paced (<=8 in flight, isolate pipeline latency)");

    // ---- producer (network thread) ----
    std::thread producer([&] {
        const bool pinned = pin_thread_to_core(3);
        (void)pinned;
        Rng rng(0xDEADBEEF);
        uint32_t seq = 0;
        uint64_t oid = 0;
        for (uint64_t w = 0; w < total_packets; ++w) {
            // Gate on depth: kSoftCap <= capacity, so this both paces the feed
            // and guarantees the arena slot we are about to write is already
            // consumed (no overwrite of an in-flight packet).
            while (ring.size_approx() >= kSoftCap) cpu_relax();
            uint8_t* slot = slots + (w & (kRingCap - 1)) * kSlotBytes;
            std::size_t len =
                build_packet(slot, &seq, &oid, rng, w, kGapEvery, kGapSize);
            PacketView view{slot, (uint32_t)len};
            while (!ring.try_push(view)) cpu_relax();  // back-pressure
        }
        producer_done.store(true, std::memory_order_release);
    });

    // ---- consumer (parsing thread) ----
    FeedParser parser;
    CountingHandler handler;
    // Ceiling 4ms, 8ns buckets. 8ns < the 41.7ns CNTVCT quantum on Apple
    // Silicon; on an x86 box rdtsc resolves sub-ns and you would drop to 1ns.
    LatencyHistogram hist(4'000'000, 8);
    uint64_t processed = 0;

    std::thread consumer([&] {
        const bool pinned = pin_thread_to_core(2);
        (void)pinned;
        for (;;) {
            // Zero-copy: peek the packet, fully process it, THEN free the slot.
            const PacketView* v = ring.front();
            if (v) {
                const uint64_t recv_tsc = read_tsc();
                const auto* h = reinterpret_cast<const MoldHeader*>(v->data);
                // Signed delta then clamp: rare cross-core counter skew can make
                // a sub-resolution hand-off look slightly negative.
                int64_t d = (int64_t)(recv_tsc - h->send_tsc);
                hist.record(d > 0 ? tsc_to_ns((uint64_t)d) : 0);
                parser.parse_packet(v->data, v->len, handler);
                processed++;
                ring.pop();  // commit only after we are done reading the slot
            } else if (producer_done.load(std::memory_order_acquire) &&
                       ring.empty_approx()) {
                break;
            } else {
                cpu_relax();
            }
        }
    });

    producer.join();
    consumer.join();

    const auto& s = parser.stats();
    std::printf("Throughput / integrity\n");
    std::printf("  packets processed : %llu\n", (unsigned long long)processed);
    std::printf("  messages parsed   : %llu (A=%llu X=%llu T=%llu)\n",
                (unsigned long long)s.messages, (unsigned long long)handler.adds,
                (unsigned long long)handler.cancels,
                (unsigned long long)handler.trades);
    std::printf("  seq-gaps detected : %llu  (est. %llu msgs missed)\n",
                (unsigned long long)s.gaps, (unsigned long long)s.missing);
    std::printf("  bad packets       : %llu   duplicates: %llu\n",
                (unsigned long long)s.bad_packets,
                (unsigned long long)s.duplicates);
    std::printf("  handler checksum  : %llu\n\n",
                (unsigned long long)handler.checksum);

    std::printf("Wire-to-parse latency (ns)\n");
    std::printf("  count : %llu\n", (unsigned long long)hist.count());
    std::printf("  min   : %llu\n", (unsigned long long)hist.min());
    std::printf("  mean  : %.1f\n", hist.mean());
    std::printf("  p50   : %llu\n", (unsigned long long)hist.percentile(50));
    std::printf("  p90   : %llu\n", (unsigned long long)hist.percentile(90));
    std::printf("  p99   : %llu\n", (unsigned long long)hist.percentile(99));
    std::printf("  p99.9 : %llu\n", (unsigned long long)hist.percentile(99.9));
    std::printf("  max   : %llu\n", (unsigned long long)hist.max());

    free_arena(arena);
    (void)s;
    return processed == total_packets ? 0 : 1;
}

#if defined(__linux__)
static int run_multicast(const std::string& group, uint16_t port) {
    McastReceiver<1024> rx;
    if (!rx.open(group, port)) {
        std::fprintf(stderr, "failed to join %s:%u (need a live feed)\n",
                     group.c_str(), port);
        return 1;
    }
    pin_thread_to_core(2);
    std::printf("listening on %s:%u  (hugepages=%s)\n", group.c_str(), port,
                rx.huge_arena() ? "yes" : "no");
    FeedParser parser;
    CountingHandler handler;
    LatencyHistogram hist(1u << 20, 1);
    RecvSlot slots[1024];
    for (;;) {
        int n = rx.recv_batch(slots);
        if (n <= 0) {
            cpu_relax();
            continue;
        }
        const uint64_t recv_tsc = read_tsc();
        for (int i = 0; i < n; ++i) {
            const auto* h = reinterpret_cast<const MoldHeader*>(slots[i].data);
            if (slots[i].len >= sizeof(MoldHeader))
                hist.record(tsc_to_ns(recv_tsc - h->send_tsc));
            parser.parse_packet(slots[i].data, slots[i].len, handler);
        }
    }
    return 0;
}
#endif

int main(int argc, char** argv) {
    if (argc >= 4 && std::strcmp(argv[1], "--mcast") == 0) {
#if defined(__linux__)
        return run_multicast(argv[2], (uint16_t)std::atoi(argv[3]));
#else
        std::fprintf(stderr, "--mcast is Linux-only; running simulated.\n");
#endif
    }
    uint64_t packets = 1'000'000;
    bool burst = true;  // default: measure jitter under backlog
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--paced") == 0)
            burst = false;
        else if (std::strcmp(argv[i], "--burst") == 0)
            burst = true;
        else if (argv[i][0] != '-')
            packets = std::strtoull(argv[i], nullptr, 10);
    }
    return run_simulated(packets, burst);
}
