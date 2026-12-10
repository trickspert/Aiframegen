// Minimal test harness: no external dependencies so it builds anywhere.
#pragma once
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

namespace afg::test {

struct Case {
    const char* name;
    std::function<void()> fn;
};
inline std::vector<Case>& registry() {
    static std::vector<Case> r;
    return r;
}
inline int& failures() {
    static int f = 0;
    return f;
}
struct Reg {
    Reg(const char* n, std::function<void()> f) { registry().push_back({n, std::move(f)}); }
};

inline int run_all() {
    int failedCases = 0;
    for (auto& c : registry()) {
        const int before = failures();
        std::printf("[ RUN  ] %s\n", c.name);
        c.fn();
        const bool ok = failures() == before;
        if (!ok) ++failedCases;
        std::printf("[ %s ] %s\n", ok ? " OK " : "FAIL", c.name);
    }
    std::printf("%zu cases, %d failed\n", registry().size(), failedCases);
    return failedCases == 0 ? 0 : 1;
}

}  // namespace afg::test

#define AFG_CAT2(a, b) a##b
#define AFG_CAT(a, b) AFG_CAT2(a, b)
#define TEST(name)                                                              \
    static void name();                                                         \
    static ::afg::test::Reg AFG_CAT(reg_, name)(#name, name);                   \
    static void name()

#define CHECK(cond)                                                             \
    do {                                                                        \
        if (!(cond)) {                                                          \
            std::printf("  %s:%d CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            ++::afg::test::failures();                                          \
        }                                                                       \
    } while (0)

#define CHECK_MSG(cond, ...)                                                    \
    do {                                                                        \
        if (!(cond)) {                                                          \
            std::printf("  %s:%d CHECK failed: %s -- ", __FILE__, __LINE__, #cond); \
            std::printf(__VA_ARGS__);                                           \
            std::printf("\n");                                                  \
            ++::afg::test::failures();                                          \
        }                                                                       \
    } while (0)
