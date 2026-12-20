// SPDX-License-Identifier: MIT
// Receiver playout (docs/06 "Fixed reference configuration", "Output clock", "Receiver algorithm",
// "Quiet sources, losses and short events"). M5: input passes through one persistent stereo
// converter at the drift controller's ratio. Without a converter (nullptr) the M3a raw 48 kHz
// path remains for transport isolation tests. Pure logic: no OS calls, no allocation after
// construction.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "sb/drift.hpp"

namespace sb::rx {

inline constexpr std::uint32_t kOutHz = 48000;
inline constexpr std::uint32_t kQuantum = 480;          // Q: output frames per submission
inline constexpr std::uint64_t kTickNs = 10'000'000;    // T: exact 10 ms
inline constexpr std::uint32_t kTargetFill = 1920;      // B
inline constexpr std::uint32_t kHardCeiling = 4800;     // > 100 ms ready output -> recovery
inline constexpr std::uint32_t kFifoFrames = 8192;      // preallocated stereo output storage
inline constexpr std::uint64_t kQuietNs = 25'000'000;   // minimum "no records" time before a drain
// The quiet time also covers the sender's own cadence: max(kQuietNs, 2 x the longest input burst
// of the span + one tick). A 512-frame sender at 44.1 kHz delivers every 11.6 ms, seen at 10 ms
// ticks as 20 ms gaps; a 2048-frame host block arrives as one 42.7 ms burst (measured M5 result,
// docs/06 "Quiet sources").
inline constexpr std::uint32_t kMaxSubmissionsPerTurn = 3;
inline constexpr std::uint32_t kMaxInputFramesPerTick = kOutHz / 10;  // 100 ms of input

// Host (OBS) mix formats the receiver accepts (decision R5). The receiver always submits kOutHz
// stereo; libobs gives each source one persistent resampler to the mix rate. Stereo only.
[[nodiscard]] constexpr bool host_mix_supported(std::uint32_t hz, std::uint32_t channels) noexcept {
    return channels == 2 && (hz == 44100 || hz == kOutHz);
}

// Preallocated interleaved stereo ring; pops into planar arrays.
class StereoFifo {
public:
    [[nodiscard]] std::uint32_t size() const noexcept { return count_; }
    [[nodiscard]] std::uint32_t space() const noexcept { return kFifoFrames - count_; }
    // All or nothing.
    bool push(const float* interleaved, std::uint32_t frames) noexcept;
    // Pops up to n frames into l/r; returns the number popped.
    std::uint32_t pop_planar(float* l, float* r, std::uint32_t n) noexcept;
    void clear() noexcept { head_ = 0; count_ = 0; }

private:
    std::array<float, std::size_t{kFifoFrames} * 2> buf_{};
    std::uint32_t head_ = 0, count_ = 0;
};

enum class PlayMode : std::uint8_t { priming, streaming, draining };
[[nodiscard]] const char* to_string(PlayMode m) noexcept;

enum class BreakReason : std::uint8_t { gap, overrun, route_change, suppressed, stale, stop, timing };

struct PlayoutStats {
    std::uint64_t blocks = 0, audio_blocks = 0, silent_blocks = 0, partial_blocks = 0;
    std::uint64_t frames_in = 0, frames_out = 0;
    std::uint64_t starvations = 0, quiet_drains = 0, overruns = 0, breaks = 0, primes = 0;
    // M5
    std::uint64_t suspected_starvations = 0;  // drain begun early during established playback
    std::uint64_t tail_pads = 0, tail_rejoins = 0;
    std::uint64_t convert_calls = 0, convert_faults = 0, nonfinite = 0;
    std::uint64_t controller_updates = 0, controller_resets = 0;
    std::uint32_t depth_min = 0xFFFFFFFFu, depth_max = 0;  // ready frames before a streaming pop
    // M6 (converted path only): 48-frame fade to zero on remaining audio at an abrupt dropout,
    // and an equal fade-in on the first audio after the fault recovers (docs/06).
    std::uint64_t fade_outs = 0, fade_ins = 0;
    // Eligible-to-eligible run changes that cleared converter history (docs/03 "Run transition
    // race"); queued output and the controller are kept.
    std::uint64_t run_splices = 0;
};

// Length of the dropout fades (docs/06: "a 48-frame fade to zero is allowed on remaining receiver
// audio and an equal fade-in after fault recovery"). 1 ms at 48 kHz.
inline constexpr std::uint32_t kFadeFrames = 48;
// Faults fade; a route change, suppression or explicit stop discards immediately (never flush old
// material into the next route) and the next start keeps its natural attack.
[[nodiscard]] constexpr bool is_fault(BreakReason r) noexcept {
    return r == BreakReason::gap || r == BreakReason::overrun || r == BreakReason::stale ||
           r == BreakReason::timing;
}

// Per-tick observation for offline time-series analysis (optional, test/diagnostic).
struct TickSample {
    std::uint32_t depth_before_pop;
    std::uint32_t got;
    double correction_ppm, filtered_error;
    PlayMode mode;
};

class Playout {
public:
    // Selects the converter (non-owning, may be nullptr = raw 48 kHz path) and the input rate,
    // and starts a fresh span. Returns false for an unsupported combination.
    bool configure(Converter* converter, std::uint32_t input_hz) noexcept;
    void set_feedback(bool on) noexcept { ctrl_.set_feedback(on); }

