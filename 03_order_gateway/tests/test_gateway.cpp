#include <vector>

#include "gw/gateway.hpp"
#include "test_framework.hpp"

using namespace gw;

namespace {
// Records the last dispatched message and counts dispatches.
struct CaptureDispatcher {
    std::vector<uint8_t>* last;
    int* count;
    void operator()(const WireMsg& m) {
        last->assign(m.data, m.data + m.len);
        (*count)++;
    }
};

RiskEngine make_engine() {
    RiskEngine r(2);
    RiskLimits L;
    L.max_order_qty = 100;
    L.band_lo = 9000;
    L.band_hi = 11000;
    L.max_position = 500;
    r.set_limits(0, L);
    return r;
}
}  // namespace

TEST(gateway_accept_dispatches_and_records_sample) {
    RiskEngine risk = make_engine();
    WireArena arena(4096);
    OrderSerializer ser(arena);
    SampleRing<1024> ring;
    std::vector<uint8_t> last;
    int count = 0;
    auto gw = make_gateway(risk, ser, ring, CaptureDispatcher{&last, &count});

    Reject rj = gw.on_signal(1, 7777, 0, Side::Buy, 10000, 50);
    CHECK_TRUE(rj == Reject::Accept);
    CHECK_EQ(count, 1);  // dispatched

    const auto* e = reinterpret_cast<const EnterOrder*>(last.data());
    CHECK_EQ(e->order_id, (OrderId)7777);
    CHECK_EQ(e->price, 10000);
    CHECK_EQ(e->qty, (Qty)50);

    TickToTrade s;
    CHECK_TRUE(ring.try_pop(s));
    CHECK_EQ(s.reject, (uint8_t)Reject::Accept);
    CHECK_TRUE(s.t_ingress <= s.t_risk);
    CHECK_TRUE(s.t_risk <= s.t_dispatch);
}

TEST(gateway_reject_does_not_dispatch_but_samples) {
    RiskEngine risk = make_engine();
    WireArena arena(4096);
    OrderSerializer ser(arena);
    SampleRing<1024> ring;
    std::vector<uint8_t> last;
    int count = 0;
    auto gw = make_gateway(risk, ser, ring, CaptureDispatcher{&last, &count});

    Reject rj = gw.on_signal(1, 7777, 0, Side::Buy, 10000, 9999);  // oversize
    CHECK_TRUE(rj == Reject::MaxOrderQty);
    CHECK_EQ(count, 0);  // NOT dispatched

    TickToTrade s;
    CHECK_TRUE(ring.try_pop(s));
    CHECK_EQ(s.reject, (uint8_t)Reject::MaxOrderQty);
    CHECK_TRUE(s.t_ingress <= s.t_risk);
    CHECK_TRUE(s.t_risk <= s.t_dispatch);
}

TEST(gateway_timestamps_are_monotonic_across_many) {
    RiskEngine risk = make_engine();
    WireArena arena(1 << 16);
    OrderSerializer ser(arena);
    SampleRing<4096> ring;
    std::vector<uint8_t> last;
    int count = 0;
    auto gw = make_gateway(risk, ser, ring, CaptureDispatcher{&last, &count});

    uint64_t prev_ingress = 0;
    for (int i = 0; i < 2000; ++i) {
        gw.on_signal((uint32_t)i, (OrderId)i, 0, Side::Buy, 10000, 1);
        TickToTrade s;
        if (ring.try_pop(s)) {
            CHECK_TRUE(s.t_ingress >= prev_ingress);  // counter never rewinds
            CHECK_TRUE(s.t_dispatch >= s.t_ingress);
            prev_ingress = s.t_ingress;
        }
    }
    CHECK_TRUE(count > 0);
}
