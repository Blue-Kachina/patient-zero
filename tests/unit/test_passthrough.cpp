// SPDX-License-Identifier: MIT
// T03: identity for float/double, in-place/separate, silence flags, inactive buses,
// all listed block sizes; sanitization only on the capture branch.
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <vector>

#include "files.hpp"
#include "sb/passthrough.hpp"
#include "sbtest.hpp"

using namespace sb;

namespace {

const std::int32_t kSizes[] = {0, 1, 63, 64, 127, 128, 255, 256, 511, 512, 513, 1024, 8192};

template <typename T>
using Bits = std::conditional_t<sizeof(T) == 4, std::uint32_t, std::uint64_t>;

// Host-like data including signed zeros, subnormals, extremes and non-finite values.
template <typename T>
std::vector<T> host_signal(std::size_t n, std::uint64_t seed) {
    sbtest::Rng rng(seed);
    std::vector<T> v(n);
    const T specials[] = {T(0), -T(0), std::numeric_limits<T>::denorm_min(), -std::numeric_limits<T>::denorm_min(),
                          std::numeric_limits<T>::max(), std::numeric_limits<T>::lowest(),
                          std::numeric_limits<T>::infinity(), -std::numeric_limits<T>::infinity(),
                          std::numeric_limits<T>::quiet_NaN(), T(1), T(-1), T(4.0)};
    for (std::size_t i = 0; i < n; ++i) {
        if (rng.below(8) == 0) {
            v[i] = specials[rng.below(std::size(specials))];
        } else {
            // Raw bit patterns too: preserves NaN payloads through identity.
            if (rng.below(4) == 0) {
                v[i] = std::bit_cast<T>(static_cast<Bits<T>>(rng.next()));
            } else {
                v[i] = static_cast<T>(static_cast<double>(rng.below(2000001)) / 1e6 - 1.0);
            }
        }
    }
    return v;
}

template <typename T>
bool same_bits(const T* a, const T* b, std::size_t n) {
    return std::memcmp(a, b, n * sizeof(T)) == 0;
}

template <typename T>
void identity_separate() {
    for (std::int32_t n : kSizes) {
        const std::size_t len = static_cast<std::size_t>(n);
        auto l = host_signal<T>(len, 11 + n), r = host_signal<T>(len, 97 + n);
        const auto l0 = l, r0 = r;
        std::vector<T> ol(len + 1, T(7)), or_(len + 1, T(7));  // guard element
        T* ins[2] = {l.data(), r.data()};
        T* outs[2] = {ol.data(), or_.data()};
        BusView<const T> in{ins, 2, 0b10, true};
        BusView<T> out{outs, 2, 0, true};
        const auto st = pass_through(in, out, n);
        if (n == 0) {
            SB_CHECK(st == PassStatus::zero_frames);
            SB_CHECK(ol[0] == T(7));
            continue;
        }
        SB_CHECK(st == PassStatus::ok);
        SB_CHECK(same_bits(ol.data(), l0.data(), len));
        SB_CHECK(same_bits(or_.data(), r0.data(), len));
        SB_CHECK(same_bits(l.data(), l0.data(), len));  // input untouched
        SB_CHECK(ol[len] == T(7) && or_[len] == T(7));  // no overrun
        SB_CHECK_EQ(out.silence_flags, 0b10ull);
    }
}

template <typename T>
void identity_in_place() {
    for (std::int32_t n : kSizes) {
        const std::size_t len = static_cast<std::size_t>(n);
        auto l = host_signal<T>(len, 5 + n), r = host_signal<T>(len, 6 + n);
        const auto l0 = l, r0 = r;
        T* chans[2] = {l.data(), r.data()};
        BusView<const T> in{chans, 2, 0, true};
        BusView<T> out{chans, 2, 0, true};
        (void)pass_through(in, out, n);
        SB_CHECK(same_bits(l.data(), l0.data(), len));
        SB_CHECK(same_bits(r.data(), r0.data(), len));
    }
}

template <typename T>
void capture_sanitizes_without_touching_output() {
    SpscRecordQueue q(256);
    CaptureFrontEnd cap(q, 8192);
    std::size_t expected_records = 0;
    std::uint64_t serial = 1;
    for (std::int32_t n : kSizes) {
        const std::size_t len = static_cast<std::size_t>(n);
        auto l = host_signal<T>(len, 1234 + n), r = host_signal<T>(len, 4321 + n);
        const auto l0 = l, r0 = r;
        T* chans[2] = {l.data(), r.data()};
        BusView<const T> in{chans, 2, 0, true};
        BusView<T> out{chans, 2, 0, true};
        (void)pass_through(in, out, n);
        const auto res = cap.capture(in, n, CaptureStamp{serial++, 1, 999});
        // Host buffers unchanged by capture, including NaN/Inf.
        SB_CHECK(same_bits(l.data(), l0.data(), len));
        SB_CHECK(same_bits(r.data(), r0.data(), len));
        if (n == 0) {
            SB_CHECK(res == CaptureResult::zero_frames);
            continue;
        }
        SB_REQUIRE(res == CaptureResult::published);
        const std::size_t pieces = (len + 511) / 512;
        std::size_t done = 0;
        for (std::size_t p = 0; p < pieces; ++p) {
            const auto& rec = q.consumer_slot(p);
            SB_CHECK_EQ(rec.first_frame, static_cast<std::uint64_t>(done));
            SB_CHECK_EQ(rec.qpc, 999ull);
            for (std::uint32_t i = 0; i < rec.frames; ++i) {
                for (int c = 0; c < 2; ++c) {
                    const T src = (c == 0 ? l0 : r0)[done + i];
                    const float got = rec.samples[2 * i + c];
                    SB_CHECK(std::isfinite(got));  // no NaN/Inf to the converter
                    const float want = std::isfinite(src) && std::isfinite(static_cast<float>(src))
                                           ? static_cast<float>(src) : 0.0f;
                    SB_CHECK_EQ(std::bit_cast<std::uint32_t>(got), std::bit_cast<std::uint32_t>(want));
                }
            }
            done += rec.frames;
        }
        SB_CHECK_EQ(done, len);
        q.release(pieces);
        expected_records += pieces;
    }
    SB_CHECK(cap.samples_sanitized() > 0);
    SB_CHECK_EQ(q.read_cursor(), static_cast<std::uint64_t>(expected_records));
}

}  // namespace

