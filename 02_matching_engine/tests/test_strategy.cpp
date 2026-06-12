#include "me/strategy.hpp"
#include "test_framework.hpp"

using namespace me;

namespace {
TopOfBook book(Price bpx, Qty bq, Price apx, Qty aq) {
    TopOfBook t;
    t.has_bid = t.has_ask = true;
    t.bid_px = bpx;
    t.bid_qty = bq;
    t.ask_px = apx;
    t.ask_qty = aq;
    return t;
}
Trade buy_trade(Qty q) { return Trade{100, q, 1, 2, Side::Buy}; }
Trade sell_trade(Qty q) { return Trade{100, q, 1, 2, Side::Sell}; }
}  // namespace

TEST(strat_microprice_balanced_is_mid) {
    auto t = book(100, 10, 102, 10);
    CHECK_NEAR(MarketMaker::microprice(t), 101.0, 1e-9);
    CHECK_NEAR(MarketMaker::imbalance(t), 0.0, 1e-9);
}

TEST(strat_microprice_leans_to_thin_side) {
    // Heavy bid, thin ask -> upward pressure -> microprice near the ask.
    auto t = book(100, 1000, 102, 10);
    double mp = MarketMaker::microprice(t);
    CHECK_TRUE(mp > 101.5);   // shifted above the 101 mid
    CHECK_TRUE(mp <= 102.0);
    CHECK_TRUE(MarketMaker::imbalance(t) > 0.9);  // strongly bid-heavy
}

TEST(strat_quotes_straddle_fair) {
    MarketMaker mm;  // base_half_spread = 2
    auto q = mm.quote(book(100, 10, 102, 10));  // fair = 101
    CHECK_TRUE(q.bid_px < 101);
    CHECK_TRUE(q.ask_px > 101);
    CHECK_FALSE(q.pull_bid);
    CHECK_FALSE(q.pull_ask);
    CHECK_EQ(q.bid_qty, (Qty)10);
}

TEST(strat_inventory_skew_long_lowers_both_quotes) {
    auto t = book(100, 10, 102, 10);  // fair 101
    MarketMaker flat;
    auto q0 = flat.quote(t);

    MarketMaker longer;
    for (int i = 0; i < 10; ++i) longer.on_fill(Side::Buy, 20);  // +200 inventory
    CHECK_EQ(longer.inventory(), 200);
    auto q1 = longer.quote(t);

    // Long inventory shifts BOTH bid and ask down vs. the flat quote.
    CHECK_TRUE(q1.bid_px < q0.bid_px);
    CHECK_TRUE(q1.ask_px < q0.ask_px);
}

TEST(strat_inventory_skew_short_raises_both_quotes) {
    auto t = book(100, 10, 102, 10);
    MarketMaker flat;
    auto q0 = flat.quote(t);
    MarketMaker shorter;
    for (int i = 0; i < 10; ++i) shorter.on_fill(Side::Sell, 20);  // -200
    CHECK_EQ(shorter.inventory(), -200);
    auto q1 = shorter.quote(t);
    CHECK_TRUE(q1.bid_px > q0.bid_px);
    CHECK_TRUE(q1.ask_px > q0.ask_px);
}

TEST(strat_inventory_cap_pulls_side) {
    MmConfig cfg;
    cfg.max_inventory = 100;
    MarketMaker mm(cfg);
    for (int i = 0; i < 10; ++i) mm.on_fill(Side::Buy, 20);  // +200 >= cap
    auto q = mm.quote(book(100, 10, 102, 10));
    CHECK_TRUE(q.pull_bid);    // too long: stop buying
    CHECK_FALSE(q.pull_ask);   // still willing to sell
}

TEST(strat_toxic_buy_flow_widens_and_pulls_ask) {
    MarketMaker mm;  // widen>100, pull>300
    auto t = book(100, 10, 102, 10);
    auto q_calm = mm.quote(t);
    for (int i = 0; i < 200; ++i) mm.on_market_trade(buy_trade(500));  // EWMA->500
    CHECK_TRUE(mm.toxicity() > 300.0);
    auto q_tox = mm.quote(t);
    CHECK_TRUE(q_tox.ask_px > q_calm.ask_px);  // widened the ask
    CHECK_TRUE(q_tox.pull_ask);                // pull the side being run over
    CHECK_FALSE(q_tox.pull_bid);
}

TEST(strat_balanced_flow_stays_calm) {
    MarketMaker mm;
    for (int i = 0; i < 200; ++i) {
        mm.on_market_trade(buy_trade(300));
        mm.on_market_trade(sell_trade(300));
    }
    CHECK_NEAR(mm.toxicity(), 0.0, 50.0);  // roughly neutral
    auto q = mm.quote(book(100, 10, 102, 10));
    CHECK_FALSE(q.pull_bid);
    CHECK_FALSE(q.pull_ask);
}

TEST(strat_no_market_pulls_both) {
    MarketMaker mm;
    TopOfBook empty;  // has_bid=has_ask=false
    auto q = mm.quote(empty);
    CHECK_TRUE(q.pull_bid);
    CHECK_TRUE(q.pull_ask);
}
