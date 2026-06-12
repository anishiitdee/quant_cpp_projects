// Limit order book / matching engine optimized for memory access.
//
// Design choices that matter for latency:
//
//  * Direct-indexing array, NOT std::map. Bids and asks are flat vectors indexed
//    by the literal price tick -> O(1) price-level lookup and contiguous memory
//    the CPU prefetcher loves. No red-black tree, no per-price-level `new`.
//
//  * Intrusive doubly-linked list per price level for strict FIFO time priority.
//
//  * Flat hash map OrderId -> pool handle (see id_map.hpp) so cancel/modify of
//    any order in the middle of a queue is O(1) -- no linear search. This is the
//    operation that dominates: ~90% of orders are cancelled, not filled.
//
//  * Pooled nodes with a free list -> zero per-order heap allocation.
#pragma once
#include <cstddef>
#include <vector>

#include "me/id_map.hpp"
#include "me/price_bitmap.hpp"
#include "me/types.hpp"

namespace me {

inline bool operator==(const TopOfBook& a, const TopOfBook& b) {
    return a.has_bid == b.has_bid && a.has_ask == b.has_ask &&
           a.bid_px == b.bid_px && a.bid_qty == b.bid_qty &&
           a.ask_px == b.ask_px && a.ask_qty == b.ask_qty;
}
inline bool operator!=(const TopOfBook& a, const TopOfBook& b) {
    return !(a == b);
}

class LimitOrderBook {
public:
    static constexpr uint32_t kNull = 0xFFFFFFFFu;

    explicit LimitOrderBook(Price max_ticks = (1 << 16))
        : max_ticks_(max_ticks),
          bid_levels_((std::size_t)max_ticks),
          ask_levels_((std::size_t)max_ticks),
          bid_bm_((uint32_t)max_ticks),
          ask_bm_((uint32_t)max_ticks),
          id_map_(1 << 14) {
        best_bid_ = -1;
        best_ask_ = max_ticks_;
    }

    // ---- passive insert (build the book; no matching) ----
    bool add_limit(OrderId id, Side side, Price px, Qty qty) {
        if (px < 0 || px >= max_ticks_ || qty == 0) return false;
        if (id_map_.get(id) != IdMap::kNull) return false;  // dup id
        const uint32_t h = alloc(id, px, qty, side);
        link_tail(level(side, px), h);
        id_map_.put(id, h);
        if (side == Side::Buy) {
            bid_bm_.set((uint32_t)px);            // mark the level occupied
            if (px > best_bid_) best_bid_ = px;
        } else {
            ask_bm_.set((uint32_t)px);
            if (px < best_ask_) best_ask_ = px;
        }
        return true;
    }

    // ---- aggressive submit: match across the book, rest the residual ----
    // Calls on_trade(const Trade&) for each fill. Returns the filled quantity.
    template <class OnTrade>
    Qty submit(OrderId id, Side side, Price px, Qty qty, OnTrade&& on_trade) {
        if (px < 0 || px >= max_ticks_ || qty == 0) return 0;
        Qty remaining = qty;
        if (side == Side::Buy) {
            while (remaining > 0 && best_ask_ < max_ticks_ && best_ask_ <= px)
                remaining = match_level(ask_levels_[best_ask_], best_ask_, id,
                                        Side::Buy, remaining, on_trade,
                                        /*advance_up=*/true);
        } else {
            while (remaining > 0 && best_bid_ >= 0 && best_bid_ >= px)
                remaining = match_level(bid_levels_[best_bid_], best_bid_, id,
                                        Side::Sell, remaining, on_trade,
                                        /*advance_up=*/false);
        }
        if (remaining > 0) add_limit(id, side, px, remaining);  // rest residual
        return qty - remaining;
    }

    // ---- O(1) cancel anywhere in the book ----
    bool cancel(OrderId id) {
        const uint32_t h = id_map_.get(id);
        if (h == IdMap::kNull) return false;
        const Side side = pool_[h].side;
        const Price px = pool_[h].price;
        Level& L = level(side, px);
        unlink(L, h);
        id_map_.erase(id);
        free_node(h);
        if (L.count == 0) {  // level emptied -> clear its bit, refresh the touch
            if (side == Side::Buy) {
                bid_bm_.clear((uint32_t)px);
                if (px == best_bid_) best_bid_ = bid_bm_.highest_set();
            } else {
                ask_bm_.clear((uint32_t)px);
                if (px == best_ask_) best_ask_ = ask_lowest();
            }
        }
        return true;
    }

    // ---- O(1) size reduction that KEEPS queue priority (no re-insert) ----
    bool reduce(OrderId id, Qty new_qty) {
        const uint32_t h = id_map_.get(id);
        if (h == IdMap::kNull) return false;
        Node& n = pool_[h];
        if (new_qty == 0 || new_qty >= n.qty) return false;  // strict reduce
        level(n.side, n.price).total -= (n.qty - new_qty);
        n.qty = new_qty;
        return true;
    }

