// SPDX-License-Identifier: MIT
#include "sb/clock.hpp"
#include "sbtest.hpp"

using namespace sb;

SB_TEST(ticks_to_ns_exact_and_saturating) {
    SB_CHECK_EQ(ticks_to_ns(10'000'000, 10'000'000), 1'000'000'000ull);
    SB_CHECK_EQ(ticks_to_ns(1, 10'000'000), 100ull);
    SB_CHECK_EQ(ticks_to_ns(3, 3), 1'000'000'000ull);
    SB_CHECK_EQ(ticks_to_ns(0, 0), 0ull);
    // Large tick counts (years of uptime) must not overflow.
    const std::uint64_t year = 10'000'000ull * 3600 * 24 * 365;
    SB_CHECK_EQ(ticks_to_ns(year, 10'000'000), year * 100);
    SB_CHECK_EQ(ticks_to_ns(UINT64_MAX, 1), UINT64_MAX);
}

SB_TEST(ms_to_ticks) {
    SB_CHECK_EQ(ms_to_ticks(100, 10'000'000), 1'000'000ull);
    SB_CHECK_EQ(ms_to_ticks(750, 10'000'000), 7'500'000ull);
    SB_CHECK_EQ(ms_to_ticks(1, 3'579'545), 3'579ull);
    SB_CHECK_EQ(ms_to_ticks(UINT64_MAX, 10'000'000), UINT64_MAX);
}

SB_TEST(stamp_classification) {
    const std::uint64_t f = 10'000'000;
    const auto age = ms_to_ticks(100, f), skew = ms_to_ticks(2, f);
    SB_CHECK(classify_stamp(1'000'000'000, 1'000'000'000, age, skew) == StampAge::fresh);
    SB_CHECK(classify_stamp(1'000'000'000, 1'000'000'000 - age, age, skew) == StampAge::fresh);
    SB_CHECK(classify_stamp(1'000'000'000, 1'000'000'000 - age - 1, age, skew) == StampAge::stale);
    SB_CHECK(classify_stamp(1'000'000'000, 1'000'000'000 + skew, age, skew) == StampAge::fresh);
    SB_CHECK(classify_stamp(1'000'000'000, 1'000'000'000 + skew + 1, age, skew) == StampAge::future);
    SB_CHECK(classify_stamp(0, UINT64_MAX, age, skew) == StampAge::future);
}

SB_TEST(fake_clock_monotonic) {
    FakeClock c(10'000'000, 500);
    SB_CHECK_EQ(c.now(), 500ull);
    c.advance_ms(1);
    SB_CHECK_EQ(c.now(), 10'500ull);
    SB_CHECK(!c.set(10));
    SB_CHECK_EQ(c.now(), 10'500ull);
    SB_CHECK(c.set(20'000));
    SB_CHECK_EQ(c.now(), 20'000ull);
}
