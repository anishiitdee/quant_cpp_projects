#include "me/backtester.hpp"
#include "test_framework.hpp"

using namespace me;

namespace {
// A flat, two-sided book at a fixed mid; caller fills in the prints.
MarketStep flat_step(Price mid, Qty l1) {
    MarketStep s;
    s.bid_px = mid - 1;
    s.ask_px = mid + 1;
    s.bid_qty = l1;
    s.ask_qty = l1;
    return s;
}
BacktestConfig touch_cfg(int latency) {
    BacktestConfig c;
    c.mm.base_half_spread = 1.0;  // quote exactly at the touch
    c.mm.quote_size = 10;
    c.latency_steps = latency;
    return c;
}
}  // namespace

TEST(bt_no_prints_no_fills) {
    // Book exists every step but nothing ever trades -> a naive backtester that
    // fills on "price touched" would be wrong; we fill nothing.
    std::vector<MarketStep> tape;
    for (int i = 0; i < 100; ++i) tape.push_back(flat_step(10000, 200));
    Backtester bt(touch_cfg(1));
    auto r = bt.run(tape);
    CHECK_EQ(r.fills, (uint64_t)0);
    CHECK_EQ(r.filled_qty, (uint64_t)0);
    CHECK_EQ(r.end_inventory, 0);
    CHECK_NEAR(r.final_pnl, 0.0, 1e-9);
    CHECK_EQ(r.equity.size(), (std::size_t)100);
}

TEST(bt_queue_position_blocks_fill_until_volume_clears) {
    // MM joins the bid behind 100 units of queue. Total sell volume of 80 (< 100)
    // must NOT fill us.
    std::vector<MarketStep> tape;
    for (int i = 0; i < 12; ++i) {
        MarketStep s = flat_step(10000, 100);  // vol ahead at the bid = 100
        if (i >= 2) {  // let the quote arrive first
            MktTrade tr{9999, 20, Side::Sell};  // hit the bid
            s.trades.push_back(tr);
        }
        tape.push_back(s);
        if (i >= 5) break;  // only ~4 prints * 20 = 80 total
    }
    Backtester bt(touch_cfg(1));
    auto r = bt.run(tape);
    CHECK_EQ(r.fills, (uint64_t)0);  // queue never cleared
    CHECK_EQ(r.end_inventory, 0);
}

TEST(bt_fills_after_queue_clears) {
    // Same setup but enough sell volume to clear the 100 ahead and reach us.
    std::vector<MarketStep> tape;
    for (int i = 0; i < 20; ++i) {
        MarketStep s = flat_step(10000, 100);
        if (i >= 2) s.trades.push_back(MktTrade{9999, 30, Side::Sell});
        tape.push_back(s);
    }
    Backtester bt(touch_cfg(1));
    auto r = bt.run(tape);
    CHECK_TRUE(r.fills > 0);
    CHECK_TRUE(r.end_inventory > 0);  // we bought
    CHECK_TRUE(r.buy_fills > 0);
}

TEST(bt_missed_cancel_under_high_latency) {
    // We decide to move our ask up as the price ticks up, but the cancel is slow
    // (latency 4). A buy print lifts our stale, now-too-cheap ask before the
    // cancel lands -> a missed cancel (adverse fill).
    std::vector<MarketStep> tape;
    // Phase 1: settle an ask@10001 (mid 10000), thin queue so we fill easily.
    for (int i = 0; i < 6; ++i) tape.push_back(flat_step(10000, 1));
    // Phase 2: price ticks up to 10001 (MM now wants ask@10002), but we inject a
    // small buy print at the STALE 10001 each step during the slow-cancel window
    // (small so the ask is not fully consumed before cancel_in_flight is set).
    for (int i = 0; i < 8; ++i) {
        MarketStep s = flat_step(10001, 1);
        s.trades.push_back(MktTrade{10001, 3, Side::Buy});  // lifts stale ask
        tape.push_back(s);
    }
    Backtester bt(touch_cfg(4));
    auto r = bt.run(tape);
    CHECK_TRUE(r.sell_fills > 0);       // our ask got hit
    CHECK_TRUE(r.missed_cancels > 0);   // and we were too slow to pull it
}

TEST(bt_end_to_end_synthetic_is_sane) {
    GenConfig g;
    g.steps = 50000;
    auto tape = generate_market(g);
    BacktestConfig c;
    c.latency_steps = 2;
    Backtester bt(c);
    auto r = bt.run(tape);

    CHECK_EQ(r.equity.size(), (std::size_t)50000);
    CHECK_EQ(r.returns.size(), (std::size_t)50000);
    CHECK_TRUE(r.fills > 0);                   // it actually trades
    CHECK_TRUE(r.quotes_sent > 0 && r.quotes_sent <= 50000);
    // Inventory must stay within the hard cap (+ one quote of slack).
    CHECK_TRUE(r.end_inventory <= c.mm.max_inventory + (int32_t)c.mm.quote_size);
    CHECK_TRUE(r.end_inventory >= -(c.mm.max_inventory + (int32_t)c.mm.quote_size));
    CHECK_TRUE(std::isfinite(r.sharpe));
    CHECK_TRUE(std::isfinite(r.max_drawdown));
    CHECK_TRUE(r.max_drawdown >= 0.0);
}
