// Zero-copy serialization.
//
// Allocating a fresh std::vector<uint8_t> per outbound order would call the
// allocator on the hot path -> latency spike. Instead we pre-allocate one large
// byte block at startup and, when an order is ready to fire, cast the message
// struct directly over the next free slot and fill its fields in place. No
// allocation, no memcpy from a temporary -- the bytes are built where they will
// be handed to the socket.
//
// The arena is a ring of slots so a draining sender can reuse space; build_*()
// returns a pointer INTO the arena that is valid until the slot is reused.
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "gw/protocol.hpp"

namespace gw {

class WireArena {
public:
    explicit WireArena(std::size_t bytes = 1 << 20) : cap_(bytes) {
        buf_ = new uint8_t[cap_];
    }
    ~WireArena() { delete[] buf_; }
    WireArena(const WireArena&) = delete;
    WireArena& operator=(const WireArena&) = delete;

    // Reserve `n` contiguous bytes, wrapping at the end of the arena. Returns a
    // pointer into the pre-allocated block -- never allocates.
    uint8_t* reserve(std::size_t n) {
        if (n > cap_) return nullptr;
        if (head_ + n > cap_) head_ = 0;  // wrap
        uint8_t* p = buf_ + head_;
        head_ += n;
        bytes_written_ += n;
        return p;
    }

    // Place a T over a fresh slot and return a typed pointer to fill in place.
    template <class T>
    T* place() {
        return reinterpret_cast<T*>(reserve(sizeof(T)));
    }

    std::size_t capacity() const { return cap_; }
    uint64_t bytes_written() const { return bytes_written_; }

private:
    uint8_t* buf_;
    std::size_t cap_;
    std::size_t head_ = 0;
    uint64_t bytes_written_ = 0;
};

// A built message: a pointer into the arena plus its length, ready for the
// socket. No ownership, no copy.
struct WireMsg {
    const uint8_t* data;
    uint16_t len;
};

// Builds protocol messages directly into a WireArena. Each build_* writes the
// struct in place via the typed pointer and returns the {ptr,len} to send.
class OrderSerializer {
public:
    explicit OrderSerializer(WireArena& arena) : arena_(arena) {}

    WireMsg enter(uint32_t seq, OrderId id, Ticker ticker, Side side, Price px,
                  Qty qty, Tif tif = Tif::Day) {
        EnterOrder* m = arena_.place<EnterOrder>();
        m->hdr.type = (uint8_t)OutType::Enter;
        m->hdr.length = (uint16_t)sizeof(EnterOrder);
        m->hdr.seq = seq;
        m->order_id = id;
        m->ticker = ticker;
        m->side = (uint8_t)side;
        m->price = px;
        m->qty = qty;
        m->tif = (uint8_t)tif;
        return {reinterpret_cast<const uint8_t*>(m), (uint16_t)sizeof(EnterOrder)};
    }

    WireMsg cancel(uint32_t seq, OrderId id) {
        CancelOrder* m = arena_.place<CancelOrder>();
        m->hdr.type = (uint8_t)OutType::Cancel;
        m->hdr.length = (uint16_t)sizeof(CancelOrder);
        m->hdr.seq = seq;
        m->order_id = id;
        return {reinterpret_cast<const uint8_t*>(m), (uint16_t)sizeof(CancelOrder)};
    }

    WireMsg replace(uint32_t seq, OrderId id, OrderId new_id, Price new_px,
                    Qty new_qty) {
        ReplaceOrder* m = arena_.place<ReplaceOrder>();
        m->hdr.type = (uint8_t)OutType::Replace;
        m->hdr.length = (uint16_t)sizeof(ReplaceOrder);
        m->hdr.seq = seq;
        m->order_id = id;
        m->new_order_id = new_id;
        m->new_price = new_px;
        m->new_qty = new_qty;
        return {reinterpret_cast<const uint8_t*>(m),
                (uint16_t)sizeof(ReplaceOrder)};
    }

private:
    WireArena& arena_;
};

}  // namespace gw
