#include "mdh/protocol.hpp"
#include "test_framework.hpp"

using namespace mdh;

TEST(protocol_struct_sizes_are_packed) {
    // #pragma pack(1) must remove all padding so reinterpret_cast over the wire
    // reads the exact bytes the exchange sent.
    CHECK_EQ(sizeof(MoldHeader), (std::size_t)16);
    CHECK_EQ(sizeof(MsgAdd), (std::size_t)22);
    CHECK_EQ(sizeof(MsgCancel), (std::size_t)17);
    CHECK_EQ(sizeof(MsgTrade), (std::size_t)13);
}

TEST(protocol_wire_size_lookup) {
    CHECK_EQ(msg_wire_size((uint8_t)MsgType::AddOrder), (uint32_t)sizeof(MsgAdd));
    CHECK_EQ(msg_wire_size((uint8_t)MsgType::CancelOrder),
             (uint32_t)sizeof(MsgCancel));
    CHECK_EQ(msg_wire_size((uint8_t)MsgType::Trade), (uint32_t)sizeof(MsgTrade));
    CHECK_EQ(msg_wire_size((uint8_t)'?'), (uint32_t)0);  // unknown
}

TEST(protocol_reinterpret_roundtrip) {
    // Lay an Add down in a byte buffer, read it back through a pointer cast.
    uint8_t buf[64] = {};
    auto* a = reinterpret_cast<MsgAdd*>(buf);
    a->type = (uint8_t)MsgType::AddOrder;
    a->symbol_id = 42;
    a->order_id = 0x1122334455667788ull;
    a->side = (uint8_t)Side::Buy;
    a->price_ticks = -123;
    a->qty = 999;

    const auto* b = reinterpret_cast<const MsgAdd*>(buf);
    CHECK_EQ(b->symbol_id, (uint32_t)42);
    CHECK_EQ(b->order_id, 0x1122334455667788ull);
    CHECK_EQ(b->side, (uint8_t)Side::Buy);
    CHECK_EQ(b->price_ticks, -123);
    CHECK_EQ(b->qty, (uint32_t)999);
}