SB_TEST(identity_float_separate) { identity_separate<float>(); }
SB_TEST(identity_double_separate) { identity_separate<double>(); }
SB_TEST(identity_float_in_place) { identity_in_place<float>(); }
SB_TEST(identity_double_in_place) { identity_in_place<double>(); }
SB_TEST(capture_float_sanitized_copy_only) { capture_sanitizes_without_touching_output<float>(); }
SB_TEST(capture_double_sanitized_copy_only) { capture_sanitizes_without_touching_output<double>(); }

SB_TEST(double_beyond_float_range_is_zeroed_in_capture) {
    SpscRecordQueue q(4);
    CaptureFrontEnd cap(q, 8192);
    double l[3] = {1e300, -1e39, 3.0e38};  // two unrepresentable, one representable
    double r[3] = {1e-300, -0.0, 0.5};     // underflow to zero is representable
    double* ch[2] = {l, r};
    SB_REQUIRE(cap.capture(BusView<const double>{ch, 2, 0, true}, 3, {1, 1, 1}) == CaptureResult::published);
    const auto& rec = q.consumer_slot(0);
    SB_CHECK_EQ(rec.samples[0], 0.0f);
    SB_CHECK_EQ(rec.samples[2], 0.0f);
    SB_CHECK_EQ(rec.samples[4], static_cast<float>(3.0e38));
    SB_CHECK_EQ(std::bit_cast<std::uint32_t>(rec.samples[3]), std::bit_cast<std::uint32_t>(-0.0f));  // signed zero kept
    SB_CHECK_EQ(cap.samples_sanitized(), 2ull);
}

