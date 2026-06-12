#include "gw/serializer.hpp"
#include "test_framework.hpp"

using namespace gw;

TEST(serializer_enter_writes_in_place) {
    WireArena arena(4096);
    OrderSerializer ser(arena);
    WireMsg m = ser.enter(7, 1001, 5, Side::Sell, 12345, 50, Tif::FOK);

    CHECK_EQ(m.len, (uint16_t)sizeof(EnterOrder));
    // The returned pointer is INTO the arena (zero-copy), not a fresh buffer.
    const auto* e = reinterpret_cast<const EnterOrder*>(m.data);
    CHECK_EQ(e->hdr.type, (uint8_t)'O');
    CHECK_EQ(e->hdr.seq, (uint32_t)7);
    CHECK_EQ(e->order_id, (OrderId)1001);
    CHECK_EQ(e->ticker, (Ticker)5);
    CHECK_EQ(e->side, (uint8_t)Side::Sell);
    CHECK_EQ(e->price, 12345);
    CHECK_EQ(e->qty, (Qty)50);
    CHECK_EQ(e->tif, (uint8_t)Tif::FOK);
}

TEST(serializer_cancel_and_replace) {
    WireArena arena(4096);
    OrderSerializer ser(arena);

    WireMsg c = ser.cancel(8, 1001);
    const auto* cc = reinterpret_cast<const CancelOrder*>(c.data);
    CHECK_EQ(cc->hdr.type, (uint8_t)'X');
    CHECK_EQ(cc->order_id, (OrderId)1001);
    CHECK_EQ(c.len, (uint16_t)sizeof(CancelOrder));

    WireMsg r = ser.replace(9, 1001, 2002, 999, 25);
    const auto* rr = reinterpret_cast<const ReplaceOrder*>(r.data);
    CHECK_EQ(rr->hdr.type, (uint8_t)'U');
    CHECK_EQ(rr->order_id, (OrderId)1001);
    CHECK_EQ(rr->new_order_id, (OrderId)2002);
    CHECK_EQ(rr->new_price, 999);
    CHECK_EQ(rr->new_qty, (Qty)25);
}

TEST(serializer_consecutive_messages_get_distinct_slots) {
    WireArena arena(4096);
    OrderSerializer ser(arena);
    WireMsg a = ser.enter(1, 1, 0, Side::Buy, 100, 1);
    WireMsg b = ser.enter(2, 2, 0, Side::Buy, 200, 2);
    CHECK_TRUE(a.data != b.data);                  // different memory
    CHECK_TRUE(b.data == a.data + sizeof(EnterOrder));  // contiguous
    // Both still readable -> the first was not overwritten.
    CHECK_EQ(reinterpret_cast<const EnterOrder*>(a.data)->price, 100);
    CHECK_EQ(reinterpret_cast<const EnterOrder*>(b.data)->price, 200);
}

TEST(serializer_never_allocates_just_wraps) {
    // A small arena driven well past its capacity must wrap, not grow.
    WireArena arena(256);
    OrderSerializer ser(arena);
    const std::size_t cap = arena.capacity();
    for (int i = 0; i < 100000; ++i) ser.enter((uint32_t)i, i, 0, Side::Buy, 100, 1);
    CHECK_EQ(arena.capacity(), cap);                       // fixed block
    CHECK_TRUE(arena.bytes_written() >= 100000ull * sizeof(EnterOrder));
}
