// SPDX-License-Identifier: MIT
// Host-neutral identity pass-through and capture branch (docs/04-vst3.md "Block rules").
// The VST3 adapter maps Steinberg ProcessData onto BusView; no host types appear here.
// Real-time safe: no allocation, locks, waits, logging or system calls.
#pragma once

#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>

#include "sb/spsc_queue.hpp"

namespace sb {

inline constexpr std::int32_t kStereo = 2;
inline constexpr std::uint64_t kStereoSilenceMask = 0b11;
inline constexpr std::uint32_t kMaxCaptureFrames = 8192;

template <typename T>
struct BusView {
    static_assert(std::is_same_v<std::remove_const_t<T>, float> ||
                  std::is_same_v<std::remove_const_t<T>, double>);
    T* const* channels = nullptr;
    std::int32_t num_channels = 0;
    std::uint64_t silence_flags = 0;
    bool active = true;
};

enum class PassStatus {
    ok,              // valid stereo in/out, host bits preserved
    zero_frames,     // N == 0: nothing touched
    input_missing,   // output valid, input absent/inactive: output zeroed, silence flagged
    output_inactive, // output bus inactive/absent: nothing touched
    malformed,       // invalid sizes/pointers: nothing touched
};

namespace detail {
template <typename T>
[[nodiscard]] inline bool stereo_ptrs_valid(const BusView<T>& b) noexcept {
    return b.active && b.channels != nullptr && b.num_channels == kStereo && b.channels[0] != nullptr &&
           b.channels[1] != nullptr;
}
}  // namespace detail

// Identity: copies exact bits for separate buffers, does nothing for in-place buffers.
// Writes out.silence_flags. Never touches memory it cannot prove valid.
template <typename T>
[[nodiscard]] inline PassStatus pass_through(const BusView<const T>& in, BusView<T>& out,
                                             std::int32_t frames) noexcept {
    if (frames < 0) return PassStatus::malformed;
    if (frames == 0) return PassStatus::zero_frames;
    if (!out.active || out.channels == nullptr || out.num_channels == 0) return PassStatus::output_inactive;
    if (out.num_channels != kStereo || out.channels[0] == nullptr || out.channels[1] == nullptr) {
        return PassStatus::malformed;
    }
    const std::size_t bytes = static_cast<std::size_t>(frames) * sizeof(T);
    if (!detail::stereo_ptrs_valid(in)) {
        // Missing input: never leave a stale output buffer.
        for (std::int32_t c = 0; c < kStereo; ++c) std::memset(out.channels[c], 0, bytes);
        out.silence_flags = kStereoSilenceMask;
        return PassStatus::input_missing;
    }
    for (std::int32_t c = 0; c < kStereo; ++c) {
        const T* src = in.channels[c];
        T* dst = out.channels[c];
        if (static_cast<const void*>(src) != static_cast<const void*>(dst)) std::memcpy(dst, src, bytes);
    }
    out.silence_flags = in.silence_flags & kStereoSilenceMask;
    return PassStatus::ok;
}

// Converts one host sample for the capture copy. Non-finite or unrepresentable -> +0, counted.
template <typename T>
[[nodiscard]] inline float sanitize_sample(T x, std::uint32_t& replaced) noexcept {
    if constexpr (std::is_same_v<T, float>) {
        if (!std::isfinite(x)) {
            ++replaced;
            return 0.0f;
        }
        return x;
    } else {
        if (!std::isfinite(x)) {
            ++replaced;
            return 0.0f;
        }
        const float f = static_cast<float>(x);
        if (!std::isfinite(f)) {
            ++replaced;
            return 0.0f;
        }
        return f;
    }
}

struct CaptureStamp {
    std::uint64_t token = 0;            // PublicationToken word
    std::uint64_t config_revision = 0;  // ConfigWord revision
    std::uint64_t qpc = 0;              // one sample at callback entry
};

enum class CaptureResult { published, zero_frames, dropped_full, dropped_bound, invalid_input };

// Owns the callback-side frame index and loss counters. One instance per processor,
// used only from the audio callback (counters are readable from any thread).
class CaptureFrontEnd {
public:
    CaptureFrontEnd(SpscRecordQueue& queue, std::uint32_t capture_bound) noexcept
        : queue_(queue), bound_(capture_bound > kMaxCaptureFrames ? kMaxCaptureFrames : capture_bound) {}

