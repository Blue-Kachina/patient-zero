// SPDX-License-Identifier: MIT
// Monotonic tick arithmetic and a deterministic fake clock for tests.
// Production Win32 code samples QPC in platform/win; the core only sees raw ticks.
#pragma once

#include <atomic>
#include <cstdint>

namespace sb {

// Overflow-safe ticks -> nanoseconds using quotient/remainder (docs/03 "Compare QPC deltas").
[[nodiscard]] constexpr std::uint64_t ticks_to_ns(std::uint64_t ticks, std::uint64_t freq) noexcept {
    if (freq == 0) return 0;
    const std::uint64_t q = ticks / freq;
    const std::uint64_t r = ticks % freq;
    constexpr std::uint64_t kNs = 1'000'000'000ull;
    if (q > UINT64_MAX / kNs) return UINT64_MAX;
    // r < freq, so r * kNs can overflow only when freq > ~1.8e10; split once more.
    const std::uint64_t whole = q * kNs;
    std::uint64_t frac;
    if (r <= UINT64_MAX / kNs) {
        frac = r * kNs / freq;
    } else {
        frac = static_cast<std::uint64_t>(static_cast<long double>(r) * kNs / freq);
    }
    return whole > UINT64_MAX - frac ? UINT64_MAX : whole + frac;
}

// Duration in ticks for `ms` milliseconds at `freq`, rounded down, saturating.
[[nodiscard]] constexpr std::uint64_t ms_to_ticks(std::uint64_t ms, std::uint64_t freq) noexcept {
    const std::uint64_t q = freq / 1000, r = freq % 1000;
    if (q != 0 && ms > UINT64_MAX / q) return UINT64_MAX;
    return ms * q + (ms * r) / 1000;
}

// Age classification of a stamp relative to `now`. A stamp in the future by more than
// `skew_ticks` is reported as future (persistent future stamps are rejected by callers).
enum class StampAge { fresh, stale, future };

[[nodiscard]] constexpr StampAge classify_stamp(std::uint64_t now, std::uint64_t stamp,
                                                std::uint64_t max_age_ticks,
                                                std::uint64_t skew_ticks) noexcept {
    if (stamp > now) return (stamp - now) <= skew_ticks ? StampAge::fresh : StampAge::future;
    return (now - stamp) > max_age_ticks ? StampAge::stale : StampAge::fresh;
}

// Deterministic monotonic clock for unit tests. Thread-safe reads, single advancing owner.
class FakeClock {
public:
    explicit FakeClock(std::uint64_t freq = 10'000'000, std::uint64_t start = 0) noexcept
        : freq_(freq), ticks_(start) {}
    [[nodiscard]] std::uint64_t frequency() const noexcept { return freq_; }
    [[nodiscard]] std::uint64_t now() const noexcept { return ticks_.load(std::memory_order_acquire); }
    void advance_ticks(std::uint64_t d) noexcept { ticks_.fetch_add(d, std::memory_order_acq_rel); }
    void advance_ms(std::uint64_t ms) noexcept { advance_ticks(ms_to_ticks(ms, freq_)); }
    // Monotonic: refuses to move backwards.
    bool set(std::uint64_t t) noexcept {
        std::uint64_t cur = ticks_.load(std::memory_order_acquire);
        while (t >= cur) {
            if (ticks_.compare_exchange_weak(cur, t, std::memory_order_acq_rel)) return true;
        }
        return false;
    }

private:
    std::uint64_t freq_;
    std::atomic<std::uint64_t> ticks_;
};

}  // namespace sb
