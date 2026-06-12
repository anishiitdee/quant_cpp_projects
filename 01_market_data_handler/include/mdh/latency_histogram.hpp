// Fixed-resolution latency histogram for p50/p99/p999 jitter analysis.
//
// In HFT the *average* latency is meaningless -- what kills you is the tail.
// We bin every sample into a flat array of fixed-width buckets (1ns by default)
// up to a configurable ceiling, with anything above clamped into the top
// bucket. Recording is branch-light O(1) and allocation-free after construction;
// percentiles are an O(buckets) cumulative walk done off the hot path.
//
// A flat array (vs. an exponential HdrHistogram) keeps the code obvious and the
// percentiles exact to the bucket width within range, which is what you want
// for sub-microsecond tick-to-trade work.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

namespace mdh {

class LatencyHistogram {
public:
    // max_ns: largest value tracked at full resolution; bucket_ns: bin width.
    explicit LatencyHistogram(uint64_t max_ns = (1u << 20),
                              uint64_t bucket_ns = 1)
        : bucket_ns_(bucket_ns ? bucket_ns : 1),
          nbuckets_(max_ns / (bucket_ns ? bucket_ns : 1) + 1),
          counts_(nbuckets_, 0) {}

    void record(uint64_t ns) {
        count_++;
        sum_ += ns;
        if (ns < min_) min_ = ns;
        if (ns > max_) max_ = ns;
        uint64_t b = ns / bucket_ns_;
        if (b >= nbuckets_) {
            overflow_++;
            b = nbuckets_ - 1;  // clamp so percentiles still sum to count_
        }
        counts_[b]++;
    }

    // p in [0,100]. Returns the bucket lower-bound in ns.
    uint64_t percentile(double p) const {
        if (count_ == 0) return 0;
        p = std::clamp(p, 0.0, 100.0);
        uint64_t target = (uint64_t)std::ceil(p / 100.0 * (double)count_);
        if (target == 0) target = 1;
        uint64_t cum = 0;
        for (std::size_t i = 0; i < nbuckets_; ++i) {
            cum += counts_[i];
            if (cum >= target) return (uint64_t)i * bucket_ns_;
        }
        return (nbuckets_ - 1) * bucket_ns_;
    }

    uint64_t count() const { return count_; }
    uint64_t min() const { return count_ ? min_ : 0; }
    uint64_t max() const { return max_; }
    uint64_t overflow() const { return overflow_; }
    double mean() const { return count_ ? (double)sum_ / (double)count_ : 0.0; }

    void reset() {
        std::fill(counts_.begin(), counts_.end(), 0);
        count_ = sum_ = max_ = overflow_ = 0;
        min_ = std::numeric_limits<uint64_t>::max();
    }

private:
    uint64_t bucket_ns_;
    std::size_t nbuckets_;
    std::vector<uint64_t> counts_;
    uint64_t count_ = 0;
    uint64_t sum_ = 0;
    uint64_t min_ = std::numeric_limits<uint64_t>::max();
    uint64_t max_ = 0;
    uint64_t overflow_ = 0;
};

}  // namespace mdh
