// SPDX-License-Identifier: MIT
// Clock-drift correction and the rate-converter seam (docs/06 "Fixed reference configuration",
// "Receiver algorithm"). Pure logic: no OS calls, no allocation after construction.
// The reference converter for products is libsamplerate (sb-src, BSD-2-Clause); the core only
// knows the interface plus a small linear-interpolation reference used by tests.
#pragma once

#include <cstdint>

namespace sb::rx {

// Controller constants: same gain, bounds and slew as verification/clock_model.py.
inline constexpr double kSmoothing = 0.005;      // EWMA coefficient per regular tick
inline constexpr double kGainPpmPerFrame = 2.0;  // proportional gain
inline constexpr double kRangePpm = 500.0;       // correction clamp
inline constexpr double kSlewPpmPerTick = 2.0;   // correction slew limit

// Conversion bounds.
inline constexpr std::uint32_t kMaxChunkFrames = 4096;      // input frames per converter call
inline constexpr std::uint32_t kScratchFrames = 8192;       // converter output scratch
inline constexpr std::uint32_t kMaxConvertCallsPerTick = 16;
inline constexpr std::uint32_t kMaxInputHz = 96000;

[[nodiscard]] constexpr bool supported_input_rate(std::uint32_t hz) noexcept {
    return hz == 44100 || hz == 48000 || hz == 96000;
}
// ceil(0.005 * input_hz): the single bounded zero pad at the end of a quiet span.
[[nodiscard]] constexpr std::uint32_t tail_pad_frames(std::uint32_t input_hz) noexcept {
    return (input_hz * 5 + 999) / 1000;
}
// 100 ms of input: the accepted batch bound per tick.
[[nodiscard]] constexpr std::uint32_t max_input_frames_per_tick(std::uint32_t input_hz) noexcept {
    return input_hz / 10;
}
inline constexpr std::uint32_t kMaxTailPadFrames = tail_pad_frames(kMaxInputHz);
inline constexpr std::uint32_t kMaxStageFrames = max_input_frames_per_tick(kMaxInputHz);

// Stereo rate converter with one continuous state across calls (interleaved L,R frames).
// ratio = output rate / input rate. Implementations must not allocate in process() or reset().
class Converter {
public:
    virtual ~Converter() = default;
    virtual void reset() noexcept = 0;
    // Consumes up to in_frames and produces up to out_cap frames. `used`/`made` report progress.
    // Returns false on an internal error (the caller treats it as a fault).
    virtual bool process(const float* in, std::uint32_t in_frames, float* out, std::uint32_t out_cap, double ratio,
                         std::uint32_t& used, std::uint32_t& made) noexcept = 0;
    [[nodiscard]] virtual const char* name() const noexcept = 0;
};

// Reference linear interpolator (tests and diagnostics only; not a product-quality converter).
class LinearConverter final : public Converter {
public:
    void reset() noexcept override { have_ = false; frac_ = 0.0; }
    bool process(const float* in, std::uint32_t in_frames, float* out, std::uint32_t out_cap, double ratio,
                 std::uint32_t& used, std::uint32_t& made) noexcept override;
    [[nodiscard]] const char* name() const noexcept override { return "linear-reference"; }

private:
    float last_[2] = {0.0f, 0.0f};
    double frac_ = 0.0;  // position of the next output between last_ and the next input frame
    bool have_ = false;
};

// Proportional drift controller with EWMA error filter, range clamp and slew limit.
class DriftController {
public:
    void reset() noexcept { e_ = 0.0; u_ = 0.0; }
    // Ratio for this tick's conversion. A queue running high (u > 0) yields fewer output frames.
    [[nodiscard]] double ratio(std::uint32_t input_hz) const noexcept {
        return (48000.0 / static_cast<double>(input_hz)) * (1.0 - u_ / 1'000'000.0);
    }
    // One regular tick with continuous input; q = ready output frames before the pop.
    void update(std::uint32_t q) noexcept;
    void set_feedback(bool on) noexcept { feedback_ = on; }  // false = negative control (u stays 0)
    [[nodiscard]] bool feedback() const noexcept { return feedback_; }
    [[nodiscard]] double correction_ppm() const noexcept { return u_; }
    [[nodiscard]] double filtered_error() const noexcept { return e_; }
    [[nodiscard]] std::uint64_t clamp_ticks() const noexcept { return clamp_ticks_; }

private:
    double e_ = 0.0, u_ = 0.0;
    bool feedback_ = true;
    std::uint64_t clamp_ticks_ = 0;
};

}  // namespace sb::rx
