#include "gw/protocol.hpp"
#include "test_framework.hpp"

using namespace gw;

TEST(proto_sizes_are_packed) {
    CHECK_EQ(sizeof(MsgHeader), (std::size_t)7);
    CHECK_EQ(sizeof(EnterOrder), (std::size_t)27);
    CHECK_EQ(sizeof(CancelOrder), (std::size_t)15);
    CHECK_EQ(sizeof(ReplaceOrder), (std::size_t)31);
}

TEST(proto_reinterpret_layout) {
    // Lay an EnterOrder over a byte buffer and read it back via pointer cast --
    // exactly how the far side decodes it off the socket.
    uint8_t buf[64] = {};
    auto* m = reinterpret_cast<EnterOrder*>(buf);
    m->hdr.type = (uint8_t)OutType::Enter;
    m->hdr.length = sizeof(EnterOrder);
    m->hdr.seq = 0xAABBCCDD;
    m->order_id = 0x1122334455667788ull;
    m->ticker = 42;
    m->side = (uint8_t)Side::Buy;
    m->price = -5;
    m->qty = 1000;
    m->tif = (uint8_t)Tif::IOC;

    const auto* r = reinterpret_cast<const EnterOrder*>(buf);
    CHECK_EQ(r->hdr.type, (uint8_t)'O');
    CHECK_EQ(r->hdr.seq, (uint32_t)0xAABBCCDD);
    CHECK_EQ(r->order_id, 0x1122334455667788ull);
    CHECK_EQ(r->ticker, (Ticker)42);
    CHECK_EQ(r->price, -5);
    CHECK_EQ(r->qty, (Qty)1000);
    CHECK_EQ(r->tif, (uint8_t)Tif::IOC);
    // The type byte is at offset 0 (no leading padding).
    CHECK_EQ(buf[0], (uint8_t)'O');
}