    // Appends accepted, contiguous input. Enforces the hard ceiling before append: an append
    // that would exceed it (or the storage) is an overrun -> history dropped, re-prime.
    // Returns false on overrun (the frames were not appended).
    bool push(const float* interleaved, std::uint32_t frames, std::uint64_t now_ns) noexcept;
    // Ends the current span: queued audio is discarded, silence until re-primed.
    void discontinuity(BreakReason why) noexcept;
    // The sender's run changed while the stream stays eligible (docs/03 "Run transition race":
    // "clear old conversion history"). Resets converter history only; queued output, mode and
    // controller are kept, so a fresh attack is not discarded. Call before pushing new-run input.
    void run_splice() noexcept;
    // Renders exactly kQuantum planar frames. `new_input` = records arrived since the last render.
    // `regular` = false for catch-up submissions (controller frozen during recovery).
    // Returns the number of real (non-padding) frames written.
    std::uint32_t render(float* l, float* r, bool new_input, std::uint64_t now_ns, bool regular = true) noexcept;

    [[nodiscard]] PlayMode mode() const noexcept { return mode_; }
    [[nodiscard]] std::uint32_t buffered() const noexcept { return fifo_.size(); }
    [[nodiscard]] const PlayoutStats& stats() const noexcept { return st_; }
    [[nodiscard]] const DriftController& controller() const noexcept { return ctrl_; }
    [[nodiscard]] std::uint32_t input_hz() const noexcept { return input_hz_; }
    [[nodiscard]] bool converting() const noexcept { return conv_ != nullptr; }
    [[nodiscard]] const TickSample& last_tick() const noexcept { return tick_; }
    // Current "no arriving records" threshold (see kQuietNs).
    [[nodiscard]] std::uint64_t quiet_ns() const noexcept;

private:
    bool convert(const float* in, std::uint32_t frames) noexcept;
    void fault() noexcept;
    void end_span() noexcept;  // converter history reset, pad state cleared (FIFO untouched)

    StereoFifo fifo_;
    PlayMode mode_ = PlayMode::priming;
    std::uint64_t last_input_ns_ = 0;
    std::uint64_t burst_ns_ = 0;  // longest single push of this span, as input duration
    // Dropout fades (converted path only; the raw path stays bit-exact for transport tests).
    std::array<float, kFadeFrames> tail_l_{}, tail_r_{};
    std::uint32_t tail_n_ = 0;  // faded remaining audio still to be output
    bool fade_in_ = false;      // next audio after a fault ramps in
    void fade_in_if_pending(float* l, float* r, std::uint32_t got) noexcept;
    bool have_input_ = false;
    bool span_input_ = false;  // input converted since the span began (pad only after real input)
    bool padded_ = false;      // the one bounded zero pad of this quiet span was fed
    Converter* conv_ = nullptr;
    std::uint32_t input_hz_ = kOutHz;
    std::uint32_t calls_this_tick_ = 0;
    DriftController ctrl_;
    PlayoutStats st_;
    TickSample tick_{};
    std::array<float, std::size_t{kScratchFrames} * 2> scratch_{};
    std::array<float, std::size_t{kMaxTailPadFrames} * 2> zeros_{};
};

// Fixed output timestamp grid (docs/06 "Output clock" steps 1-3).
class OutputGrid {
public:
    // Anchors at `now`, bounded below by last submitted stamp + T (rapid reactivation).
    void anchor(std::uint64_t now_ns) noexcept;
    [[nodiscard]] bool anchored() const noexcept { return anchored_; }
    [[nodiscard]] std::uint64_t due_ns() const noexcept { return t0_ + (k_ + 1) * kTickNs; }
    [[nodiscard]] std::uint64_t stamp_ns() const noexcept { return t0_ + k_ * kTickNs; }
    // Number of deadlines that have passed at `now` (0 = not yet due).
    [[nodiscard]] std::uint64_t deadlines_passed(std::uint64_t now_ns) const noexcept {
        const std::uint64_t d = due_ns();
        return now_ns < d ? 0 : 1 + (now_ns - d) / kTickNs;
    }
    void advance() noexcept { last_stamp_ = stamp_ns(); have_last_ = true; ++k_; }
    void disarm() noexcept { anchored_ = false; }
    [[nodiscard]] bool has_last() const noexcept { return have_last_; }
    [[nodiscard]] std::uint64_t last_stamp_ns() const noexcept { return last_stamp_; }

private:
    std::uint64_t t0_ = 0, k_ = 0, last_stamp_ = 0;
    bool anchored_ = false, have_last_ = false;
};

}  // namespace sb::rx
