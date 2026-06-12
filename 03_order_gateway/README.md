# System 3 — Order Gateway (Serialization · Risk · Tick-to-Trade)

The outbound path: turn a strategy signal into exchange bytes, bounce every order
off a deterministic risk engine, and measure tick-to-trade with `rdtsc` — all
without allocation or jitter on the hot path.

Header-only core; builds on macOS and Linux.

## Build / test / run

```bash
make test            # 20 unit tests
make run             # serialization + risk + tick-to-trade demo
./build/gw_demo 20000000    # more orders
# CMake: cmake -B build && cmake --build build && ctest --test-dir build
```

Demo (Apple M1, 5M orders; CNTVCT resolution = 41.7ns):

```
tick-to-trade ns : p50=41 p90=41 p99=83 p99.9=125 max=38250
  ingress->risk  : p50=0  p99=41
  risk->dispatch : p50=41 p99=83
throughput       : 10.9 M orders/sec
```

p50/p99 sit at 1–2 counter ticks: the path is *below* the M1 timer resolution.
On an x86 server `rdtsc` resolves sub-ns and you see the true sub-µs curve. The
38µs `max` is a scheduler hiccup (threads aren't pinnable on macOS); IRQ/affinity
tuning removes that tail on Linux.

## Phase 1 — Outbound serialization (`protocol.hpp`, `serializer.hpp`)

- **Custom binary protocol.** `#pragma pack(1)` OUCH/FIX-Binary-style structs
  (`EnterOrder` 27B, `CancelOrder` 15B, `ReplaceOrder` 31B) — `static_assert`ed
  to be padding-free so the wire layout is exact.
- **Zero-copy.** A `WireArena` pre-allocates one big block at startup; the
  serializer casts the message struct directly over the next slot and fills it in
  place — no `new`, no `memcpy` from a temporary. `serializer_never_allocates_just_wraps`
  drives it 100k× past capacity and proves the block size never changes.

## Phase 2 — Deterministic risk engine (`risk_engine.hpp`)

- **O(1), branch-light, allocation-free.** Max order size, price band, and max
  position all live in FLAT arrays indexed by `TickerId` — a fixed memory offset
  plus a few compares. No hash, no tree, no `new`: *deterministic* latency, not
  just a good average.
- **Cache-aligned counters / no false sharing.** The hot, mutable position
  counters are `alignas(64)` — one per cache line (`static_assert(sizeof==64)`) —
  so updating ticker A never invalidates ticker B's line across cores.
- Rules are checked in a fixed order (qty → band → position); tested explicitly.

## Phase 3 — Tick-to-trade measurement (`gateway.hpp`)

- **rdtsc, not clock_gettime.** Three boundaries stamped per order — Ingress,
  Risk-done, Dispatch — by reading the CPU cycle counter directly (a
  `clock_gettime` syscall's 20–50ns would pollute the measurement).
- **Lock-free, off the hot path.** Raw cycle counts go into an SPSC ring; a
  **background thread** drains it and builds the histograms, so formatting never
  perturbs the trading path. Under backpressure the hot path drops a sample
  rather than stall.
- **Jitter analysis.** p50/p99/p999 of tick-to-trade plus the two sub-stages,
  proving p99 stays tight under load.

## Layout
```
include/gw/  protocol · serializer · risk_engine · gateway
             rdtsc · latency_histogram · spsc_ring   (shared w/ System 1)
src/main.cpp serialization + risk + tick-to-trade demo
tests/       20 unit tests (protocol, serializer, risk, gateway, primitives)
```

## A real bug the tests caught
The risk-engine tests originally passed `price` where `qty` belonged, so a
`PriceBand` reject fired before the `MaxPosition` rule under test — a reminder
that argument-order mistakes hide behind permissive signatures. Caught
immediately by `risk_rejects_position_breach_projected`.
