// SPDX-License-Identifier: MIT
// Persisted processor state (docs/04-vst3.md "State bytes") and atomic settings words.
#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

#include "sb/bytes.hpp"

namespace sb {

// --- Persisted state, revision 1: exactly 16 little-endian bytes -------------
inline constexpr std::size_t kStateBytes = 16;
inline constexpr std::uint16_t kStateVersion = 1;

struct PersistedSettings {
    std::uint8_t route = 0;  // 0 = Off, 1..8 = A..H
    bool bypass = false;
    friend bool operator==(const PersistedSettings&, const PersistedSettings&) = default;
};

enum class StateStatus { ok, length, magic, version, range, reserved };

[[nodiscard]] std::array<std::byte, kStateBytes> encode_state(const PersistedSettings& s) noexcept;

// Validates into `out` only on success; `out` is untouched on any failure.
[[nodiscard]] StateStatus decode_state(ConstBytes bytes, PersistedSettings& out) noexcept;

// --- Parameter normalization (docs/04-vst3.md "Block rules" 1) ----------------
inline constexpr std::uint32_t kRouteSteps = 8;

// Returns false for non-finite input (caller ignores the point).
[[nodiscard]] inline bool normalized_to_route(double x, std::uint8_t& route) noexcept {
    if (!std::isfinite(x)) return false;
    x = x < 0.0 ? 0.0 : (x > 1.0 ? 1.0 : x);
    route = static_cast<std::uint8_t>(std::floor(x * kRouteSteps + 0.5));
    return true;
}
[[nodiscard]] inline bool normalized_to_bypass(double x, bool& bypass) noexcept {
    if (!std::isfinite(x)) return false;
    x = x < 0.0 ? 0.0 : (x > 1.0 ? 1.0 : x);
    bypass = x >= 0.5;
    return true;
}
[[nodiscard]] constexpr double route_to_normalized(std::uint8_t route) noexcept {
    return static_cast<double>(route) / kRouteSteps;
}

// --- Config word: route bits 0-3, bypass bit 4, revision bits 5-63 ------------
struct ConfigWord {
    static constexpr std::uint64_t kRouteMask = 0xF;
    static constexpr std::uint64_t kBypassBit = 0x10;
    static constexpr unsigned kRevisionShift = 5;
    static constexpr std::uint64_t kMaxRevision = (std::uint64_t{1} << 59) - 1;

    [[nodiscard]] static constexpr std::uint64_t pack(std::uint8_t route, bool bypass,
                                                      std::uint64_t revision) noexcept {
        return (route & kRouteMask) | (bypass ? kBypassBit : 0) |
               ((revision & kMaxRevision) << kRevisionShift);
    }
    [[nodiscard]] static constexpr std::uint8_t route(std::uint64_t w) noexcept {
        return static_cast<std::uint8_t>(w & kRouteMask);
    }
    [[nodiscard]] static constexpr bool bypass(std::uint64_t w) noexcept { return (w & kBypassBit) != 0; }
    [[nodiscard]] static constexpr std::uint64_t revision(std::uint64_t w) noexcept {
        return w >> kRevisionShift;
    }
};

// --- Desired publication word: route 4 bits, mode 4 bits, serial 56 bits -------
// Local to one process; never compared with a wire sequence number.
struct PublicationToken {
    static constexpr std::uint64_t kSerialMask = (std::uint64_t{1} << 56) - 1;

    [[nodiscard]] static constexpr std::uint64_t pack(std::uint8_t route, std::uint8_t mode,
                                                      std::uint64_t serial) noexcept {
        return (route & 0xFu) | (static_cast<std::uint64_t>(mode & 0xFu) << 4) | ((serial & kSerialMask) << 8);
    }
    [[nodiscard]] static constexpr std::uint8_t route(std::uint64_t w) noexcept {
        return static_cast<std::uint8_t>(w & 0xF);
    }
    [[nodiscard]] static constexpr std::uint8_t mode(std::uint64_t w) noexcept {
        return static_cast<std::uint8_t>((w >> 4) & 0xF);
    }
    [[nodiscard]] static constexpr std::uint64_t serial(std::uint64_t w) noexcept { return w >> 8; }
};

}  // namespace sb
