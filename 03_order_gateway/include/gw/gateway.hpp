// The order gateway: glue that takes a trading-strategy signal and turns it into
// bytes on the wire, while measuring tick-to-trade.
//
// "Tick-to-trade" is the holy-grail HFT metric: the time from seeing the market
// (ingress) to firing the order (dispatch). We stamp the CPU's cycle counter at
// three boundaries -- Ingress, Risk-done, Dispatch -- using rdtsc (not
// clock_gettime, whose ~20-50ns syscall would pollute the very thing we measure)
// and drop the raw cycle counts into a lock-free SPSC queue. A background thread
// drains that queue and builds the histograms, keeping all formatting off the
// hot path so it cannot perturb the latency.
#pragma once
#include <cstdint>

#include "gw/rdtsc.hpp"
#include "gw/risk_engine.hpp"
#include "gw/serializer.hpp"
#include "gw/spsc_ring.hpp"

namespace gw {

// Raw cycle counts at the three boundaries for one order. The background thread
// turns these into latencies; the hot path never subtracts or formats.
struct TickToTrade {
    uint64_t t_ingress;   // saw the signal
    uint64_t t_risk;      // risk check complete
    uint64_t t_dispatch;  // bytes ready for the socket
    uint8_t reject;       // Reject reason (0 = accepted/sent)
};

template <std::size_t RingCap>
using SampleRing = SpscRing<TickToTrade, RingCap>;

// Dispatcher is any callable: void(const WireMsg&). In production it writes to
// the socket; in tests/benchmarks it touches the bytes so nothing is elided.
template <std::size_t RingCap, class Dispatcher>
class Gateway {
public:
    Gateway(RiskEngine& risk, OrderSerializer& ser, SampleRing<RingCap>& samples,
            Dispatcher dispatch)
        : risk_(risk), ser_(ser), samples_(samples), dispatch_(dispatch) {}

    // Process one order-entry decision. Returns the risk verdict. Always emits a
    // timing sample (even on reject) so the histogram reflects the full load.
    Reject on_signal(uint32_t seq, OrderId id, Ticker ticker, Side side,
                     Price px, Qty qty) {
        const uint64_t t0 = read_tsc();                       // Ingress
        const Reject rj = risk_.check(ticker, side, px, qty);
        const uint64_t t1 = read_tsc();                       // Risk done
        if (rj == Reject::Accept) {
            const WireMsg m = ser_.enter(seq, id, ticker, side, px, qty);
            dispatch_(m);  // hand bytes to the socket
        }
        const uint64_t t2 = read_tsc();                       // Dispatch
        // Non-blocking: if the sampler can't keep up we drop the sample rather
        // than stall the trading path.
        samples_.try_push(TickToTrade{t0, t1, t2, (uint8_t)rj});
        return rj;
    }

private:
    RiskEngine& risk_;
    OrderSerializer& ser_;
    SampleRing<RingCap>& samples_;
    Dispatcher dispatch_;
};

// Convenience factory so callers don't have to spell out the Dispatcher type.
template <std::size_t RingCap, class Dispatcher>
Gateway<RingCap, Dispatcher> make_gateway(RiskEngine& risk, OrderSerializer& ser,
                                          SampleRing<RingCap>& samples,
                                          Dispatcher d) {
    return Gateway<RingCap, Dispatcher>(risk, ser, samples, d);
}

}  // namespace gw
