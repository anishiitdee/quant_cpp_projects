#include "gw/risk_engine.hpp"
#include "test_framework.hpp"

using namespace gw;

namespace {
RiskEngine make_engine() {
    RiskEngine r(4);
    RiskLimits L;
    L.max_order_qty = 100;
    L.band_lo = 9000;
    L.band_hi = 11000;
    L.max_position = 500;
    r.set_limits(0, L);
    r.set_limits(1, L);
    return r;
}
}  // namespace

TEST(risk_accepts_valid_order) {
    auto r = make_engine();
    CHECK_TRUE(r.check(0, Side::Buy, 10000, 50) == Reject::Accept);
}

TEST(risk_rejects_bad_ticker) {
    auto r = make_engine();
    CHECK_TRUE(r.check(99, Side::Buy, 10000, 50) == Reject::BadTicker);
}

TEST(risk_rejects_oversize_order) {
    auto r = make_engine();
    CHECK_TRUE(r.check(0, Side::Buy, 10000, 101) == Reject::MaxOrderQty);
    CHECK_TRUE(r.check(0, Side::Buy, 10000, 100) == Reject::Accept);  // boundary
}

TEST(risk_rejects_price_band) {
    auto r = make_engine();
    CHECK_TRUE(r.check(0, Side::Buy, 8999, 1) == Reject::PriceBand);   // below
    CHECK_TRUE(r.check(0, Side::Buy, 11001, 1) == Reject::PriceBand);  // above
    CHECK_TRUE(r.check(0, Side::Buy, 9000, 1) == Reject::Accept);      // edge
    CHECK_TRUE(r.check(0, Side::Buy, 11000, 1) == Reject::Accept);     // edge
}

TEST(risk_rejects_position_breach_projected) {
    auto r = make_engine();
    // Build position up to +480; a +50 buy would project to +530 > 500.
    r.on_fill(0, Side::Buy, 480);
    CHECK_EQ(r.position(0), (int64_t)480);
    CHECK_TRUE(r.check(0, Side::Buy, 10000, 50) == Reject::MaxPosition);
    CHECK_TRUE(r.check(0, Side::Buy, 10000, 20) == Reject::Accept);     // 500 ok
    // A SELL reduces the projected magnitude -> allowed.
    CHECK_TRUE(r.check(0, Side::Sell, 10000, 100) == Reject::Accept);
}

TEST(risk_position_cap_is_symmetric_for_shorts) {
    auto r = make_engine();
    r.on_fill(0, Side::Sell, 480);
    CHECK_EQ(r.position(0), (int64_t)-480);
    CHECK_TRUE(r.check(0, Side::Sell, 10000, 50) == Reject::MaxPosition);  // -530
    CHECK_TRUE(r.check(0, Side::Buy, 10000, 100) == Reject::Accept);       // covers
}

TEST(risk_check_order_qty_before_band_before_position) {
    auto r = make_engine();
    r.on_fill(0, Side::Buy, 500);  // already at the position cap
    // Oversized AND out-of-band AND would breach position: qty rule fires first.
    CHECK_TRUE(r.check(0, Side::Buy, 50000, 999) == Reject::MaxOrderQty);
}

TEST(risk_tickers_are_independent) {
    auto r = make_engine();
    r.on_fill(0, Side::Buy, 300);
    CHECK_EQ(r.position(0), (int64_t)300);
    CHECK_EQ(r.position(1), (int64_t)0);  // ticker 1 untouched
    CHECK_TRUE(r.check(1, Side::Buy, 10000, 100) == Reject::Accept);
}