    [[nodiscard]] std::uint32_t capture_bound() const noexcept { return bound_; }

    // Captures a whole callback or nothing. The first-frame index restarts at 0 whenever the
    // token changes, and advances by N for every positive-N call, including dropped calls.
    template <typename T>
    CaptureResult capture(const BusView<const T>& in, std::int32_t frames, const CaptureStamp& stamp) noexcept {
        if (frames <= 0) return frames == 0 ? CaptureResult::zero_frames : CaptureResult::invalid_input;
        if (stamp.token != last_token_) {
            last_token_ = stamp.token;
            next_frame_ = 0;
        }
        const std::uint64_t first = next_frame_;
        next_frame_ += static_cast<std::uint64_t>(frames);
        const auto n = static_cast<std::uint32_t>(frames);
        if (!detail::stereo_ptrs_valid(in)) {
            bump(dropped_invalid_, n);
            return CaptureResult::invalid_input;
        }
        if (n > bound_) {
            bump(dropped_bound_, n);
            return CaptureResult::dropped_bound;
        }
        const std::size_t pieces = (n + kLocalMaxFrames - 1) / kLocalMaxFrames;
        if (queue_.free_slots() < pieces) {
            bump(dropped_full_, n);
            return CaptureResult::dropped_full;
        }
        std::uint32_t replaced = 0;
        std::uint32_t done = 0;
        for (std::size_t p = 0; p < pieces; ++p) {
            LocalRecord& rec = queue_.producer_slot(p);
            const std::uint32_t len = (n - done) < kLocalMaxFrames ? (n - done) : kLocalMaxFrames;
            rec.token = stamp.token;
            rec.config_revision = stamp.config_revision;
            rec.first_frame = first + done;
            rec.qpc = stamp.qpc;
            rec.frames = len;
            for (std::uint32_t c = 0; c < static_cast<std::uint32_t>(kStereo); ++c) {
                float* dst = rec.samples + c;
                if ((in.silence_flags >> c) & 1u) {
                    for (std::uint32_t i = 0; i < len; ++i) dst[2 * i] = 0.0f;
                } else {
                    const T* src = in.channels[c] + done;
                    for (std::uint32_t i = 0; i < len; ++i) dst[2 * i] = sanitize_sample(src[i], replaced);
                }
            }
            done += len;
        }
        queue_.commit(pieces);  // once per complete callback
        bump(captured_, n);
        if (replaced != 0) bump(sanitized_, replaced);
        return CaptureResult::published;
    }

    [[nodiscard]] std::uint64_t frames_captured() const noexcept { return captured_.load(std::memory_order_relaxed); }
    [[nodiscard]] std::uint64_t frames_dropped_full() const noexcept { return dropped_full_.load(std::memory_order_relaxed); }
    [[nodiscard]] std::uint64_t frames_dropped_bound() const noexcept { return dropped_bound_.load(std::memory_order_relaxed); }
    [[nodiscard]] std::uint64_t frames_dropped_invalid() const noexcept { return dropped_invalid_.load(std::memory_order_relaxed); }
    [[nodiscard]] std::uint64_t samples_sanitized() const noexcept { return sanitized_.load(std::memory_order_relaxed); }
    [[nodiscard]] std::uint64_t next_frame_index() const noexcept { return next_frame_; }

private:
    static void bump(std::atomic<std::uint64_t>& c, std::uint64_t n) noexcept {
        // Single writer: load+store avoids a locked RMW on the audio thread.
        c.store(c.load(std::memory_order_relaxed) + n, std::memory_order_relaxed);
    }
    SpscRecordQueue& queue_;
    const std::uint32_t bound_;
    std::uint64_t last_token_ = 0;
    std::uint64_t next_frame_ = 0;
    std::atomic<std::uint64_t> captured_{0}, dropped_full_{0}, dropped_bound_{0}, dropped_invalid_{0},
        sanitized_{0};
};

}  // namespace sb
