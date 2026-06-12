// Binary feed parser with sequence-gap detection.
//
// parse_packet() walks a datagram in place -- no copies, no allocation. Each
// message is read by reinterpret_cast onto the receive buffer and handed to a
// user Handler by const-ref. The Handler is a template parameter so the calls
// inline; there is no std::function indirection on the hot path.
//
// Sequence-gap logic mirrors a real feed: the header carries the seq of the
// first message and the count of messages, so the next datagram is expected at
// seq + count. A higher seq => packets were dropped by a switch (we log a gap
// and how many messages were missed, then resync). A lower seq => a duplicate
// or stale retransmit, which we drop.
//
// A Handler must provide:
//     void on_add(const MsgAdd&);
//     void on_cancel(const MsgCancel&);
//     void on_trade(const MsgTrade&);
//     void on_gap(uint32_t expected, uint32_t got);   // optional behaviour
#pragma once
#include <cstddef>
#include <cstdint>

#include "mdh/protocol.hpp"

namespace mdh {

struct FeedStats {
    uint64_t packets = 0;       // well-formed datagrams accepted
    uint64_t messages = 0;      // messages dispatched to the handler
    uint64_t bytes = 0;         // total accepted bytes
    uint64_t gaps = 0;          // number of gap events
    uint64_t missing = 0;       // total messages estimated missing across gaps
    uint64_t duplicates = 0;    // stale/duplicate datagrams dropped
    uint64_t bad_packets = 0;   // malformed datagrams rejected
};

// A do-nothing handler you can inherit from to ignore message types you do not
// care about.
struct NullHandler {
    void on_add(const MsgAdd&) {}
    void on_cancel(const MsgCancel&) {}
    void on_trade(const MsgTrade&) {}
    void on_gap(uint32_t, uint32_t) {}
};

class FeedParser {
public:
    // Parse one datagram. Returns true if it was accepted (well-formed and not
    // a duplicate), false otherwise. Bounds are checked on every message so a
    // truncated/corrupt packet can never read out of bounds.
    template <class Handler>
    bool parse_packet(const uint8_t* data, std::size_t len, Handler& h) {
        if (len < sizeof(MoldHeader)) {
            stats_.bad_packets++;
            return false;
        }
        const auto* hdr = reinterpret_cast<const MoldHeader*>(data);
        if (hdr->magic != kMagic) {
            stats_.bad_packets++;
            return false;
        }

        if (!have_seq_) {
            expected_ = hdr->seq;
            have_seq_ = true;
        }
        if (hdr->seq != expected_) {
            if (seq_gt(hdr->seq, expected_)) {
                stats_.gaps++;
                stats_.missing += (uint64_t)(hdr->seq - expected_);
                h.on_gap(expected_, hdr->seq);
                expected_ = hdr->seq;  // resync forward
            } else {
                stats_.duplicates++;  // stale retransmit / dup
                return false;
            }
        }

        const uint8_t* p = data + sizeof(MoldHeader);
        const uint8_t* end = data + len;
        const uint16_t n = hdr->msg_count;
        uint16_t parsed = 0;
        for (; parsed < n; ++parsed) {
            if (p >= end) break;  // count claimed more than the bytes hold
            const uint8_t type = *p;
            const uint32_t sz = msg_wire_size(type);
            if (sz == 0 || p + sz > end) {
                stats_.bad_packets++;
                return false;  // unknown type or truncated message
            }
            switch (type) {
                case (uint8_t)MsgType::AddOrder:
                    h.on_add(*reinterpret_cast<const MsgAdd*>(p));
                    break;
                case (uint8_t)MsgType::CancelOrder:
                    h.on_cancel(*reinterpret_cast<const MsgCancel*>(p));
                    break;
                case (uint8_t)MsgType::Trade:
                    h.on_trade(*reinterpret_cast<const MsgTrade*>(p));
                    break;
                default:
                    stats_.bad_packets++;
                    return false;
            }
            p += sz;
            stats_.messages++;
        }

        // Advance the expected sequence by the messages this packet carried.
        expected_ += n;
        stats_.packets++;
        stats_.bytes += len;
        return true;
    }

    const FeedStats& stats() const { return stats_; }
    uint32_t expected_seq() const { return expected_; }
    void reset() {
        expected_ = 0;
        have_seq_ = false;
        stats_ = FeedStats{};
    }

private:
    // Wrap-around-safe "a is ahead of b" for 32-bit sequence numbers.
    static bool seq_gt(uint32_t a, uint32_t b) {
        return (int32_t)(a - b) > 0;
    }

    uint32_t expected_ = 0;
    bool have_seq_ = false;
    FeedStats stats_;
};

}  // namespace mdh
