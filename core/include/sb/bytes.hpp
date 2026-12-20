// SPDX-License-Identifier: MIT
// Explicit little-endian accessors over checked byte spans.
// Portable: no host ABI or Win32 headers. Never overlays structs on bytes.
#pragma once

#include <array>
#include <bit>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <optional>
#include <type_traits>
#include <span>

namespace sb {

static_assert(CHAR_BIT == 8, "8-bit bytes required");
static_assert(sizeof(float) == 4 && std::numeric_limits<float>::is_iec559, "IEEE binary32 required");
static_assert(sizeof(double) == 8 && std::numeric_limits<double>::is_iec559, "IEEE binary64 required");

using ConstBytes = std::span<const std::byte>;
using MutBytes = std::span<std::byte>;

// True when [offset, offset+width) lies inside a buffer of `size` bytes, overflow-safe.
[[nodiscard]] constexpr bool extent_ok(std::size_t size, std::size_t offset, std::size_t width) noexcept {
    return offset <= size && width <= size - offset;
}

namespace detail {
template <typename U>
[[nodiscard]] inline U load_le_unchecked(const std::byte* p) noexcept {
    U v = 0;
    for (std::size_t i = 0; i < sizeof(U); ++i) {
        v |= static_cast<U>(static_cast<U>(std::to_integer<std::uint8_t>(p[i])) << (8u * i));
    }
    return v;
}
template <typename U>
inline void store_le_unchecked(std::byte* p, U v) noexcept {
    for (std::size_t i = 0; i < sizeof(U); ++i) {
        p[i] = static_cast<std::byte>(static_cast<std::uint8_t>(v >> (8u * i)));
    }
}
}  // namespace detail

// Checked reads: return nullopt when the field does not fit.
template <typename U>
[[nodiscard]] inline std::optional<U> read_le(ConstBytes b, std::size_t offset) noexcept {
    static_assert(std::is_unsigned_v<U>);
    if (!extent_ok(b.size(), offset, sizeof(U))) return std::nullopt;
    return detail::load_le_unchecked<U>(b.data() + offset);
}

// Checked writes: return false (and write nothing) when the field does not fit.
template <typename U>
[[nodiscard]] inline bool write_le(MutBytes b, std::size_t offset, U v) noexcept {
    static_assert(std::is_unsigned_v<U>);
    if (!extent_ok(b.size(), offset, sizeof(U))) return false;
    detail::store_le_unchecked<U>(b.data() + offset, v);
    return true;
}

[[nodiscard]] inline std::optional<float> read_f32_le(ConstBytes b, std::size_t offset) noexcept {
    auto u = read_le<std::uint32_t>(b, offset);
    if (!u) return std::nullopt;
    return std::bit_cast<float>(*u);
}

[[nodiscard]] inline bool write_f32_le(MutBytes b, std::size_t offset, float v) noexcept {
    return write_le<std::uint32_t>(b, offset, std::bit_cast<std::uint32_t>(v));
}

// Checked sub-span. Returns an empty optional instead of an out-of-range span.
[[nodiscard]] inline std::optional<ConstBytes> subspan_checked(ConstBytes b, std::size_t offset,
                                                              std::size_t width) noexcept {
    if (!extent_ok(b.size(), offset, width)) return std::nullopt;
    return b.subspan(offset, width);
}
[[nodiscard]] inline std::optional<MutBytes> subspan_checked(MutBytes b, std::size_t offset,
                                                            std::size_t width) noexcept {
    if (!extent_ok(b.size(), offset, width)) return std::nullopt;
    return b.subspan(offset, width);
}

// Overflow-checked unsigned addition.
[[nodiscard]] constexpr bool add_overflows(std::uint64_t a, std::uint64_t b) noexcept {
    return a > UINT64_MAX - b;
}

}  // namespace sb
