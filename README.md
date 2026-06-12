# Low-Latency Trading Systems in C++

Three self-contained, production-flavored HFT components, each in its own folder
with its own build, tests, and README. The pieces line up end-to-end — market
data in, a decision, an order out:

```
  exchange ──UDP multicast──▶ ┌───────────────────────┐
                              │ 1. Market-Data Handler │  parse the firehose
                              └───────────┬───────────┘
                                          ▼ top-of-book
                              ┌───────────────────────┐
                              │ 2. Matching Engine +   │  build the book,
                              │    Market Maker +      │  decide a quote,
                              │    Backtester          │  prove it on history
                              └───────────┬───────────┘
                                          ▼ order decision
                              ┌───────────────────────┐
                              │ 3. Order Gateway       │  risk-check + serialize
                              └───────────┬───────────┘  + fire, measured
                                          ▼ binary order
  exchange ◀──────────────────────────────
```

Everything builds and runs on **macOS (Apple Silicon)** and **Linux** with no
third-party dependencies. Linux-only HFT syscalls (`recvmmsg`, `MAP_HUGETLB`,
`SO_BUSY_POLL`, `pthread_setaffinity_np`) are guarded with portable fallbacks so
the demos and tests run anywhere; the OS-tuning scripts ship in System 1.

## Quick start

```bash
make test     # build & run all three test suites (88 tests, 0 deps)
make run      # run all three demos
make clean
```

Each system also stands alone:

```bash
cd 01_market_data_handler && make test && make run
# CMake works everywhere too:
cmake -B build && cmake --build build && ctest --test-dir build
```

| System | Tests | What it demonstrates |
|--------|-------|----------------------|
| [1. Market-Data Handler](01_market_data_handler/) | 24 | kernel/NIC tuning, zero-copy + lock-free SPSC, binary parse + seq-gaps, rdtsc p50/p99/p999 |
| [2. Matching Engine](02_matching_engine/) | 44 | direct-indexed LOB, O(1) cancel, microprice / toxic-flow / inventory-skew MM, queue-aware backtester (Sharpe, drawdown) |
| [3. Order Gateway](03_order_gateway/) | 20 | zero-copy serialization, deterministic O(1) risk, cache-aligned counters, rdtsc tick-to-trade histograms |

## What each system covers

**1 — Market-Data Handler.** A UDP-multicast feed handler. OS tuning (RSS queue
isolation, IRQ affinity, 1GB hugepages — `scripts/`), `recvmmsg` batching, a
lock-free SPSC ring with `release`/`acquire` ordering and `alignas(64)` to kill
false sharing, a `#pragma pack` binary parser with sequence-gap detection, and
`rdtsc` latency histograms. Demo: a full in-process pipeline pushing 1M
zero-copy packets with p50/p99/p999 reporting.

**2 — Matching Engine + Market Maker + Backtester.** A direct-indexing limit
order book (array indexed by price tick, intrusive FIFO lists, flat hash map for
O(1) cancel, and a 3-level hierarchical bitmap for O(1) best-price recovery). A
market maker using microprice, an adverse-selection/toxic-flow
guard, and inventory skew. A backtester that models queue position, decision
latency, and missed cancels, reporting Sharpe and max drawdown. Demo: the guard
turns an −88k blow-up into a +19k profit.

**3 — Order Gateway.** Zero-copy binary serialization (struct cast over a
pre-allocated arena), a deterministic O(1) risk engine (flat arrays, cache-line-
isolated counters), and tick-to-trade measurement: `rdtsc` at Ingress/Risk/
Dispatch piped through a lock-free queue to a background histogram thread. Demo:
5M orders at ~11M/sec with p99 tick-to-trade of ~83ns.

## Notes on the hardware
On the Apple M1 the userspace timestamp counter (`CNTVCT_EL0`) ticks at 24MHz =
41.7ns resolution, so the finest single-operation latencies show up quantized to
~42ns — several of the hot paths here are genuinely *faster* than the timer. On
an x86 server `rdtsc` resolves sub-ns and the same code prints the true sub-µs
distributions. Thread pinning and IRQ tuning (no-ops on macOS) remove the rare
scheduler-induced tail spikes on a tuned Linux box.

## Testing
A tiny dependency-free test framework (`tests/test_framework.hpp`, shared by all
three) self-registers `TEST(...)` cases into one binary per system. Run `make
test` at the top level for all 88, or per-system. The tests cover concurrency
(threaded SPSC integrity, the zero-copy slot-reuse race), matching-engine
correctness (FIFO, O(1) cancel, multi-level sweeps), strategy signals, backtest
mechanics (queue position, missed cancels), risk rules, and counter monotonicity.
```
make test  →  24 + 44 + 20 = 88 tests, 0 failures
```
