// Hierarchical occupancy bitmap for O(1) best-price tracking.
//
// The order book needs the highest occupied bid level and the lowest occupied
// ask level. A linear scan over price ticks is O(price-range) and degrades badly
// on a sparse book with a large gap between levels. Instead we keep a 3-level
// "bitmap of bitmaps":
//
//   L0 (leaf)    : one bit per price tick      -> set if that level has orders
//   L1 (summary) : one bit per L0 word         -> set if that word is non-zero
//   L2 (root)    : one bit per L1 word (single u64)
//
// highest_set()/lowest_set() walk root -> L1 -> L0, doing one find-highest-bit
// (clz) or find-lowest-bit (ctz) per level: 3 machine instructions, independent
// of how far apart the occupied levels are. set()/clear() propagate up only when
// a word flips to/from zero. This is how real matching engines track the touch.
//
// Three levels cover up to 64^3 = 262144 ticks, which is the book's max domain.
#pragma once
#include <cassert>
#include <cstdint>
#include <vector>

namespace me {

class PriceBitmap {
public:
    explicit PriceBitmap(uint32_t size) : size_(size) {
        const uint32_t l0w = (size + 63) / 64;
        const uint32_t l1w = (l0w + 63) / 64;
        assert(l1w <= 64 && "domain exceeds 3-level bitmap (>262144 ticks)");
        l0_.assign(l0w ? l0w : 1, 0);
        l1_.assign(l1w ? l1w : 1, 0);
        l2_ = 0;
    }

    void set(uint32_t i) {
        const uint32_t w = i >> 6;
        l0_[w] |= bit(i & 63);
        l1_[w >> 6] |= bit(w & 63);
        l2_ |= bit(w >> 6);
    }

    void clear(uint32_t i) {
        const uint32_t w = i >> 6;
        l0_[w] &= ~bit(i & 63);
        if (l0_[w] == 0) {                       // L0 word emptied
            const uint32_t w1 = w >> 6;
            l1_[w1] &= ~bit(w & 63);
            if (l1_[w1] == 0) l2_ &= ~bit(w1);   // L1 word emptied
        }
    }

    bool test(uint32_t i) const { return (l0_[i >> 6] >> (i & 63)) & 1ull; }

    // Highest occupied index, or -1 if empty.
    int32_t highest_set() const {
        if (l2_ == 0) return -1;
        const uint32_t w1 = msb(l2_);
        const uint32_t w0 = (w1 << 6) | msb(l1_[w1]);
        return (int32_t)((w0 << 6) | msb(l0_[w0]));
    }

    // Lowest occupied index, or -1 if empty.
    int32_t lowest_set() const {
        if (l2_ == 0) return -1;
        const uint32_t w1 = lsb(l2_);
        const uint32_t w0 = (w1 << 6) | lsb(l1_[w1]);
        return (int32_t)((w0 << 6) | lsb(l0_[w0]));
    }

    uint32_t size() const { return size_; }

private:
    static uint64_t bit(uint32_t b) { return 1ull << b; }
    static uint32_t msb(uint64_t x) { return 63u - (uint32_t)__builtin_clzll(x); }
    static uint32_t lsb(uint64_t x) { return (uint32_t)__builtin_ctzll(x); }

    uint32_t size_;
    std::vector<uint64_t> l0_;  // one bit per tick
    std::vector<uint64_t> l1_;  // one bit per L0 word
    uint64_t l2_ = 0;           // one bit per L1 word
};

}  // namespace me
