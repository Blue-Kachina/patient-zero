// SPDX-License-Identifier: MIT
#include <cstring>
#include <exception>

#include "sbtest.hpp"

namespace sbtest {
namespace {
int g_failures = 0;
int g_case_failures = 0;
}  // namespace

std::vector<Case>& registry() {
    static std::vector<Case> r;
    return r;
}

void fail(const char* file, int line, const std::string& msg) {
    ++g_failures;
    ++g_case_failures;
    if (g_case_failures <= 20) std::fprintf(stderr, "  FAIL %s:%d: %s\n", file, line, msg.c_str());
}

int failures() { return g_failures; }

}  // namespace sbtest

int main(int argc, char** argv) {
    const char* filter = argc > 1 ? argv[1] : nullptr;
    int run = 0, failed_cases = 0;
    for (const auto& c : sbtest::registry()) {
        if (filter && std::strstr(c.name, filter) == nullptr) continue;
        ++run;
        sbtest::g_case_failures = 0;
        std::printf("[ RUN  ] %s\n", c.name);
        std::fflush(stdout);
        try {
            c.fn();
        } catch (const std::exception& e) {
            sbtest::fail(__FILE__, __LINE__, std::string("exception: ") + e.what());
        } catch (...) {
            sbtest::fail(__FILE__, __LINE__, "unknown exception");
        }
        if (sbtest::g_case_failures) {
            ++failed_cases;
            std::printf("[ FAIL ] %s (%d checks)\n", c.name, sbtest::g_case_failures);
        } else {
            std::printf("[  OK  ] %s\n", c.name);
        }
    }
    std::printf("%d case(s), %d failed\n", run, failed_cases);
    if (run == 0) {
        std::printf("no tests matched\n");
        return 2;
    }
    return failed_cases == 0 ? 0 : 1;
}