SB_TEST(silent_flag_channels_captured_as_zero) {
    SpscRecordQueue q(4);
    CaptureFrontEnd cap(q, 8192);
    float l[4] = {0.1f, 0.2f, 0.3f, 0.4f};
    float r[4] = {9, 9, 9, 9};  // garbage despite flag: capture must emit explicit zeros
    float* ch[2] = {l, r};
    SB_REQUIRE(cap.capture(BusView<const float>{ch, 2, 0b10, true}, 4, {1, 1, 1}) == CaptureResult::published);
    const auto& rec = q.consumer_slot(0);
    for (int i = 0; i < 4; ++i) {
        SB_CHECK_EQ(rec.samples[2 * i], l[i]);
        SB_CHECK_EQ(rec.samples[2 * i + 1], 0.0f);
    }
}

SB_TEST(missing_input_zeroes_stale_output) {
    for (bool inactive : {true, false}) {
        std::vector<float> ol(64, 5.0f), or_(64, 5.0f);
        float* outs[2] = {ol.data(), or_.data()};
        BusView<float> out{outs, 2, 0, true};
        BusView<const float> in{};  // no channels
        if (inactive) {
            float dummy[64] = {};
            static float* chans[2];
            chans[0] = dummy;
            chans[1] = dummy;
            in = BusView<const float>{chans, 2, 0, false};
        }
        SB_CHECK(pass_through(in, out, 64) == PassStatus::input_missing);
        for (int i = 0; i < 64; ++i) SB_CHECK(ol[i] == 0.0f && or_[i] == 0.0f);
        SB_CHECK_EQ(out.silence_flags, 0b11ull);
    }
}

SB_TEST(inactive_or_malformed_output_touches_nothing) {
    std::vector<double> a(16, 3.0), b(16, 3.0);
    double* chans[2] = {a.data(), b.data()};
    double* one[1] = {a.data()};
    double* withnull[2] = {a.data(), nullptr};
    BusView<const double> in{chans, 2, 0, true};
    BusView<double> inactive{chans, 2, 0, false};
    SB_CHECK(pass_through(in, inactive, 16) == PassStatus::output_inactive);
    BusView<double> mono{one, 1, 0, true};
    SB_CHECK(pass_through(in, mono, 16) == PassStatus::malformed);
    BusView<double> nulled{withnull, 2, 0, true};
    SB_CHECK(pass_through(in, nulled, 16) == PassStatus::malformed);
    BusView<double> ok{chans, 2, 0, true};
    SB_CHECK(pass_through(in, ok, -1) == PassStatus::malformed);
    for (double x : a) SB_CHECK(x == 3.0);
}

SB_TEST(capture_rejects_invalid_input_and_over_bound_without_partial_commit) {
    SpscRecordQueue q(32);
    CaptureFrontEnd cap(q, 1024);  // prepared host maximum below 8192
    std::vector<float> buf(8192, 0.25f);
    float* ch[2] = {buf.data(), buf.data()};
    float* bad[2] = {buf.data(), nullptr};
    SB_CHECK(cap.capture(BusView<const float>{bad, 2, 0, true}, 64, {1, 1, 1}) == CaptureResult::invalid_input);
    SB_CHECK(cap.capture(BusView<const float>{ch, 2, 0, true}, 1025, {1, 1, 1}) == CaptureResult::dropped_bound);
    SB_CHECK_EQ(q.write_cursor(), 0ull);
    SB_CHECK_EQ(cap.frames_dropped_bound(), 1025ull);
    SB_CHECK_EQ(cap.frames_dropped_invalid(), 64ull);
    // Next accepted record's index exposes the gap.
    SB_REQUIRE(cap.capture(BusView<const float>{ch, 2, 0, true}, 10, {1, 1, 1}) == CaptureResult::published);
    SB_CHECK_EQ(q.consumer_slot(0).first_frame, 64ull + 1025ull);
    // Absolute bound is 8192 even if configured larger.
    CaptureFrontEnd big(q, 100000);
    SB_CHECK_EQ(big.capture_bound(), 8192u);
}
