// Minimal dependency-free unit-test framework.
//
// Each test file defines TEST(name){...} blocks that self-register at static
// init time into a single shared registry (the inline functions guarantee one
// instance across all translation units linked into the test binary). A single
// test_main.cpp provides main() via TEST_MAIN().
#pragma once
#include <cstdio>
#include <cmath>
#include <functional>
#include <string>
#include <vector>

namespace tf {

struct TestCase {
    const char* name;
    std::function<void()> fn;
};

inline std::vector<TestCase>& registry() {
    static std::vector<TestCase> r;
    return r;
}

inline int& failures() {
    static int f = 0;
    return f;
}

struct Registrar {
    Registrar(const char* n, std::function<void()> f) {
        registry().push_back({n, std::move(f)});
    }
};

inline void report_fail(const char* file, int line, const std::string& msg) {
    std::fprintf(stderr, "    [FAIL] %s:%d: %s\n", file, line, msg.c_str());
    failures()++;
}

}  // namespace tf

#define TF_CONCAT_(a, b) a##b
#define TF_CONCAT(a, b) TF_CONCAT_(a, b)

#define TEST(name)                                                      \
    static void name();                                                 \
    static ::tf::Registrar TF_CONCAT(reg_, name)(#name, name);          \
    static void name()

#define CHECK(cond)                                                     \
    do {                                                                \
        if (!(cond)) {                                                  \
            ::tf::report_fail(__FILE__, __LINE__,                       \
                              std::string("CHECK failed: ") + #cond);   \
        }                                                               \
    } while (0)

#define CHECK_EQ(a, b)                                                  \
    do {                                                                \
        auto _va = (a);                                                 \
        auto _vb = (b);                                                 \
        if (!(_va == _vb)) {                                            \
            ::tf::report_fail(__FILE__, __LINE__,                       \
                std::string("CHECK_EQ failed: " #a " == " #b));         \
        }                                                               \
    } while (0)

#define CHECK_TRUE(a) CHECK(a)
#define CHECK_FALSE(a) CHECK(!(a))

#define CHECK_NEAR(a, b, tol)                                           \
    do {                                                                \
        double _da = (double)(a), _db = (double)(b), _dt = (double)(tol); \
        if (std::fabs(_da - _db) > _dt) {                              \
            ::tf::report_fail(__FILE__, __LINE__,                       \
                std::string("CHECK_NEAR failed: " #a " ~ " #b));        \
        }                                                               \
    } while (0)

#define TEST_MAIN()                                                     \
    int main() {                                                        \
        int total = 0;                                                  \
        for (auto& tc : ::tf::registry()) {                             \
            int before = ::tf::failures();                             \
            std::printf("[ RUN  ] %s\n", tc.name);                      \
            tc.fn();                                                    \
            if (::tf::failures() == before)                            \
                std::printf("[  OK  ] %s\n", tc.name);                  \
            else                                                        \
                std::printf("[ FAIL ] %s\n", tc.name);                 \
            total++;                                                    \
        }                                                               \
        std::printf("\n%d tests run, %d failures\n", total,            \
                    ::tf::failures());                                  \
        return ::tf::failures() == 0 ? 0 : 1;                          \
    }
