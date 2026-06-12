// Outbound order-entry wire protocol -- a compact binary format in the spirit of
// NASDAQ OUCH / FIX Binary. Exchanges do not accept JSON or text; they want
// dense fixed-layout structs. #pragma pack(1) removes padding so we can lay a
// struct directly over the send buffer (see serializer.hpp) with no field-by-
// field encoding and no memcpy.
#pragma once
#include <cstdint>

namespace gw {

using Price = int32_t;   // ticks
using Qty = uint32_t;
using OrderId = uint64_t;
using Ticker = uint16_t;

enum class Side : uint8_t { Buy = 'B', Sell = 'S' };

enum class OutType : uint8_t {
    Enter = 'O',   // enter a new order
    Cancel = 'X',  // cancel an existing order
    Replace = 'U', // replace (modify) price/qty
};

// Time-in-force for an entered order.
enum class Tif : uint8_t { Day = 0, IOC = 1, FOK = 2 };

#pragma pack(push, 1)

// Every outbound message starts with this so the far side can frame the stream.
struct MsgHeader {
    uint8_t type;     // OutType
    uint16_t length;  // total message length including this header
    uint32_t seq;     // client sequence number
};

struct EnterOrder {
    MsgHeader hdr;     // type = 'O'
    OrderId order_id;  // client order id (token)
    Ticker ticker;
    uint8_t side;      // Side
    Price price;       // ticks
    Qty qty;
    uint8_t tif;       // Tif
};

struct CancelOrder {
    MsgHeader hdr;     // type = 'X'
    OrderId order_id;
};

struct ReplaceOrder {
    MsgHeader hdr;       // type = 'U'
    OrderId order_id;    // existing token
    OrderId new_order_id;
    Price new_price;
    Qty new_qty;
};

#pragma pack(pop)

static_assert(sizeof(MsgHeader) == 7, "MsgHeader must be packed");
static_assert(sizeof(EnterOrder) == 7 + 8 + 2 + 1 + 4 + 4 + 1, "EnterOrder packed");
static_assert(sizeof(CancelOrder) == 7 + 8, "CancelOrder packed");
static_assert(sizeof(ReplaceOrder) == 7 + 8 + 8 + 4 + 4, "ReplaceOrder packed");

}  // namespace gw
