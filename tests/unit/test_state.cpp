// SPDX-License-Identifier: MIT
// State codec, parameter normalization and atomic settings words.
#include <array>
#include <cmath>
#include <limits>
#include <vector>

#include "files.hpp"
#include "sb/state.hpp"
#include "sbtest.hpp"

using namespace sb;

SB_TEST(state_round_trip_all_values) {
    for (std::uint8_t route = 0; route <= 8; ++route) {
        for (bool bypass : {false, true}) {
            const auto b = encode_state({route, bypass});
            PersistedSettings s{};
            SB_REQUIRE(decode_state(b, s) == StateStatus::ok);
            SB_CHECK(s == (PersistedSettings{route, bypass}));
        }
    }
}

SB_TEST(state_rejects_and_keeps_prior) {
    const auto good = encode_state({3, true});
    PersistedSettings prior{7, false};
    auto bad = [&](std::vector<std::byte> b, StateStatus expect) {
        PersistedSettings s = prior;
        SB_CHECK(decode_state(b, s) == expect);
        SB_CHECK(s == prior);
    };
    std::vector<std::byte> v(good.begin(), good.end());
    bad({v.begin(), v.end() - 1}, StateStatus::length);  // truncated
    auto longer = v;
    longer.push_back(std::byte{0});
    bad(longer, StateStatus::length);
    bad({}, StateStatus::length);
    auto m = v; m[0] = std::byte{'X'}; bad(m, StateStatus::magic);
    m = v; m[4] = std::byte{2}; bad(m, StateStatus::version);
    m = v; m[6] = std::byte{17}; bad(m, StateStatus::length);
    m = v; m[8] = std::byte{9}; bad(m, StateStatus::range);
    m = v; m[9] = std::byte{2}; bad(m, StateStatus::range);
    m = v; m[15] = std::byte{1}; bad(m, StateStatus::reserved);
}

SB_TEST(state_fuzz_exhaustive_single_byte) {
    // Every single-byte value at every offset: accept only structurally valid states.
    const auto good = encode_state({2, false});
    for (std::size_t i = 0; i < kStateBytes; ++i) {
        for (unsigned x = 0; x < 256; ++x) {
            auto b = good;
            b[i] = static_cast<std::byte>(x);
            PersistedSettings s{};
            const bool ok = decode_state(b, s) == StateStatus::ok;
            bool valid = true;
            if (i < 4 && b[i] != good[i]) valid = false;
            if ((i == 4 || i == 5 || i == 6 || i == 7) && b[i] != good[i]) valid = false;
            if (i == 8 && x > 8) valid = false;
            if (i == 9 && x > 1) valid = false;
            if (i >= 10 && x != 0) valid = false;
            SB_CHECK_EQ(ok, valid);
        }
    }
}

SB_TEST(state_random_bytes_never_accept_invalid) {
    sbtest::Rng rng(0x5EED0001);
    int accepted = 0;
    for (int n = 0; n < 100000; ++n) {
        std::vector<std::byte> b(rng.below(20));
        for (auto& x : b) x = static_cast<std::byte>(rng.next() & 0xFF);
        if (rng.below(2) && b.size() >= 4) { b[0] = std::byte{'S'}; b[1] = std::byte{'B'}; b[2] = std::byte{'S'}; b[3] = std::byte{'T'}; }
        PersistedSettings s{};
        if (decode_state(b, s) == StateStatus::ok) {
            ++accepted;
            SB_CHECK(b.size() == 16 && s.route <= 8);
            SB_CHECK(encode_state(s) == (std::array<std::byte, 16>{b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7], b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]}));
        }
    }
    (void)accepted;
}

SB_TEST(route_normalization) {
    std::uint8_t r = 99;
    SB_CHECK(normalized_to_route(0.0, r) && r == 0);
    SB_CHECK(normalized_to_route(1.0, r) && r == 8);
    SB_CHECK(normalized_to_route(0.125, r) && r == 1);
    SB_CHECK(normalized_to_route(0.0624, r) && r == 0);
    SB_CHECK(normalized_to_route(0.0625, r) && r == 1);  // floor(0.5+0.5)
    SB_CHECK(normalized_to_route(-3.0, r) && r == 0);
    SB_CHECK(normalized_to_route(7.0, r) && r == 8);
    r = 5;
    SB_CHECK(!normalized_to_route(std::numeric_limits<double>::quiet_NaN(), r) && r == 5);
    SB_CHECK(!normalized_to_route(std::numeric_limits<double>::infinity(), r) && r == 5);
    for (std::uint8_t k = 0; k <= 8; ++k) {
        SB_CHECK(normalized_to_route(route_to_normalized(k), r) && r == k);
    }
    bool b = false;
    SB_CHECK(normalized_to_bypass(0.5, b) && b);
    SB_CHECK(normalized_to_bypass(0.4999, b) && !b);
    SB_CHECK(!normalized_to_bypass(std::nan(""), b));
}

SB_TEST(config_and_token_words) {
    const auto w = ConfigWord::pack(8, true, 12345);
    SB_CHECK_EQ(ConfigWord::route(w), std::uint8_t{8});
    SB_CHECK(ConfigWord::bypass(w));
    SB_CHECK_EQ(ConfigWord::revision(w), 12345ull);
    const auto m = ConfigWord::pack(0, false, ConfigWord::kMaxRevision);
    SB_CHECK_EQ(ConfigWord::revision(m), ConfigWord::kMaxRevision);
    SB_CHECK_EQ(ConfigWord::route(m), std::uint8_t{0});
    const auto t = PublicationToken::pack(3, 4, 0xABCDEF);
    SB_CHECK_EQ(PublicationToken::route(t), std::uint8_t{3});
    SB_CHECK_EQ(PublicationToken::mode(t), std::uint8_t{4});
    SB_CHECK_EQ(PublicationToken::serial(t), 0xABCDEFull);
}
