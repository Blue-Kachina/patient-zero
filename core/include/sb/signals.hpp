// SPDX-License-Identifier: MIT
// Deterministic synthetic test signals shared by sb-publish and sb-consume (docs/08 M2).
// Both processes compute the same float values from the absolute frame index, so the
// consumer can verify pre-SRC frames exactly.
#pragma once

#include <cmath>
#include <cstdint>
#include <numbers>
#include <string_view>

namespace sb::signals {

enum class Kind { counter, stereo_id, silence, bursts };

[[nodiscard]] inline bool parse_kind(std::string_view s, Kind& out) noexcept {
    if (s == "counter") { out = Kind::counter; return true; }
    if (s == "stereo-id") { out = Kind::stereo_id; return true; }
    if (s == "silence") { out = Kind::silence; return true; }
    if (s == "bursts") { out = Kind::bursts; return true; }
    return false;
}
[[nodiscard]] inline const char* to_string(Kind k) noexcept {
    switch (k) {
        case Kind::counter: return "counter";
        case Kind::stereo_id: return "stereo-id";
        case Kind::silence: return "silence";
        case Kind::bursts: return "bursts";
    }
    return "?";
}

// Exact 24-bit repeating sample counter; right channel has the opposite sign (docs/09 T05).
[[nodiscard]] inline void counter_frame(std::uint64_t n, float& l, float& r) noexcept {
    const auto v = static_cast<std::int32_t>(n & 0xFFFFFF);
    l = static_cast<float>(v);
    r = static_cast<float>(-v);
}

// Left 997 Hz, right 1499 Hz, -20 dBFS peak (0.1). Phase uses n mod rate, so values are
// exact and periodic per second for integer frequencies.
inline constexpr double kStereoIdPeak = 0.1;
inline constexpr double kLeftHz = 997.0;
inline constexpr double kRightHz = 1499.0;

[[nodiscard]] inline void stereo_id_frame(std::uint64_t n, std::uint32_t rate, float& l, float& r) noexcept {
    const double t = static_cast<double>(n % rate) / static_cast<double>(rate);
    l = static_cast<float>(kStereoIdPeak * std::sin(2.0 * std::numbers::pi * kLeftHz * t));
    r = static_cast<float>(kStereoIdPeak * std::sin(2.0 * std::numbers::pi * kRightHz * t));
}

// The recording-check pattern of verification/audio_check.py at 48 kHz: every second a 250 ms
// lead, a 500 ms burst (left 997 Hz, right 1499 Hz, -20 dBFS peak, 5 ms linear fades), 250 ms rest.
[[nodiscard]] inline void bursts_frame(std::uint64_t n, std::uint32_t rate, float& l, float& r) noexcept {
    const double i = static_cast<double>(n % rate);
    const double fs = static_cast<double>(rate);
    double a = (i - 0.25 * fs) / (0.005 * fs);
    const double down = (0.75 * fs - i) / (0.005 * fs);
    a = a < down ? a : down;
    a = a < 1.0 ? a : 1.0;
    a = a > 0.0 ? a * kStereoIdPeak : 0.0;
    l = static_cast<float>(a * std::sin(2.0 * std::numbers::pi * kLeftHz * i / fs));
    r = static_cast<float>(a * std::sin(2.0 * std::numbers::pi * kRightHz * i / fs));
}

[[nodiscard]] inline void frame(Kind k, std::uint64_t n, std::uint32_t rate, float& l, float& r) noexcept {
    switch (k) {
        case Kind::counter: counter_frame(n, l, r); return;
        case Kind::stereo_id: stereo_id_frame(n, rate, l, r); return;
        case Kind::silence: l = 0.0f; r = 0.0f; return;
        case Kind::bursts: bursts_frame(n, rate, l, r); return;
    }
}

}  // namespace sb::signals
