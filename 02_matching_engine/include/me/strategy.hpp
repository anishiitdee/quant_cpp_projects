// Market-making strategy: quote both sides to capture the spread while managing
// the two risks that kill market makers -- adverse selection and inventory.
//
//  * Microprice (volume-weighted mid). The plain mid is blind to momentum;
//    microprice leans toward the thin side. 1000 bid vs 10 ask => price is about
//    to tick up, so we shade our fair value up.
//
//  * Adverse-selection / toxic-flow guard. We track an EWMA of *signed*
//    aggressor volume (buyers lifting offers = +, sellers hitting bids = -).
//    When one side is being run over by informed flow we widen, then pull the
//    side that is getting picked off.
//
//  * Inventory skew. When we get long we lower BOTH quotes (cheaper ask to sell
//    out, lower bid so we stop buying); symmetric when short. Past a hard
//    position cap we stop quoting the side that would grow the position.
#pragma once
#include <algorithm>
#include <cmath>

#include "me/types.hpp"

namespace me {

struct MmConfig {
    double base_half_spread = 2.0;        // baseline half-spread (ticks)
    Qty quote_size = 10;                  // size per side
    double inventory_skew_ticks = 0.02;   // ticks of skew per unit inventory
    int32_t max_inventory = 500;          // hard position cap
    double toxicity_alpha = 0.10;         // EWMA weight on the newest trade
    double toxicity_widen = 20.0;         // |EWMA| above which we start widening
    double toxicity_widen_ticks = 0.05;   // extra half-spread per unit over that
    double toxicity_pull = 50.0;          // |EWMA| above which we pull a side
};

struct Quote {
    Price bid_px = 0;
    Price ask_px = 0;
    Qty bid_qty = 0;
    Qty ask_qty = 0;
    bool pull_bid = false;  // don't post a bid this cycle
    bool pull_ask = false;
};

inline bool operator==(const Quote& a, const Quote& b) {
    return a.bid_px == b.bid_px && a.ask_px == b.ask_px &&
           a.bid_qty == b.bid_qty && a.ask_qty == b.ask_qty &&
           a.pull_bid == b.pull_bid && a.pull_ask == b.pull_ask;
}
inline bool operator!=(const Quote& a, const Quote& b) { return !(a == b); }

class MarketMaker {
public:
    explicit MarketMaker(MmConfig cfg = {}) : cfg_(cfg) {}

    // --- signals (static so they are easy to unit test) ---
    static double microprice(const TopOfBook& t) {
        const double qb = (double)t.bid_qty, qa = (double)t.ask_qty;
        if (qb + qa == 0.0) return t.mid();
        // bid price weighted by ASK size, ask price weighted by BID size.
        return ((double)t.bid_px * qa + (double)t.ask_px * qb) / (qb + qa);
    }
    static double imbalance(const TopOfBook& t) {  // [-1,1], + = bid-heavy
        const double qb = (double)t.bid_qty, qa = (double)t.ask_qty;
        if (qb + qa == 0.0) return 0.0;
        return (qb - qa) / (qb + qa);
    }

    // --- state updates ---
    // Every market trade updates the toxic-flow estimate.
    void on_market_trade(const Trade& t) {
        const double signed_qty =
            (t.aggressor_side == Side::Buy ? 1.0 : -1.0) * (double)t.qty;
        toxicity_ = (1.0 - cfg_.toxicity_alpha) * toxicity_ +
                    cfg_.toxicity_alpha * signed_qty;
    }
    // Our own fill moves inventory (+ when we buy, - when we sell).
    void on_fill(Side our_side, Qty qty) {
        inventory_ += (our_side == Side::Buy ? (int32_t)qty : -(int32_t)qty);
    }

    // --- the quote ---
    Quote quote(const TopOfBook& t) const {
        Quote q;
        if (!t.two_sided()) {  // no market -> stand aside
            q.pull_bid = q.pull_ask = true;
            return q;
        }
        const double fair = microprice(t);

        // Widen when toxic flow exceeds the threshold.
        const double tox = std::fabs(toxicity_);
        const double widen =
            tox > cfg_.toxicity_widen
                ? (tox - cfg_.toxicity_widen) * cfg_.toxicity_widen_ticks
                : 0.0;
        const double half = cfg_.base_half_spread + widen;

        // Skew both quotes against inventory.
        const double skew = cfg_.inventory_skew_ticks * (double)inventory_;

        double bid = fair - half - skew;
        double ask = fair + half - skew;

        q.bid_px = (Price)std::floor(bid);
        q.ask_px = (Price)std::ceil(ask);
        if (q.ask_px <= q.bid_px) q.ask_px = q.bid_px + 1;  // never cross
        if (q.bid_px < 0) q.bid_px = 0;
        q.bid_qty = cfg_.quote_size;
        q.ask_qty = cfg_.quote_size;

        // Hard inventory caps: stop growing the position further.
        if (inventory_ >= cfg_.max_inventory) q.pull_bid = true;
        if (inventory_ <= -cfg_.max_inventory) q.pull_ask = true;

        // Severe toxicity: pull the side being picked off.
        if (tox > cfg_.toxicity_pull) {
            if (toxicity_ > 0)
                q.pull_ask = true;  // buyers running through asks
            else
                q.pull_bid = true;  // sellers running through bids
        }
        return q;
    }

    int32_t inventory() const { return inventory_; }
    double toxicity() const { return toxicity_; }
    const MmConfig& config() const { return cfg_; }
    void reset() {
        inventory_ = 0;
        toxicity_ = 0.0;
    }

private:
    MmConfig cfg_;
    int32_t inventory_ = 0;
    double toxicity_ = 0.0;
};

}  // namespace me
