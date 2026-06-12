# System 2 — Matching Engine, Market Maker & Realistic Backtester

A cache-friendly limit order book, a market-making strategy that defends against
adverse selection, and a backtester that models the things naive backtests get
wrong (queue position, latency, missed cancels) with risk-adjusted PnL.

Header-only; no dependencies. Builds on macOS and Linux.

## Build / test / run

```bash
make test     # 44 unit tests
make run      # order-book + market-making + backtest demo
# CMake: cmake -B build && cmake --build build && ctest --test-dir build
```

Demo output (200k-step synthetic tape with calm flow + toxic bursts):

```
Adverse-selection defense ON vs OFF (latency 1)
  defended  pnl=  18680  sharpe= 58.7  maxDD=  1150  fills=3239  missedCxl=   0
  naive     pnl= -87899  sharpe=-111   maxDD= 88471  fills=3800  missedCxl=   0
```

The defense turns an −88k blow-up into a +19k profit. Across the latency sweep,
`missed_cancels` grows monotonically (0 → 1577 → 2062 → 3028) — the deterministic
cost of not being able to cancel instantly.

## Phase 1 — Matching engine data structures (`order_book.hpp`, `id_map.hpp`)

- **Direct-indexing array, not `std::map`.** Bids/asks are flat `vector<Level>`
  indexed by the literal price tick → O(1) price-level lookup, contiguous memory,
  no red-black tree, no per-level `new`.
- **O(1) cancel/modify.** A doubly-linked intrusive list per level gives FIFO
  time priority; a flat open-addressing hash map (`IdMap`, `OrderId → handle`)
  locates any order instantly so cancel unlinks in O(1) — the operation that
  dominates, since ~90% of orders are cancelled. `reduce()` shrinks in place and
  keeps queue priority.
- **O(1) best-price recovery via a hierarchical bitmap** (`price_bitmap.hpp`).
  When the touch level clears, finding the next best price is *not* a scan over
  empty ticks. A 3-level "bitmap of bitmaps" (L0 bit/tick → L1 bit/word → L2
  root) recovers the highest bid / lowest ask in 3 `clz`/`ctz` instructions,
  independent of how far apart the levels are — see
  `test_order_book.cpp::book_best_recovery_across_large_gap` (levels 59,990 ticks
  apart).
- **Pooled nodes + free list** → zero per-order heap allocation.
- **Price-level batching.** `flush_top_of_book()` emits one L1 update per batch,
  and only when the top actually changed.

## Phase 2 — Market-making strategy (`strategy.hpp`)

- **Microprice** (volume-weighted mid): leans toward the thin side. 1000 bid vs
  10 ask ⇒ upward pressure ⇒ fair value shaded up.
- **Adverse-selection / toxic-flow guard:** an EWMA of *signed* aggressor volume.
  When informed flow runs one side, we widen, then pull the side being picked off.
- **Inventory skew:** long ⇒ lower both quotes (sell out, stop buying); past a
  hard position cap, stop quoting the side that would grow the position.

## Phase 3 — Backtesting reality (`backtester.hpp`, `stats.hpp`)

- **Queue-position tracking.** A resting order sits behind the *volume ahead* at
  its price; it fills only after that volume trades through. A touch with no
  through-volume fills nothing — the #1 backtesting mistake, avoided.
- **Latency modeling.** Decisions apply `latency_steps` later, and a message is
  only sent when intent *changes*. If a level is consumed inside the cancel
  window, you are filled anyway — a **missed cancel** (adverse fill).
- **PnL attribution.** Mark-to-market every step; report Sharpe, max drawdown,
  and the per-step PnL distribution — not just the final number.

## Layout
```
include/me/  types · id_map · order_book · strategy · stats · backtester
src/main.cpp demo (order book + market making + latency sweep)
tests/       37 unit tests across all five components
```

## Real bugs these tests caught
1. `IdMap` used a type alias before its declaration — wouldn't compile until the
   alias moved above the public signatures.
2. The first latency model re-sent an unchanged quote every step, so stale
   "keep" messages cleared the in-flight cancel flag and **no missed cancel was
   ever recorded**. Fixed by only sending a message when intent changes — now
   `bt_missed_cancel_under_high_latency` passes.
