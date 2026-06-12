// Flat open-addressing hash map: OrderId -> handle (a uint32 index into the
// order pool). This is the "instantly locate any order to cancel it" structure.
//
// Linear probing over a single contiguous array keeps lookups in one or two
// cache lines (vs. std::unordered_map's per-node heap allocations and pointer
// chasing). Tombstones support erase without breaking probe chains. Capacity is
// a power of two so the modulo is a mask.
#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace me {

class IdMap {
    using OrderIdT = uint64_t;  // declared first: used in the public signatures

public:
    static constexpr uint32_t kNull = 0xFFFFFFFFu;

    explicit IdMap(std::size_t capacity_hint = 1024) {
        std::size_t cap = 16;
        while (cap < capacity_hint * 2) cap <<= 1;  // keep load factor <= 0.5
        slots_.assign(cap, Slot{});
        mask_ = cap - 1;
    }

    // Insert or overwrite. Returns false only if the table is unexpectedly full.
    bool put(OrderIdT key, uint32_t handle) {
        if ((size_ + 1) * 2 > slots_.size()) grow();
        return put_into(slots_, mask_, key, handle, &size_);
    }

    // Returns the handle or kNull.
    uint32_t get(OrderIdT key) const {
        std::size_t i = hash(key) & mask_;
        for (;;) {
            const Slot& s = slots_[i];
            if (s.state == kEmpty) return kNull;
            if (s.state == kUsed && s.key == key) return s.handle;
            i = (i + 1) & mask_;
        }
    }

    // Removes key if present; returns true if it was there.
    bool erase(OrderIdT key) {
        std::size_t i = hash(key) & mask_;
        for (;;) {
            Slot& s = slots_[i];
            if (s.state == kEmpty) return false;
            if (s.state == kUsed && s.key == key) {
                s.state = kTomb;
                size_--;
                return true;
            }
            i = (i + 1) & mask_;
        }
    }

    std::size_t size() const { return size_; }

private:
    enum State : uint8_t { kEmpty = 0, kUsed = 1, kTomb = 2 };
    struct Slot {
        OrderIdT key = 0;
        uint32_t handle = kNull;
        uint8_t state = kEmpty;
    };

    static uint64_t hash(uint64_t x) {  // splitmix64 finalizer
        x ^= x >> 30;
        x *= 0xbf58476d1ce4e5b9ull;
        x ^= x >> 27;
        x *= 0x94d049bb133111ebull;
        x ^= x >> 31;
        return x;
    }

    static bool put_into(std::vector<Slot>& slots, std::size_t mask,
                         OrderIdT key, uint32_t handle, std::size_t* size) {
        std::size_t i = hash(key) & mask;
        std::size_t first_tomb = SIZE_MAX;
        for (;;) {
            Slot& s = slots[i];
            if (s.state == kEmpty) {
                Slot& dst = (first_tomb != SIZE_MAX) ? slots[first_tomb] : s;
                dst.key = key;
                dst.handle = handle;
                dst.state = kUsed;
                (*size)++;
                return true;
            }
            if (s.state == kUsed && s.key == key) {
                s.handle = handle;  // overwrite
                return true;
            }
            if (s.state == kTomb && first_tomb == SIZE_MAX) first_tomb = i;
            i = (i + 1) & mask;
        }
    }

    void grow() {
        std::vector<Slot> bigger(slots_.size() * 2, Slot{});
        std::size_t new_mask = bigger.size() - 1;
        std::size_t new_size = 0;
        for (const Slot& s : slots_)
            if (s.state == kUsed)
                put_into(bigger, new_mask, s.key, s.handle, &new_size);
        slots_.swap(bigger);
        mask_ = new_mask;
        size_ = new_size;
    }

    std::vector<Slot> slots_;
    std::size_t mask_ = 0;
    std::size_t size_ = 0;
};

}  // namespace me
