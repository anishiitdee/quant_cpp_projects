// On-the-wire binary market-data protocol (a compact, ITCH/MoldUDP64-style
// feed). Exchanges blast these structs over UDP multicast; we read them in
// place with reinterpret_cast and #pragma pack so there is no field-by-field
// deserialization and no padding surprises.
//
// A datagram = MoldHeader followed by `msg_count` variable-length messages,
// each prefixed by a 1-byte type tag. The header carries the sequence number
// of the *first* message so a downstream parser can detect dropped packets.
#pragma once
#include <cstdint>

namespace mdh {

constexpr uint16_t kMagic = 0xCAFE;
constexpr uint32_t kMaxPacketBytes = 1500;  // one Ethernet MTU

enum class MsgType : uint8_t {
    AddOrder = 'A',
    CancelOrder = 'X',
    Trade = 'T',
};

enum class Side : uint8_t { Buy = 'B', Sell = 'S' };

#pragma pack(push, 1)

struct MoldHeader {
    uint16_t magic;      // kMagic
    uint16_t msg_count;  // number of messages in this datagram
    uint32_t seq;        // sequence number of the FIRST message
    uint64_t send_tsc;   // sender's timestamp counter (for tick-to-parse)
};

struct MsgAdd {
    uint8_t  type;         // 'A'
    uint32_t symbol_id;
    uint64_t order_id;
    uint8_t  side;         // 'B' / 'S'
    int32_t  price_ticks;  // fixed-point price expressed in ticks
    uint32_t qty;
};

struct MsgCancel {
    uint8_t  type;       // 'X'
    uint32_t symbol_id;
    uint64_t order_id;
    uint32_t qty;        // remaining qty cancelled
};

struct MsgTrade {
    uint8_t  type;         // 'T'
    uint32_t symbol_id;
    int32_t  price_ticks;
    uint32_t qty;
};

#pragma pack(pop)

static_assert(sizeof(MoldHeader) == 16, "MoldHeader must be tightly packed");
static_assert(sizeof(MsgAdd) == 22, "MsgAdd must be tightly packed");
static_assert(sizeof(MsgCancel) == 17, "MsgCancel must be tightly packed");
static_assert(sizeof(MsgTrade) == 13, "MsgTrade must be tightly packed");

// Wire size of a message given its leading type byte (0 == unknown/invalid).
inline uint32_t msg_wire_size(uint8_t type) {
    switch (type) {
        case (uint8_t)MsgType::AddOrder:    return sizeof(MsgAdd);
        case (uint8_t)MsgType::CancelOrder: return sizeof(MsgCancel);
        case (uint8_t)MsgType::Trade:       return sizeof(MsgTrade);
        default:                            return 0;
    }
}

}  // namespace mdh
