#include <vector>

#include "me/order_book.hpp"
#include "test_framework.hpp"

using namespace me;

namespace {
// Collect fills from submit().
struct Fills {
    std::vector<Trade> trades;
    void operator()(const Trade& t) { trades.push_back(t); }
    Qty total() const {
        Qty s = 0;
        for (auto& t : trades) s += t.qty;
        return s;
    }
};
}  // namespace

TEST(book_add_and_top_of_book) {
    LimitOrderBook b(1000);
    CHECK_FALSE(b.has_bid());
    CHECK_FALSE(b.has_ask());
    b.add_limit(1, Side::Buy, 100, 10);
    b.add_limit(2, Side::Buy, 99, 20);
    b.add_limit(3, Side::Sell, 102, 30);
    b.add_limit(4, Side::Sell, 103, 40);

    CHECK_EQ(b.best_bid(), 100);
    CHECK_EQ(b.best_ask(), 102);
    auto t = b.top();
    CHECK_TRUE(t.two_sided());
    CHECK_EQ(t.bid_px, 100);
    CHECK_EQ(t.bid_qty, (Qty)10);
    CHECK_EQ(t.ask_px, 102);
    CHECK_EQ(t.ask_qty, (Qty)30);
    CHECK_EQ(b.qty_at(Side::Buy, 99), (Qty)20);
    CHECK_EQ(b.order_count(), (std::size_t)4);
}

TEST(book_rejects_dup_id_and_bad_input) {
    LimitOrderBook b(1000);
    CHECK_TRUE(b.add_limit(1, Side::Buy, 100, 10));
    CHECK_FALSE(b.add_limit(1, Side::Buy, 101, 5));  // dup id
    CHECK_FALSE(b.add_limit(2, Side::Buy, 100, 0));  // zero qty
    CHECK_FALSE(b.add_limit(3, Side::Buy, -1, 5));   // bad price
    CHECK_FALSE(b.add_limit(4, Side::Buy, 1000, 5)); // out of range
    CHECK_EQ(b.order_count(), (std::size_t)1);
}

TEST(book_aggregates_same_price_level) {
    LimitOrderBook b(1000);
    b.add_limit(1, Side::Buy, 100, 10);
    b.add_limit(2, Side::Buy, 100, 15);
    b.add_limit(3, Side::Buy, 100, 5);
    CHECK_EQ(b.qty_at(Side::Buy, 100), (Qty)30);
    CHECK_EQ(b.top().bid_qty, (Qty)30);
}

TEST(book_fifo_time_priority) {
    // Same price -> first in, first filled.
    LimitOrderBook b(1000);
    b.add_limit(10, Side::Sell, 100, 5);  // first in queue
    b.add_limit(11, Side::Sell, 100, 5);  // second
    Fills f;
    Qty filled = b.submit(99, Side::Buy, 100, 5, f);  // buy 5
    CHECK_EQ(filled, (Qty)5);
    CHECK_EQ(f.trades.size(), (std::size_t)1);
    CHECK_EQ(f.trades[0].resting, (OrderId)10);  // order 10 filled, not 11
    CHECK_EQ(b.qty_at(Side::Sell, 100), (Qty)5);  // order 11 remains
}

TEST(book_cancel_is_o1_and_preserves_queue) {
    LimitOrderBook b(1000);
    b.add_limit(1, Side::Sell, 100, 5);
    b.add_limit(2, Side::Sell, 100, 7);  // middle
    b.add_limit(3, Side::Sell, 100, 9);
    CHECK_EQ(b.qty_at(Side::Sell, 100), (Qty)21);
    CHECK_TRUE(b.cancel(2));  // remove middle of the queue
    CHECK_EQ(b.qty_at(Side::Sell, 100), (Qty)14);
    CHECK_FALSE(b.cancel(2));  // already gone

    // Order 1 still ahead of order 3.
    Fills f;
    b.submit(50, Side::Buy, 100, 5, f);
    CHECK_EQ(f.trades[0].resting, (OrderId)1);
}

TEST(book_cancel_best_moves_top) {
    LimitOrderBook b(1000);
    b.add_limit(1, Side::Buy, 100, 10);
    b.add_limit(2, Side::Buy, 99, 10);
    CHECK_EQ(b.best_bid(), 100);
    b.cancel(1);  // removes the whole best level
    CHECK_EQ(b.best_bid(), 99);
    b.cancel(2);
    CHECK_FALSE(b.has_bid());
    CHECK_EQ(b.best_bid(), -1);
}

TEST(book_reduce_keeps_priority) {
    LimitOrderBook b(1000);
    b.add_limit(1, Side::Sell, 100, 10);
    b.add_limit(2, Side::Sell, 100, 10);
    CHECK_TRUE(b.reduce(1, 4));                 // shrink front order
    CHECK_EQ(b.qty_at(Side::Sell, 100), (Qty)14);
    CHECK_FALSE(b.reduce(1, 4));                // no-op: not strictly smaller
    CHECK_FALSE(b.reduce(1, 0));               // use cancel for 0
    // Order 1 (now 4) is still first.
    Fills f;
    b.submit(9, Side::Buy, 100, 4, f);
    CHECK_EQ(f.trades[0].resting, (OrderId)1);
    CHECK_EQ(f.trades[0].qty, (Qty)4);
}

