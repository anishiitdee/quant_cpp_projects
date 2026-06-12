#include <cstring>
#include <vector>

#include "mdh/parser.hpp"
#include "mdh/protocol.hpp"
#include "test_framework.hpp"

using namespace mdh;

namespace {

struct Recorder {
    int adds = 0, cancels = 0, trades = 0, gaps = 0;
    uint32_t last_expected = 0, last_got = 0;
    void on_add(const MsgAdd&) { adds++; }
    void on_cancel(const MsgCancel&) { cancels++; }
    void on_trade(const MsgTrade&) { trades++; }
    void on_gap(uint32_t e, uint32_t g) {
        gaps++;
        last_expected = e;
        last_got = g;
    }
};

// Build a datagram with `n_add` adds then `n_cancel` cancels, header seq = seq.
std::vector<uint8_t> make_packet(uint32_t seq, int n_add, int n_cancel,
                                 int n_trade = 0) {
    std::vector<uint8_t> buf(2048, 0);
    auto* h = reinterpret_cast<MoldHeader*>(buf.data());
    h->magic = kMagic;
    h->msg_count = (uint16_t)(n_add + n_cancel + n_trade);
    h->seq = seq;
    h->send_tsc = 0;
    uint8_t* p = buf.data() + sizeof(MoldHeader);
    for (int i = 0; i < n_add; ++i) {
        auto* a = reinterpret_cast<MsgAdd*>(p);
        a->type = (uint8_t)MsgType::AddOrder;
        a->symbol_id = 1;
        a->order_id = (uint64_t)(seq + i);
        a->side = (uint8_t)Side::Buy;
        a->price_ticks = 100;
        a->qty = 10;
        p += sizeof(MsgAdd);
    }
    for (int i = 0; i < n_cancel; ++i) {
        auto* c = reinterpret_cast<MsgCancel*>(p);
        c->type = (uint8_t)MsgType::CancelOrder;
        c->symbol_id = 1;
        c->order_id = 1;
        c->qty = 5;
        p += sizeof(MsgCancel);
    }
    for (int i = 0; i < n_trade; ++i) {
        auto* t = reinterpret_cast<MsgTrade*>(p);
        t->type = (uint8_t)MsgType::Trade;
        t->symbol_id = 1;
        t->price_ticks = 100;
        t->qty = 3;
        p += sizeof(MsgTrade);
    }
    buf.resize((std::size_t)(p - buf.data()));
    return buf;
}

}  // namespace

TEST(parser_happy_path_counts_messages) {
    FeedParser parser;
    Recorder rec;
    auto p0 = make_packet(0, 3, 2, 1);
    CHECK_TRUE(parser.parse_packet(p0.data(), p0.size(), rec));
    CHECK_EQ(rec.adds, 3);
    CHECK_EQ(rec.cancels, 2);
    CHECK_EQ(rec.trades, 1);
    CHECK_EQ(parser.stats().messages, (uint64_t)6);
    CHECK_EQ(parser.stats().packets, (uint64_t)1);
    CHECK_EQ(parser.expected_seq(), (uint32_t)6);
}

TEST(parser_sequential_packets_no_gap) {
    FeedParser parser;
    Recorder rec;
    auto a = make_packet(0, 2, 0);   // seq 0, 2 msgs -> next expected 2
    auto b = make_packet(2, 1, 1);   // seq 2, 2 msgs -> next expected 4
    CHECK_TRUE(parser.parse_packet(a.data(), a.size(), rec));
    CHECK_TRUE(parser.parse_packet(b.data(), b.size(), rec));
    CHECK_EQ(rec.gaps, 0);
    CHECK_EQ(parser.stats().gaps, (uint64_t)0);
    CHECK_EQ(parser.expected_seq(), (uint32_t)4);
}

TEST(parser_detects_sequence_gap) {
    FeedParser parser;
    Recorder rec;
    auto a = make_packet(0, 2, 0);    // next expected = 2
    auto b = make_packet(9, 1, 0);    // jumps to 9 -> 7 missing
    CHECK_TRUE(parser.parse_packet(a.data(), a.size(), rec));
    CHECK_TRUE(parser.parse_packet(b.data(), b.size(), rec));
    CHECK_EQ(rec.gaps, 1);
    CHECK_EQ(rec.last_expected, (uint32_t)2);
    CHECK_EQ(rec.last_got, (uint32_t)9);
    CHECK_EQ(parser.stats().gaps, (uint64_t)1);
    CHECK_EQ(parser.stats().missing, (uint64_t)7);
    // After resync, expected advances by b's msg_count from 9.
    CHECK_EQ(parser.expected_seq(), (uint32_t)10);
}

TEST(parser_drops_duplicate_or_stale) {
    FeedParser parser;
    Recorder rec;
    auto a = make_packet(5, 2, 0);  // establishes expected = 5 then 7
    CHECK_TRUE(parser.parse_packet(a.data(), a.size(), rec));
    auto dup = make_packet(5, 2, 0);  // stale: seq < expected(7)
    CHECK_FALSE(parser.parse_packet(dup.data(), dup.size(), rec));
    CHECK_EQ(parser.stats().duplicates, (uint64_t)1);
}

TEST(parser_rejects_bad_magic) {
    FeedParser parser;
    Recorder rec;
    auto p = make_packet(0, 1, 0);
    reinterpret_cast<MoldHeader*>(p.data())->magic = 0x0000;
    CHECK_FALSE(parser.parse_packet(p.data(), p.size(), rec));
    CHECK_EQ(parser.stats().bad_packets, (uint64_t)1);
    CHECK_EQ(rec.adds, 0);
}

TEST(parser_rejects_truncated_packet) {
    FeedParser parser;
    Recorder rec;
    auto p = make_packet(0, 3, 0);
    // Claim 3 messages but chop the buffer mid-message.
    p.resize(sizeof(MoldHeader) + sizeof(MsgAdd) + 4);
    CHECK_FALSE(parser.parse_packet(p.data(), p.size(), rec));
    CHECK_EQ(parser.stats().bad_packets, (uint64_t)1);
}

TEST(parser_rejects_too_short_for_header) {
    FeedParser parser;
    Recorder rec;
    uint8_t tiny[4] = {0, 0, 0, 0};
    CHECK_FALSE(parser.parse_packet(tiny, sizeof(tiny), rec));
    CHECK_EQ(parser.stats().bad_packets, (uint64_t)1);
}
