#include "me/price_bitmap.hpp"
#include "test_framework.hpp"

using me::PriceBitmap;

TEST(bitmap_empty) {
    PriceBitmap b(1 << 16);
    CHECK_EQ(b.highest_set(), -1);
    CHECK_EQ(b.lowest_set(), -1);
    CHECK_FALSE(b.test(0));
    CHECK_FALSE(b.test(123));
}

TEST(bitmap_single_bit) {
    PriceBitmap b(1 << 16);
    b.set(100);
    CHECK_TRUE(b.test(100));
    CHECK_FALSE(b.test(99));
    CHECK_EQ(b.highest_set(), 100);
    CHECK_EQ(b.lowest_set(), 100);
}

TEST(bitmap_highest_lowest_with_gap) {
    PriceBitmap b(1 << 16);
    b.set(5);
    b.set(100);
    b.set(60000);  // very far from the others
    CHECK_EQ(b.lowest_set(), 5);
    CHECK_EQ(b.highest_set(), 60000);
    b.clear(60000);
    CHECK_EQ(b.highest_set(), 100);  // O(1) drop, no 59900-level scan
    b.clear(5);
    CHECK_EQ(b.lowest_set(), 100);
    b.clear(100);
    CHECK_EQ(b.highest_set(), -1);  // empty again
    CHECK_EQ(b.lowest_set(), -1);
}

TEST(bitmap_word_and_summary_boundaries) {
    // Hit bits that live in different L0 words, L1 words, and the L2 root.
    PriceBitmap b(1 << 16);
    const uint32_t bits[] = {0, 63, 64, 65, 4095, 4096, 65535};
    for (uint32_t x : bits) b.set(x);
    CHECK_EQ(b.lowest_set(), 0);
    CHECK_EQ(b.highest_set(), 65535);
    for (uint32_t x : bits) CHECK_TRUE(b.test(x));
    b.clear(65535);
    CHECK_EQ(b.highest_set(), 4096);
    b.clear(0);
    CHECK_EQ(b.lowest_set(), 63);
}

TEST(bitmap_toggle_keeps_summary_consistent) {
    // Setting then clearing the only bit in a word must clear the summary bits,
    // otherwise highest/lowest would point at an empty word.
    PriceBitmap b(1 << 16);
    b.set(40000);
    b.clear(40000);
    CHECK_EQ(b.highest_set(), -1);
    b.set(7);
    CHECK_EQ(b.highest_set(), 7);  // not confused by the stale 40000 summary
    CHECK_EQ(b.lowest_set(), 7);
}
