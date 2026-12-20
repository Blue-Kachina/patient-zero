// SPDX-License-Identifier: MIT
#include "sb/state.hpp"

#include <algorithm>

namespace sb {

namespace {
constexpr std::array<std::byte, 4> kStateMagic = {std::byte{'S'}, std::byte{'B'}, std::byte{'S'},
                                                  std::byte{'T'}};
}

std::array<std::byte, kStateBytes> encode_state(const PersistedSettings& s) noexcept {
    std::array<std::byte, kStateBytes> out{};
    MutBytes b{out};
    std::copy(kStateMagic.begin(), kStateMagic.end(), out.begin());
    (void)write_le<std::uint16_t>(b, 4, kStateVersion);
    (void)write_le<std::uint16_t>(b, 6, static_cast<std::uint16_t>(kStateBytes));
    out[8] = static_cast<std::byte>(s.route <= kRouteSteps ? s.route : 0);
    out[9] = static_cast<std::byte>(s.bypass ? 1 : 0);
    return out;  // bytes 10..15 stay zero
}

StateStatus decode_state(ConstBytes b, PersistedSettings& out) noexcept {
    if (b.size() != kStateBytes) return StateStatus::length;
    if (!std::equal(kStateMagic.begin(), kStateMagic.end(), b.begin())) return StateStatus::magic;
    if (read_le<std::uint16_t>(b, 4).value_or(0) != kStateVersion) return StateStatus::version;
    if (read_le<std::uint16_t>(b, 6).value_or(0) != kStateBytes) return StateStatus::length;
    const auto route = std::to_integer<std::uint8_t>(b[8]);
    const auto bypass = std::to_integer<std::uint8_t>(b[9]);
    if (route > kRouteSteps || bypass > 1) return StateStatus::range;
    for (std::size_t i = 10; i < kStateBytes; ++i) {
        if (b[i] != std::byte{0}) return StateStatus::reserved;
    }
    out = PersistedSettings{route, bypass == 1};
    return StateStatus::ok;
}

}  // namespace sb
