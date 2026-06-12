// Deterministic pre-trade risk engine -- the "bouncer" every order passes
// before it leaves the building, in O(1) with no branching surprises and no
// allocation.
//
//  * Deterministic latency, not just low average. A check that is usually 1us
//    but occasionally 50us (a map lookup, a tree walk, an allocation) is poison
//    in HFT. All limits live in FLAT arrays indexed by TickerId, so every check
//    is a fixed mathematical offset + a few compares. No hash, no tree, no new.
//
//  * Cache alignment / false sharing. The mutable position counters are hot:
//    the trading thread updates them as fills arrive. Each one is alignas(64) on
//    its own cache line, so updating ticker A's counter never invalidates the
//    line holding ticker B's -- eliminating the silent cross-core ping-pong that
//    "false sharing" causes.
#pragma once
#include <atomic>
#include <cstdint>
#include <vector>

#include "gw/protocol.hpp"

namespace gw {

enum class Reject : uint8_t {
    Accept = 0,
    BadTicker = 1,
    MaxOrderQty = 2,
    PriceBand = 3,
    MaxPosition = 4,
};

inline const char* reject_str(Reject r) {
    switch (r) {
        case Reject::Accept:      return "ACCEPT";
        case Reject::BadTicker:   return "BAD_TICKER";
        case Reject::MaxOrderQty: return "MAX_ORDER_QTY";
        case Reject::PriceBand:   return "PRICE_BAND";
        case Reject::MaxPosition: return "MAX_POSITION";
    }
    return "?";
}

struct RiskLimits {
    Qty max_order_qty = 0;        // per-order size cap
    Price band_lo = 0;            // inclusive price band
    Price band_hi = 0;
    int64_t max_position = 0;     // absolute net position cap (|position|)
};

class RiskEngine {
public:
    explicit RiskEngine(uint32_t num_tickers)
        : limits_(num_tickers), position_(num_tickers) {}

    void set_limits(Ticker t, const RiskLimits& L) {
        if (t < limits_.size()) limits_[t] = L;
    }

    // The hot path. O(1), allocation-free, lock-free. Returns the first failing
    // rule (or Accept). Uses the CURRENT position projected by this order.
    Reject check(Ticker t, Side side, Price px, Qty qty) const noexcept {
        if (t >= limits_.size()) return Reject::BadTicker;
        const RiskLimits& L = limits_[t];
        if (qty > L.max_order_qty) return Reject::MaxOrderQty;
        if (px < L.band_lo || px > L.band_hi) return Reject::PriceBand;
        const int64_t cur = position_[t].pos.load(std::memory_order_relaxed);
        const int64_t delta = (side == Side::Buy) ? (int64_t)qty : -(int64_t)qty;
        const int64_t projected = cur + delta;
        const int64_t mag = projected < 0 ? -projected : projected;
        if (mag > L.max_position) return Reject::MaxPosition;
        return Reject::Accept;
    }

    // Apply a fill to the position (called when the exchange confirms a fill).
    void on_fill(Ticker t, Side side, Qty qty) {
        if (t >= position_.size()) return;
        const int64_t delta = (side == Side::Buy) ? (int64_t)qty : -(int64_t)qty;
        position_[t].pos.fetch_add(delta, std::memory_order_relaxed);
    }

    int64_t position(Ticker t) const {
        return t < position_.size()
                   ? position_[t].pos.load(std::memory_order_relaxed)
                   : 0;
    }
    uint32_t num_tickers() const { return (uint32_t)limits_.size(); }

private:
    // Each counter on its own 64-byte cache line: no false sharing between
    // tickers (or with the read-only limits array).
    struct alignas(64) PaddedPos {
        std::atomic<int64_t> pos{0};
    };
    static_assert(sizeof(PaddedPos) == 64, "counter must own a full cache line");

    std::vector<RiskLimits> limits_;   // immutable after setup
    std::vector<PaddedPos> position_;  // hot, mutable, cache-line isolated
};

}  // namespace gw
