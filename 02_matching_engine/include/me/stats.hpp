// Risk-adjusted performance metrics. Raw profit is not enough -- you must show
// the risk taken to earn it.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace me {

// Welford online mean/variance -- numerically stable, single pass.
struct Welford {
    uint64_t n = 0;
    double mean = 0.0;
    double m2 = 0.0;
    void add(double x) {
        n++;
        const double d = x - mean;
        mean += d / (double)n;
        m2 += d * (x - mean);
    }
    double variance() const { return n > 1 ? m2 / (double)(n - 1) : 0.0; }
    double stddev() const { return std::sqrt(variance()); }
};

// Sharpe ratio of a per-step return series, scaled by sqrt(periods_per_year)
// to annualize. Returns 0 for a degenerate (zero-variance) series.
inline double sharpe(const std::vector<double>& returns,
                     double periods_per_year = 1.0) {
    Welford w;
    for (double r : returns) w.add(r);
    const double sd = w.stddev();
    if (sd <= 0.0) return 0.0;
    return (w.mean / sd) * std::sqrt(periods_per_year);
}

// Largest peak-to-trough drop in an equity curve (absolute units).
inline double max_drawdown(const std::vector<double>& equity) {
    double peak = -1e300, mdd = 0.0;
    for (double e : equity) {
        if (e > peak) peak = e;
        mdd = std::max(mdd, peak - e);
    }
    return mdd;
}

// p in [0,100] of a sample (takes a copy and sorts -- offline use).
inline double percentile(std::vector<double> v, double p) {
    if (v.empty()) return 0.0;
    std::sort(v.begin(), v.end());
    p = std::clamp(p, 0.0, 100.0);
    const double idx = p / 100.0 * (double)(v.size() - 1);
    const std::size_t lo = (std::size_t)std::floor(idx);
    const std::size_t hi = (std::size_t)std::ceil(idx);
    if (lo == hi) return v[lo];
    const double frac = idx - (double)lo;
    return v[lo] * (1.0 - frac) + v[hi] * frac;  // linear interpolation
}

}  // namespace me
