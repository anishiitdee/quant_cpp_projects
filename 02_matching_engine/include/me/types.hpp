// Shared value types for the matching engine, strategy, and backtester.
#pragma once
#include <cstdint>

namespace me {

using Price = int32_t;    // price in integer ticks (array index into the book)
using Qty = uint32_t;     // share/contract quantity
using OrderId = uint64_t;

enum class Side : uint8_t { Buy = 0, Sell = 1 };

inline Side opposite(Side s) { return s == Side::Buy ? Side::Sell : Side::Buy; }

// A fill produced by the matching engine.
struct Trade {
    Price price;
    Qty qty;
    OrderId aggressor;       // the incoming (crossing) order
    OrderId resting;         // the passive order that was hit
    Side aggressor_side;
};

// Level-1 snapshot used by the strategy.
struct TopOfBook {
    Price bid_px = 0;
    Qty bid_qty = 0;
    Price ask_px = 0;
    Qty ask_qty = 0;
    bool has_bid = false;
    bool has_ask = false;

    bool two_sided() const { return has_bid && has_ask; }
    // Plain arithmetic mid (in ticks), only meaningful when two-sided.
    double mid() const { return 0.5 * (double)(bid_px + ask_px); }
};

}  // namespace me
