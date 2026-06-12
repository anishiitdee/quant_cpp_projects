// Event-driven backtester that models the things naive backtesters ignore.
//
// The rookie mistake is "price touched my limit => I got filled." Reality:
//
//  * Queue position. A resting limit order sits BEHIND the volume already at its
//    price. We only fill after that "volume ahead" trades through; a touch with
//    no through-volume fills nothing.
//
//  * Latency. The book you see is already in the past and your order/cancel
//    takes time to arrive. Decisions apply `latency_steps` later. If you decide
//    to cancel but the level gets eaten inside that window, you are filled
//    anyway -- a "missed cancel" (an adverse fill).
//
//  * Risk-adjusted PnL. We mark to market every step and report Sharpe, max
//    drawdown, and the per-step PnL distribution -- not just the final number.
#pragma once
#include <cstdint>
#include <deque>
#include <vector>

#include "me/stats.hpp"
#include "me/strategy.hpp"
#include "me/types.hpp"

namespace me {

// One aggressive print in the historical tape.
struct MktTrade {
    Price px;
    Qty qty;
    Side aggressor;  // Buy = lifted an offer, Sell = hit a bid
};

// The market state at one time step plus the prints that happened during it.
struct MarketStep {
    Price bid_px = 0;
    Qty bid_qty = 0;
    Price ask_px = 0;
    Qty ask_qty = 0;
    std::vector<MktTrade> trades;

    TopOfBook tob() const {
        TopOfBook t;
        t.has_bid = t.has_ask = true;
        t.bid_px = bid_px;
        t.bid_qty = bid_qty;
        t.ask_px = ask_px;
        t.ask_qty = ask_qty;
        return t;
    }
    double mid() const { return 0.5 * (double)(bid_px + ask_px); }
};

struct BacktestConfig {
    MmConfig mm;
    int latency_steps = 1;   // round-trip decision latency, in steps
    double tick_value = 1.0;  // currency per tick (for reporting only)
    double periods_per_year = 252.0 * 6.5 * 3600.0;  // ~1s steps -> annualize
};

struct BacktestResult {
    double final_pnl = 0.0;
    double sharpe = 0.0;
    double max_drawdown = 0.0;
    int32_t end_inventory = 0;
    uint64_t fills = 0;
    uint64_t buy_fills = 0;
    uint64_t sell_fills = 0;
    uint64_t filled_qty = 0;
    uint64_t missed_cancels = 0;  // got run over on an order we wanted gone
    uint64_t quotes_sent = 0;
    std::vector<double> equity;   // mark-to-market curve
    std::vector<double> returns;  // per-step PnL change
};

class Backtester {
public:
    explicit Backtester(BacktestConfig cfg = {}) : cfg_(cfg), mm_(cfg.mm) {}

    BacktestResult run(const std::vector<MarketStep>& tape) {
        BacktestResult r;
        r.equity.reserve(tape.size());
        r.returns.reserve(tape.size());
        double cash = 0.0;
        double prev_equity = 0.0;

        for (std::size_t t = 0; t < tape.size(); ++t) {
            const MarketStep& step = tape[t];

            // (1) Apply the newest decision that has finished travelling.
            apply_due_quotes((int)t, step);

            // (2) Match the historical prints against our resting orders, with
            //     queue position. Update cash/inventory.
            for (const MktTrade& tr : step.trades) {
                // Feed every print to the toxic-flow estimator.
                mm_.on_market_trade(Trade{tr.px, tr.qty, 0, 0, tr.aggressor});
                cash += fill_against(tr, r);
            }

            // (3) Decide new quotes from the now-current book. Only send a
            //     message when intent actually CHANGES (re-sending an unchanged
            //     quote every step would spam stale messages and wrongly clear
            //     in-flight cancels). The message arrives `latency_steps` later.
            const Quote want = mm_.quote(step.tob());
            if (!has_last_ || want != last_decided_) {
                schedule_quote((int)t, want);
                last_decided_ = want;
                has_last_ = true;
                r.quotes_sent++;
            }

            // (4) Mark to market and record the equity / return.
            const double equity = cash + (double)mm_.inventory() * step.mid();
            r.equity.push_back(equity);
            r.returns.push_back(equity - prev_equity);
            prev_equity = equity;
        }

        r.final_pnl = (r.equity.empty() ? 0.0 : r.equity.back()) * cfg_.tick_value;
        r.sharpe = sharpe(r.returns, cfg_.periods_per_year);
        r.max_drawdown = max_drawdown(r.equity) * cfg_.tick_value;
        r.end_inventory = mm_.inventory();
        return r;
    }