TEST(book_submit_partial_fill_rests_residual) {
    LimitOrderBook b(1000);
    b.add_limit(1, Side::Sell, 100, 5);
    Fills f;
    Qty filled = b.submit(2, Side::Buy, 100, 12, f);  // wants 12, only 5 avail
    CHECK_EQ(filled, (Qty)5);
    CHECK_FALSE(b.has_ask());            // ask consumed
    CHECK_EQ(b.best_bid(), 100);         // residual 7 rests as a bid
    CHECK_EQ(b.qty_at(Side::Buy, 100), (Qty)7);
    CHECK_EQ(b.order_count(), (std::size_t)1);
}

TEST(book_submit_sweeps_multiple_levels_price_priority) {
    // Better prices fill first.
    LimitOrderBook b(1000);
    b.add_limit(1, Side::Sell, 100, 5);
    b.add_limit(2, Side::Sell, 101, 5);
    b.add_limit(3, Side::Sell, 102, 5);
    Fills f;
    Qty filled = b.submit(9, Side::Buy, 101, 8, f);  // marketable up to 101
    CHECK_EQ(filled, (Qty)8);
    // 5 @ 100 then 3 @ 101; 102 untouched (above limit).
    CHECK_EQ(f.trades.size(), (std::size_t)2);
    CHECK_EQ(f.trades[0].price, 100);
    CHECK_EQ(f.trades[0].qty, (Qty)5);
    CHECK_EQ(f.trades[1].price, 101);
    CHECK_EQ(f.trades[1].qty, (Qty)3);
    CHECK_EQ(b.qty_at(Side::Sell, 101), (Qty)2);  // remainder
    CHECK_EQ(b.best_ask(), 101);
}

TEST(book_non_marketable_just_rests) {
    LimitOrderBook b(1000);
    b.add_limit(1, Side::Sell, 105, 5);
    Fills f;
    Qty filled = b.submit(2, Side::Buy, 100, 5, f);  // below the ask
    CHECK_EQ(filled, (Qty)0);
    CHECK_EQ(f.trades.size(), (std::size_t)0);
    CHECK_EQ(b.best_bid(), 100);  // rested
    CHECK_EQ(b.best_ask(), 105);
}

TEST(book_full_cross_removes_resting_id) {
    LimitOrderBook b(1000);
    b.add_limit(1, Side::Sell, 100, 5);
    Fills f;
    b.submit(2, Side::Buy, 100, 5, f);  // exact fill
    CHECK_EQ(b.order_count(), (std::size_t)0);  // both gone
    CHECK_FALSE(b.cancel(1));                   // resting id cleaned up
    CHECK_FALSE(b.has_ask());
}

TEST(book_best_recovery_across_large_gap) {
    // Two levels 59990 ticks apart. When the far best clears, the touch must hop
    // to the next level in O(1) via the bitmap, not by scanning empty levels.
    LimitOrderBook b(1 << 16);
    b.add_limit(1, Side::Buy, 10, 5);
    b.add_limit(2, Side::Buy, 60000, 5);
    CHECK_EQ(b.best_bid(), 60000);
    b.cancel(2);
    CHECK_EQ(b.best_bid(), 10);   // dropped straight to 10
    b.cancel(1);
    CHECK_FALSE(b.has_bid());

    b.add_limit(3, Side::Sell, 65000, 5);
    b.add_limit(4, Side::Sell, 100, 5);
    CHECK_EQ(b.best_ask(), 100);
    b.cancel(4);
    CHECK_EQ(b.best_ask(), 65000);  // jumped up to 65000
    b.cancel(3);
    CHECK_FALSE(b.has_ask());
}

TEST(book_best_recovery_via_matching_sweep) {
    // Sweeping through sparse ask levels must also recover the touch correctly.
    LimitOrderBook b(1 << 16);
    b.add_limit(1, Side::Sell, 100, 10);
    b.add_limit(2, Side::Sell, 50000, 10);  // far away
    Fills f;
    b.submit(9, Side::Buy, 60000, 15, f);    // eats all of 100, 5 of 50000
    CHECK_EQ(b.best_ask(), 50000);
    CHECK_EQ(b.qty_at(Side::Sell, 50000), (Qty)5);
}

TEST(book_top_of_book_batching) {
    // flush_top_of_book emits only when L1 actually changed.
    LimitOrderBook b(1000);
    TopOfBook out;
    b.add_limit(1, Side::Buy, 100, 10);
    b.add_limit(2, Side::Sell, 101, 10);
    CHECK_TRUE(b.flush_top_of_book(out));  // first state -> emit
    CHECK_EQ(out.bid_px, 100);
    CHECK_FALSE(b.flush_top_of_book(out));  // nothing changed -> no emit

    b.add_limit(3, Side::Buy, 98, 50);      // deeper, L1 unchanged
    CHECK_FALSE(b.flush_top_of_book(out));
    b.add_limit(4, Side::Buy, 100, 5);      // adds size to best bid -> changed
    CHECK_TRUE(b.flush_top_of_book(out));
    CHECK_EQ(out.bid_qty, (Qty)15);
}
