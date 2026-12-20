// SPDX-License-Identifier: MIT
// Little-endian accessors and checked spans.
#include <array>
#include <limits>

#include "sb/bytes.hpp"
#include "sbtest.hpp"

using namespace sb;

SB_TEST(le_round_trip_all_widths) {
    std::array<std::byte, 16> buf{};
    MutBytes m{buf};
    SB_CHECK(write_le<std::uint16_t>(m, 0, 0x1234));
    SB_CHECK(write_le<std::uint32_t>(m, 2, 0xA1B2C3D4u));
    SB_CHECK(write_le<std::uint64_t>(m, 6, 0x0102030405060708ull));
    SB_CHECK_EQ(std::to_integer<unsigned>(buf[0]), 0x34u);
    SB_CHECK_EQ(std::to_integer<unsigned>(buf[1]), 0x12u);
    SB_CHECK_EQ(std::to_integer<unsigned>(buf[2]), 0xD4u);
    SB_CHECK_EQ(std::to_integer<unsigned>(buf[5]), 0xA1u);
    SB_CHECK_EQ(std::to_integer<unsigned>(buf[6]), 0x08u);
    SB_CHECK_EQ(std::to_integer<unsigned>(buf[13]), 0x01u);
    SB_CHECK_EQ(read_le<std::uint16_t>(m, 0).value(), std::uint16_t{0x1234});
    SB_CHECK_EQ(read_le<std::uint32_t>(m, 2).value(), 0xA1B2C3D4u);
    SB_CHECK_EQ(read_le<std::uint64_t>(m, 6).value(), 0x0102030405060708ull);
}

SB_TEST(checked_reads_reject_out_of_range) {
    std::array<std::byte, 8> buf{};
    ConstBytes c{buf};
    SB_CHECK(read_le<std::uint64_t>(c, 0).has_value());
    SB_CHECK(!read_le<std::uint64_t>(c, 1).has_value());
    SB_CHECK(!read_le<std::uint32_t>(c, 5).has_value());
    SB_CHECK(!read_le<std::uint16_t>(c, 8).has_value());
    SB_CHECK(!read_le<std::uint16_t>(c, std::numeric_limits<std::size_t>::max()).has_value());
    MutBytes m{buf};
    SB_CHECK(!write_le<std::uint64_t>(m, 1, 1));
    for (auto b : buf) SB_CHECK(b == std::byte{0});  // failed write touched nothing
}

SB_TEST(extent_ok_is_overflow_safe) {
    const auto max = std::numeric_limits<std::size_t>::max();
    SB_CHECK(extent_ok(10, 0, 10));
    SB_CHECK(extent_ok(10, 10, 0));
    SB_CHECK(!extent_ok(10, 11, 0));
    SB_CHECK(!extent_ok(10, 2, max));
    SB_CHECK(!extent_ok(10, max, 2));
    SB_CHECK(!subspan_checked(ConstBytes{}, 0, 1).has_value());
}

SB_TEST(float_bits_preserved) {
    std::array<std::byte, 4> buf{};
    MutBytes m{buf};
    const float values[] = {0.0f, -0.0f, 1.0f, -1.0f, std::numeric_limits<float>::denorm_min(),
                            std::numeric_limits<float>::max()};
    for (float v : values) {
        SB_CHECK(write_f32_le(m, 0, v));
        const float r = read_f32_le(m, 0).value();
        SB_CHECK_EQ(std::bit_cast<std::uint32_t>(r), std::bit_cast<std::uint32_t>(v));
    }
}

SB_TEST(add_overflow_detection) {
    SB_CHECK(!add_overflows(1, 2));
    SB_CHECK(add_overflows(UINT64_MAX, 1));
    SB_CHECK(!add_overflows(UINT64_MAX - 1, 1));
}