    const MarketMaker& strategy() const { return mm_; }

private:
    struct Resting {
        bool active = false;
        Price px = 0;
        Qty qty = 0;
        Qty vol_ahead = 0;       // queue position: size resting ahead of us
        bool cancel_in_flight = false;  // we have decided to pull/move this
    };
    struct InFlight {
        int apply_step;
        Quote q;
    };

    void schedule_quote(int now, const Quote& q) {
        // Mark a side as "cancel in flight" the moment we DECIDE to move/pull it,
        // not when the cancel arrives -- that gap is where missed cancels live.
        if (bid_.active && (q.pull_bid || q.bid_px != bid_.px))
            bid_.cancel_in_flight = true;
        if (ask_.active && (q.pull_ask || q.ask_px != ask_.px))
            ask_.cancel_in_flight = true;
        inflight_.push_back({now + cfg_.latency_steps, q});
    }

    void apply_due_quotes(int now, const MarketStep& step) {
        while (!inflight_.empty() && inflight_.front().apply_step <= now) {
            const Quote q = inflight_.front().q;
            inflight_.pop_front();
            reconcile(bid_, /*is_bid=*/true, q, step);
            reconcile(ask_, /*is_bid=*/false, q, step);
        }
    }

    void reconcile(Resting& side, bool is_bid, const Quote& q,
                   const MarketStep& step) {
        const bool pull = is_bid ? q.pull_bid : q.pull_ask;
        const Price px = is_bid ? q.bid_px : q.ask_px;
        const Qty qty = is_bid ? q.bid_qty : q.ask_qty;
        if (pull) {
            side = Resting{};  // cancelled
            return;
        }
        if (side.active && side.px == px) {
            side.qty = qty;               // refresh size, KEEP queue position
            side.cancel_in_flight = false;
            return;
        }
        // New price level -> fresh order at the back of that queue.
        side.active = true;
        side.px = px;
        side.qty = qty;
        side.cancel_in_flight = false;
        // Volume ahead = the market size already resting at our price (best L1).
        if (is_bid)
            side.vol_ahead = (px == step.bid_px) ? step.bid_qty : 0;
        else
            side.vol_ahead = (px == step.ask_px) ? step.ask_qty : 0;
    }

    // Apply one print; returns the cash delta from any fill it produces.
    double fill_against(const MktTrade& tr, BacktestResult& r) {
        // A print at our bid with a SELL aggressor can fill our bid (we buy).
        if (bid_.active && tr.px == bid_.px && tr.aggressor == Side::Sell)
            return take_fill(bid_, Side::Buy, tr.qty, r);
        // A print at our ask with a BUY aggressor can fill our ask (we sell).
        if (ask_.active && tr.px == ask_.px && tr.aggressor == Side::Buy)
            return take_fill(ask_, Side::Sell, tr.qty, r);
        return 0.0;
    }

    double take_fill(Resting& side, Side our_side, Qty print_qty,
                     BacktestResult& r) {
        // First the print eats the queue ahead of us.
        const Qty eaten = std::min(print_qty, side.vol_ahead);
        side.vol_ahead -= eaten;
        Qty avail = print_qty - eaten;
        if (avail == 0) return 0.0;  // touched, but our queue did not clear

        const Qty fill = std::min(avail, side.qty);
        if (fill == 0) return 0.0;
        side.qty -= fill;

        mm_.on_fill(our_side, fill);
        r.fills++;
        r.filled_qty += fill;
        if (side.cancel_in_flight) r.missed_cancels++;  // adverse: too slow to cancel

        double cash_delta;
        if (our_side == Side::Buy) {
            r.buy_fills++;
            cash_delta = -(double)fill * (double)side.px;  // we paid
        } else {
            r.sell_fills++;
            cash_delta = (double)fill * (double)side.px;   // we received
        }
        if (side.qty == 0) side.active = false;  // fully filled
        return cash_delta;
    }

