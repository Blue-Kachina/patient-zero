// SPDX-License-Identifier: MIT
// Minimal dependency-free test harness. One executable per suite, registered with CTest.
#pragma once

#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

namespace sbtest {

struct Case {
    const char* name;
    void (*fn)();
};

std::vector<Case>& registry();
void fail(const char* file, int line, const std::string& msg);
int failures();

struct Registrar {
    Registrar(const char* name, void (*fn)()) { registry().push_back({name, fn}); }
};

template <typename A, typename B>
std::string describe(const A& a, const B& b) {
    if constexpr (requires { std::to_string(a); std::to_string(b); }) {
        return "lhs=" + std::to_string(a) + " rhs=" + std::to_string(b);
    } else {
        return {};
    }
}

}  // namespace sbtest

#define SB_TEST(name)                                                \
    static void name();                                              \
    static const ::sbtest::Registrar sb_registrar_##name(#name, &name); \
    static void name()

#define SB_CHECK(cond)                                                       \
    do {                                                                     \
        if (!(cond)) ::sbtest::fail(__FILE__, __LINE__, "CHECK(" #cond ")"); \
    } while (0)

#define SB_CHECK_MSG(cond, msg)                                                                   \
    do {                                                                                          \
        if (!(cond)) ::sbtest::fail(__FILE__, __LINE__, std::string("CHECK(" #cond ") ") + (msg)); \
    } while (0)

#define SB_CHECK_EQ(a, b)                                                                     \
    do {                                                                                      \
        const auto& sb_a_ = (a);                                                              \
        const auto& sb_b_ = (b);                                                              \
        if (!(sb_a_ == sb_b_))                                                                \
            ::sbtest::fail(__FILE__, __LINE__,                                                \
                           std::string("CHECK_EQ(" #a ", " #b ") ") + ::sbtest::describe(sb_a_, sb_b_)); \
    } while (0)

#define SB_REQUIRE(cond)                                                       \
    do {                                                                       \
        if (!(cond)) {                                                         \
            ::sbtest::fail(__FILE__, __LINE__, "REQUIRE(" #cond ")");          \
            return;                                                            \
        }                                                                      \
    } while (0)
