#include "me/stats.hpp"
#include "test_framework.hpp"

using namespace me;

TEST(stats_sharpe_zero_variance_is_zero) {
    std::vector<double> flat(100, 3.0);  // constant returns -> no risk signal
    CHECK_EQ(sharpe(flat), 0.0);
}

TEST(stats_sharpe_known_series) {
    std::vector<double> r = {1, 2, 3, 4, 5};  // mean 3, sample sd ~1.5811
    CHECK_NEAR(sharpe(r, 1.0), 1.897, 0.01);
}

TEST(stats_sharpe_annualization_scales) {
    std::vector<double> r = {1, 2, 3, 4, 5};
    CHECK_NEAR(sharpe(r, 4.0), sharpe(r, 1.0) * 2.0, 1e-9);  // sqrt(4)=2
}

TEST(stats_max_drawdown) {
    std::vector<double> eq = {0, 5, 3, 8, 2, 6};
    // running peak 0,5,5,8,8,8 -> worst trough-from-peak is 8 -> 2 = 6
    CHECK_NEAR(max_drawdown(eq), 6.0, 1e-9);
}

TEST(stats_max_drawdown_monotonic_up_is_zero) {
    std::vector<double> eq = {0, 1, 2, 3, 4};
    CHECK_EQ(max_drawdown(eq), 0.0);
}

TEST(stats_percentile_interpolates) {
    std::vector<double> v;
    for (int i = 1; i <= 100; ++i) v.push_back((double)i);
    CHECK_NEAR(percentile(v, 0), 1.0, 1e-9);
    CHECK_NEAR(percentile(v, 100), 100.0, 1e-9);
    CHECK_NEAR(percentile(v, 50), 50.5, 1e-9);
}
