# System 1 — Low-Latency Market-Data Handler

An HFT-style UDP-multicast feed handler: kernel-bypass-adjacent OS tuning, a
zero-copy / lock-free user-space path, an in-place binary parser with
sequence-gap detection, and `rdtsc`-based p50/p99/p999 latency histograms.

Everything builds and runs on **macOS (Apple Silicon)** and **Linux**. The
Linux-only syscalls (`recvmmsg`, `MAP_HUGETLB`, `SO_BUSY_POLL`,
`pthread_setaffinity_np`) are guarded with portable fallbacks so the demo and
tests run anywhere; the OS-level tuning lives in `scripts/`.

## Build / test / run

```bash
make test            # 24 unit tests (ring, parser, protocol, histogram, rdtsc)
make run             # end-to-end demo, burst mode (jitter under backlog)
./build/mdh_demo --paced     # shallow queue: isolate hand-off+parse latency
./build/mdh_demo 5000000     # send N packets
# Linux, with a real feed:
sudo scripts/setup_hugepages.sh && sudo scripts/tune_nic.sh
taskset -c 2 ./build/mdh_demo --mcast 239.1.1.1 30001
# CMake works too: cmake -B build && cmake --build build && ctest --test-dir build
```

Sample latency (Apple M1, 1M packets; CNTVCT resolution = 41.7ns):

| mode  | p50    | p99    | p99.9  | max    | note                        |
|-------|--------|--------|--------|--------|-----------------------------|
| paced | 496ns  | 576ns  | 664ns  | 294µs  | hand-off+parse, tight band  |
| burst | 387µs  | 964µs  | 1.29ms | 1.40ms | end-to-end under backlog    |

On an x86 server `rdtsc` resolves sub-ns and the numbers shrink by ~10x.

## How the four phases map to the code

**Phase 1 — Hardware & Network (`scripts/tune_nic.sh`)**
UDP multicast (not TCP — no per-packet ACK latency). `ethtool` steers the
multicast flow to **RX queue 0**; `/proc/irq/*/smp_affinity` nails that queue's
interrupt to **core 2** so market data never shares an L1 with SSH/cron noise.

**Phase 2 — Kernel → user space (`include/mdh/feed_handler.hpp`)**
`recvmmsg` drains thousands of datagrams per syscall (one context switch, not
one-per-packet). `pthread_setaffinity_np` pins the parser to the same core 2 the
IRQ lands on (hot L1). `mmap(MAP_HUGETLB)` backs the receive arena with 1GB pages
(near-zero TLB misses). `SO_RCVBUF` is maxed to absorb open-bell micro-bursts;
`SO_BUSY_POLL` keeps the socket spinning instead of sleeping.

**Phase 3 — Application architecture**
- *Zero-copy* (`spsc_ring.hpp` + demo): `recvmmsg` lands packets in a
  pre-allocated arena; only 16-byte `{ptr,len}` descriptors move down the
  pipeline. The consumer uses `front()`/`pop()` (peek-then-commit) so a slot is
  never recycled while it is still being read.
- *Lock-free SPSC ring* (`spsc_ring.hpp`): `std::atomic` indices with
  `release`/`acquire` ordering, each index `alignas(64)` on its own cache line to
  kill false sharing. No mutex anywhere.
- *Binary parser + seq-gap* (`parser.hpp`, `protocol.hpp`): `#pragma pack(1)`
  structs read by `reinterpret_cast`; the MoldUDP64-style header lets the parser
  track expected sequence numbers and log a `seq-gap` (with count missed) when a
  switch drops a packet. Every message is bounds-checked.

**Phase 4 — Profiling & verification**
- `rdtsc.hpp`: reads the CPU's timestamp counter directly (`RDTSC` on x86,
  `CNTVCT_EL0` on ARM) — no `clock_gettime` syscall polluting the measurement.
- `latency_histogram.hpp`: flat fixed-resolution buckets → exact p50/p99/p999.
- `scripts/profile.sh`: `perf stat` for L1 misses / branch mispredicts (the
  `alignas(64)` payoff) and `ftrace` for nanoseconds-in-kernel.

## Layout
```
include/mdh/   spsc_ring · protocol · parser · latency_histogram · rdtsc · feed_handler
src/main.cpp   end-to-end demo (simulated feed + Linux --mcast mode)
tests/         24 dependency-free unit tests
scripts/       tune_nic · setup_hugepages · profile
```

## A real bug this caught
The first cut advanced the ring read index *before* the consumer finished
reading the arena slot, so the producer recycled it mid-parse — surfacing as
4095 phantom "duplicate" packets even though the feed only ever moved sequence
forward. `front()`/`pop()` (hold the index until after the read) fixed it; see
`tests/test_spsc_ring.cpp::spsc_zero_copy_arena_no_overwrite`.