    BacktestConfig cfg_;
    MarketMaker mm_;
    Resting bid_, ask_;
    std::deque<InFlight> inflight_;
    Quote last_decided_{};
    bool has_last_ = false;
};

// ---- deterministic synthetic tape generator (for the demo and tests) ----
//
// Two regimes so the strategy's adverse-selection defense actually matters:
//
//   * CALM: balanced two-sided flow, gently mean-reverting price. A market maker
//     quoting the touch round-trips and EARNS the spread here.
//   * TOXIC BURST: every `burst_period` steps an informed trader sweeps one side
//     with large prints and the price trends hard. An undefended MM gets run
//     over; a defended MM sees toxicity spike and pulls the side in time.
struct GenConfig {
    std::size_t steps = 200000;
    Price start_mid = 10000;
    Price half_spread = 1;        // touch is mid +/- 1 tick
    Qty l1_size = 30;             // resting size ahead of us at the touch
    Qty calm_trade = 15;          // print size in calm regime
    Qty toxic_trade = 130;        // print size during a burst
    double calm_trade_prob = 0.7; // chance of a calm print each step
    uint32_t burst_period = 2500; // a burst begins every this-many steps
    uint32_t burst_len = 40;      // and lasts this many steps
    uint64_t seed = 0xC0FFEE;
};

inline std::vector<MarketStep> generate_market(const GenConfig& g) {
    std::vector<MarketStep> tape;
    tape.reserve(g.steps);
    uint64_t s = g.seed ? g.seed : 1;
    auto rng = [&s]() {
        s ^= s << 13;
        s ^= s >> 7;
        s ^= s << 17;
        return (uint32_t)(s >> 32);
    };
    double mid = (double)g.start_mid;
    int burst_dir = 1;
    for (std::size_t i = 0; i < g.steps; ++i) {
        const uint32_t phase = (uint32_t)(i % g.burst_period);
        const bool in_burst = phase < g.burst_len;
        if (phase == 0) burst_dir = (rng() & 1) ? 1 : -1;  // pick a direction

        if (in_burst) {
            mid += (double)burst_dir * (0.5 + (double)(rng() % 2));  // trend hard
        } else {
            mid += ((int)(rng() % 3) - 1) * 0.3;  // gentle mean-revert-ish walk
        }
        if (mid < 100.0) mid = 100.0;

        MarketStep step;
        const Price m = (Price)mid;
        step.bid_px = m - g.half_spread;
        step.ask_px = m + g.half_spread;
        step.bid_qty = g.l1_size + (rng() % g.l1_size);
        step.ask_qty = g.l1_size + (rng() % g.l1_size);

        if (in_burst) {
            // One-sided informed sweep.
            MktTrade tr;
            tr.aggressor = burst_dir > 0 ? Side::Buy : Side::Sell;
            tr.px = burst_dir > 0 ? step.ask_px : step.bid_px;
            tr.qty = g.toxic_trade + (rng() % g.toxic_trade);
            step.trades.push_back(tr);
        } else if ((rng() % 100) < (uint32_t)(g.calm_trade_prob * 100)) {
            // Balanced flow: hits both of our quotes over time -> spread capture.
            const bool buy = (rng() & 1);
            MktTrade tr;
            tr.aggressor = buy ? Side::Buy : Side::Sell;
            tr.px = buy ? step.ask_px : step.bid_px;
            tr.qty = g.calm_trade + (rng() % g.calm_trade);
            step.trades.push_back(tr);
        }
        tape.push_back(std::move(step));
    }
    return tape;
}

}  // namespace me