    // ---- queries ----
    bool has_bid() const { return best_bid_ >= 0; }
    bool has_ask() const { return best_ask_ < max_ticks_; }
    Price best_bid() const { return best_bid_; }
    Price best_ask() const { return best_ask_; }
    Qty qty_at(Side s, Price px) const {
        if (px < 0 || px >= max_ticks_) return 0;
        return (s == Side::Buy ? bid_levels_ : ask_levels_)[(std::size_t)px]
            .total;
    }
    std::size_t order_count() const { return id_map_.size(); }

    TopOfBook top() const {
        TopOfBook t;
        if (has_bid()) {
            t.has_bid = true;
            t.bid_px = best_bid_;
            t.bid_qty = bid_levels_[(std::size_t)best_bid_].total;
        }
        if (has_ask()) {
            t.has_ask = true;
            t.ask_px = best_ask_;
            t.ask_qty = ask_levels_[(std::size_t)best_ask_].total;
        }
        return t;
    }

    // ---- Price-level batching: emit ONE top-of-book update per batch, and only
    //      if it actually changed. Process N operations, then call this once. ----
    bool flush_top_of_book(TopOfBook& out) {
        TopOfBook cur = top();
        if (cur != last_emitted_) {
            last_emitted_ = cur;
            out = cur;
            return true;
        }
        return false;
    }

private:
    struct Node {
        OrderId id;
        Price price;
        Qty qty;
        Side side;
        uint32_t prev;
        uint32_t next;  // doubles as free-list link when on the free list
    };
    struct Level {
        uint32_t head = kNull;
        uint32_t tail = kNull;
        Qty total = 0;
        uint32_t count = 0;
    };

    Level& level(Side s, Price px) {
        return (s == Side::Buy ? bid_levels_ : ask_levels_)[(std::size_t)px];
    }

    uint32_t alloc(OrderId id, Price px, Qty qty, Side side) {
        uint32_t h;
        if (free_head_ != kNull) {
            h = free_head_;
            free_head_ = pool_[h].next;
        } else {
            h = (uint32_t)pool_.size();
            pool_.emplace_back();
        }
        Node& n = pool_[h];
        n.id = id;
        n.price = px;
        n.qty = qty;
        n.side = side;
        n.prev = kNull;
        n.next = kNull;
        return h;
    }
    void free_node(uint32_t h) {
        pool_[h].next = free_head_;
        free_head_ = h;
    }

    void link_tail(Level& L, uint32_t h) {
        Node& n = pool_[h];
        n.prev = L.tail;
        n.next = kNull;
        if (L.tail != kNull)
            pool_[L.tail].next = h;
        else
            L.head = h;
        L.tail = h;
        L.total += n.qty;
        L.count++;
    }
    void unlink(Level& L, uint32_t h) {
        Node& n = pool_[h];
        if (n.prev != kNull)
            pool_[n.prev].next = n.next;
        else
            L.head = n.next;
        if (n.next != kNull)
            pool_[n.next].prev = n.prev;
        else
            L.tail = n.prev;
        L.total -= n.qty;
        L.count--;
    }

    // Consume the front of one price level against `remaining`; returns the new
    // remaining. Advances the best pointer if the level empties.
    template <class OnTrade>
    Qty match_level(Level& L, Price px, OrderId aggressor, Side aggr_side,
                    Qty remaining, OnTrade& on_trade, bool advance_up) {
        while (remaining > 0 && L.head != kNull) {
            const uint32_t hh = L.head;
            Node& r = pool_[hh];
            const Qty fill = remaining < r.qty ? remaining : r.qty;
            on_trade(Trade{px, fill, aggressor, r.id, aggr_side});
            remaining -= fill;
            r.qty -= fill;
            L.total -= fill;
            if (r.qty == 0) {  // resting order fully consumed -> pop the head
                const uint32_t nx = r.next;
                L.head = nx;
                if (nx != kNull)
                    pool_[nx].prev = kNull;
                else
                    L.tail = kNull;
                L.count--;
                id_map_.erase(r.id);
                free_node(hh);
            }
        }
        if (L.count == 0) {  // best level consumed -> O(1) hop to the next touch
            if (advance_up) {
                ask_bm_.clear((uint32_t)px);
                best_ask_ = ask_lowest();
            } else {
                bid_bm_.clear((uint32_t)px);
                best_bid_ = bid_bm_.highest_set();
            }
        }
        return remaining;
    }

    // Lowest occupied ask, or the max_ticks_ sentinel when there is no ask.
    Price ask_lowest() const {
        const int32_t l = ask_bm_.lowest_set();
        return l < 0 ? max_ticks_ : (Price)l;
    }

    Price max_ticks_;
    std::vector<Level> bid_levels_;
    std::vector<Level> ask_levels_;
    PriceBitmap bid_bm_;
    PriceBitmap ask_bm_;
    std::vector<Node> pool_;
    IdMap id_map_;
    uint32_t free_head_ = kNull;
    Price best_bid_ = -1;
    Price best_ask_ = 0;
    TopOfBook last_emitted_{};
};

}  // namespace me
