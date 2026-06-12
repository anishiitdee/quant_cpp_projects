#include "me/id_map.hpp"
#include "test_framework.hpp"

using me::IdMap;

TEST(idmap_put_get_missing) {
    IdMap m(8);
    CHECK_EQ(m.get(123), IdMap::kNull);  // missing
    CHECK_TRUE(m.put(123, 7));
    CHECK_EQ(m.get(123), (uint32_t)7);
    CHECK_EQ(m.size(), (std::size_t)1);
}

TEST(idmap_overwrite) {
    IdMap m;
    m.put(5, 1);
    m.put(5, 99);  // overwrite same key
    CHECK_EQ(m.get(5), (uint32_t)99);
    CHECK_EQ(m.size(), (std::size_t)1);
}

TEST(idmap_erase_and_probe_chain) {
    IdMap m;
    // Insert several keys, erase one in the middle of a probe chain, make sure
    // the chain still resolves the others (tombstone correctness).
    for (uint64_t k = 0; k < 50; ++k) m.put(k, (uint32_t)(k + 100));
    CHECK_EQ(m.size(), (std::size_t)50);
    CHECK_TRUE(m.erase(25));
    CHECK_EQ(m.get(25), IdMap::kNull);
    CHECK_FALSE(m.erase(25));  // already gone
    for (uint64_t k = 0; k < 50; ++k) {
        if (k == 25) continue;
        CHECK_EQ(m.get(k), (uint32_t)(k + 100));
    }
    CHECK_EQ(m.size(), (std::size_t)49);
}

TEST(idmap_tombstone_reuse_after_erase) {
    IdMap m(8);
    m.put(1, 10);
    m.erase(1);
    m.put(1, 20);  // should reuse the tombstone slot, not double-count
    CHECK_EQ(m.get(1), (uint32_t)20);
    CHECK_EQ(m.size(), (std::size_t)1);
}

TEST(idmap_grows_and_keeps_all) {
    IdMap m(4);  // tiny, forces several grows
    const int N = 10000;
    for (uint64_t k = 0; k < (uint64_t)N; ++k) m.put(k * 2654435761ull, (uint32_t)k);
    CHECK_EQ(m.size(), (std::size_t)N);
    for (uint64_t k = 0; k < (uint64_t)N; ++k)
        CHECK_EQ(m.get(k * 2654435761ull), (uint32_t)k);
}
