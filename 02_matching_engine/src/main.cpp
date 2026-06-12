// Matching-engine + market-making + backtest demo.
//
//   1. drives the limit order book (match, FIFO, O(1) cancel),
//   2. runs the market maker over a synthetic tape with queue-position fills and
//      latency modeling,
//   3. reports risk-adjusted PnL (Sharpe, max drawdown, distribution), and
//   4. sweeps latency to show why modeling it matters.
//
// Build: make    Run: make run    Test: make test
#include <cstdio>

#include "me/backtester.hpp"
#include "me/order_book.hpp"
#include "me/strategy.hpp"

using namespace me;

static void demo_order_book() {
    std::printf("== Limit order book ==\n");
    LimitOrderBook b(1 << 16);
    b.add_limit(1, Side::Sell, 10002, 100);
    b.add_limit(2, Side::Sell, 10002, 50);   // behind order 1 (time priority)
    b.add_limit(3, Side::Sell, 10003, 200);
    b.add_limit(4, Side::Buy, 10000, 100);
    b.add_limit(5, Side::Buy, 9999, 300);

    auto t = b.top();
    std::printf("  top: bid %d x%u   ask %d x%u   microprice %.3f\n", t.bid_px,
                t.bid_qty, t.ask_px, t.ask_qty, MarketMaker::microprice(t));

    std::printf("  O(1) cancel of order 1 (front of 10002 queue)...\n");
    b.cancel(1);

    std::printf("  aggressive BUY 120 @ 10002 sweeps the book:\n");
    uint64_t vol = 0;
    Qty filled = b.submit(99, Side::Buy, 10002, 120, [&](const Trade& tr) {
        std::printf("    fill %u @ %d  (resting #%llu)\n", tr.qty, tr.price,
                    (unsigned long long)tr.resting);
        vol += tr.qty;
    });
    std::printf("  filled %u (order 2 had only 50 left -> 70 rests as a bid)\n",
                filled);
    std::printf("  new top: bid %d   ask %d   resting orders: %zu\n\n",
                b.best_bid(), b.best_ask(), b.order_count());
    (void)vol;
}

static void print_result(const char* label, const BacktestResult& r) {
    std::printf("  %-9s pnl=%10.1f  sharpe=%6.2f  maxDD=%9.1f  fills=%6llu  "
                "missedCxl=%5llu  endInv=%5d\n",
                label, r.final_pnl, r.sharpe, r.max_drawdown,
                (unsigned long long)r.fills,
                (unsigned long long)r.missed_cancels, r.end_inventory);
}

static void demo_backtest() {
    std::printf("== Market-making backtest (200k steps; calm flow + toxic bursts) ==\n");
    GenConfig g;
    g.steps = 200000;
    auto tape = generate_market(g);

    BacktestConfig c;
    c.latency_steps = 1;
    Backtester bt(c);
    auto r = bt.run(tape);

    std::printf("  fills=%llu (buy=%llu sell=%llu) filled_qty=%llu  quotes=%llu\n",
                (unsigned long long)r.fills, (unsigned long long)r.buy_fills,
                (unsigned long long)r.sell_fills,
                (unsigned long long)r.filled_qty,
                (unsigned long long)r.quotes_sent);
    std::printf("  final PnL      : %.1f\n", r.final_pnl);
    std::printf("  Sharpe (ann.)  : %.2f\n", r.sharpe);
    std::printf("  max drawdown   : %.1f\n", r.max_drawdown);
    std::printf("  end inventory  : %d (cap %d)\n", r.end_inventory,
                c.mm.max_inventory);
    std::printf("  missed cancels : %llu\n",
                (unsigned long long)r.missed_cancels);
    std::printf("  per-step PnL   : p1=%.2f p50=%.2f p99=%.2f  (min=%.1f max=%.1f)\n",
                percentile(r.returns, 1), percentile(r.returns, 50),
                percentile(r.returns, 99), percentile(r.returns, 0),
                percentile(r.returns, 100));

    std::printf("\n== Adverse-selection defense ON vs OFF (latency 1) ==\n");
    {
        BacktestConfig def;  // defended: default toxicity thresholds
        def.latency_steps = 1;
        print_result("defended", Backtester(def).run(tape));

        BacktestConfig naive;  // disable the toxic-flow guard entirely
        naive.latency_steps = 1;
        naive.mm.toxicity_widen = 1e18;
        naive.mm.toxicity_pull = 1e18;
        print_result("naive", Backtester(naive).run(tape));
    }
    std::printf("  (The guard widens/pulls during bursts; the naive MM is run\n"
                "   over by the informed sweeps.)\n");

    std::printf("\n== Latency sensitivity (defended; min effective latency = 1) ==\n");
    for (int lat : {1, 2, 5, 20}) {
        BacktestConfig cc;
        cc.latency_steps = lat;
        char lbl[16];
        std::snprintf(lbl, sizeof(lbl), "lat=%d", lat);
        print_result(lbl, Backtester(cc).run(tape));
    }
    std::printf("  (missed cancels grow monotonically with latency -- the\n"
                "   deterministic cost. PnL itself is regime-dependent, which is\n"
                "   exactly why you model latency instead of assuming free cancels.)\n");
}

int main() {
    demo_order_book();
    demo_backtest();
    return 0;
}
