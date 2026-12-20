// SPDX-License-Identifier: MIT
#include "sb/playout.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace sb::rx {

const char* to_string(PlayMode m) noexcept {
    switch (m) {
        case PlayMode::priming: return "priming";
        case PlayMode::streaming: return "streaming";
        case PlayMode::draining: return "draining";
    }
    return "?";
}

bool StereoFifo::push(const float* in, std::uint32_t frames) noexcept {
    if (frames > space()) return false;
    std::uint32_t tail = (head_ + count_) % kFifoFrames;
    std::uint32_t left = frames;
    while (left) {
        const std::uint32_t n = std::min(left, kFifoFrames - tail);
        std::memcpy(&buf_[std::size_t{tail} * 2], in, std::size_t{n} * 2 * sizeof(float));
        in += std::size_t{n} * 2;
        left -= n;
        tail = (tail + n) % kFifoFrames;
    }
    count_ += frames;
    return true;
}

std::uint32_t StereoFifo::pop_planar(float* l, float* r, std::uint32_t n) noexcept {
    n = std::min(n, count_);
    for (std::uint32_t i = 0; i < n; ++i) {
        const std::size_t at = std::size_t{(head_ + i) % kFifoFrames} * 2;
        l[i] = buf_[at];
        r[i] = buf_[at + 1];
    }
    head_ = (head_ + n) % kFifoFrames;
    count_ -= n;
    return n;
}

bool Playout::configure(Converter* converter, std::uint32_t input_hz) noexcept {
    if (converter == nullptr ? input_hz != kOutHz : !supported_input_rate(input_hz)) return false;
    conv_ = converter;
    input_hz_ = input_hz;
    discontinuity(BreakReason::stop);
    return true;
}

void Playout::end_span() noexcept {
    if (conv_) conv_->reset();
    padded_ = false;
    span_input_ = false;
    burst_ns_ = 0;
}

std::uint64_t Playout::quiet_ns() const noexcept {
    const std::uint64_t cadence = 2 * burst_ns_ + kTickNs;
    return cadence > kQuietNs ? cadence : kQuietNs;
}

void Playout::fault() noexcept {
    ++st_.convert_faults;
    discontinuity(BreakReason::overrun);
}

// Converts with this tick's ratio and appends exactly the generated frames. Enforces the hard
// ceiling before append. Bounded: at most kMaxConvertCallsPerTick converter calls per tick.
bool Playout::convert(const float* in, std::uint32_t frames) noexcept {
    const double ratio = ctrl_.ratio(input_hz_);
    while (frames > 0) {
        if (calls_this_tick_ >= kMaxConvertCallsPerTick) {
            fault();
            return false;
        }
        const std::uint32_t chunk = std::min(frames, kMaxChunkFrames);
        std::uint32_t used = 0, made = 0;
        const bool ok = conv_->process(in, chunk, scratch_.data(), kScratchFrames, ratio, used, made);
        ++calls_this_tick_;
        ++st_.convert_calls;
        if (!ok || used > chunk || made > kScratchFrames || (used == 0 && made == 0)) {
            fault();  // error, bounds violation or no progress
            return false;
        }
        for (std::uint32_t i = 0; i < made * 2; ++i) {
            if (!std::isfinite(scratch_[i])) {
                ++st_.nonfinite;
                fault();
                return false;
            }
        }
        if (std::uint64_t{fifo_.size()} + made > kHardCeiling || made > fifo_.space()) {
            discontinuity(BreakReason::overrun);
            ++st_.overruns;
            return false;
        }
        fifo_.push(scratch_.data(), made);
        in += std::size_t{used} * 2;
        frames -= used;
    }
    return true;
}

bool Playout::push(const float* interleaved, std::uint32_t frames, std::uint64_t now_ns) noexcept {
    last_input_ns_ = now_ns;
    have_input_ = true;
    if (frames == 0) return true;
    if (input_hz_ != 0) {  // bounded: a push is at most 100 ms of input (receiver drain bound)
        const std::uint64_t ns = std::uint64_t{frames} * 1'000'000'000ull / input_hz_;
        if (ns > burst_ns_) burst_ns_ = ns;
    }
    st_.frames_in += frames;
    if (conv_ == nullptr) {  // M3a raw path (48 kHz only)
        if (std::uint64_t{fifo_.size()} + frames > kHardCeiling || frames > fifo_.space()) {
            discontinuity(BreakReason::overrun);
            ++st_.overruns;
            return false;
        }
        fifo_.push(interleaved, frames);
        return true;
    }
    if (mode_ == PlayMode::draining && padded_) {
        // New input during tail drain: keep the converted tail, no further pad, reset history at
        // the break, append the fresh audio in order and re-prime if short.
        conv_->reset();
        padded_ = false;
        ++st_.tail_rejoins;
        mode_ = PlayMode::priming;
    }
    span_input_ = true;
    return convert(interleaved, frames);
}

void Playout::discontinuity(BreakReason why) noexcept {
    tail_n_ = 0;
    if (conv_ != nullptr && is_fault(why)) {
        // Abrupt dropout during audible playback: keep up to 48 frames of the remaining audio,
        // faded linearly to zero, for the next output block; the recovery then fades in.
        if ((mode_ == PlayMode::streaming || mode_ == PlayMode::draining) && fifo_.size() > 0) {
            tail_n_ = fifo_.pop_planar(tail_l_.data(), tail_r_.data(), kFadeFrames);
            for (std::uint32_t i = 0; i < tail_n_; ++i) {
                const float g = static_cast<float>(tail_n_ - 1 - i) / static_cast<float>(tail_n_);
                tail_l_[i] *= g;
                tail_r_[i] *= g;
            }
            ++st_.fade_outs;
            fade_in_ = true;
        }
    } else {
        fade_in_ = false;  // a new route or an explicit restart keeps its natural attack
    }
    fifo_.clear();
    end_span();
    ctrl_.reset();
    ++st_.controller_resets;
    if (mode_ != PlayMode::priming) ++st_.primes;
    mode_ = PlayMode::priming;
    ++st_.breaks;
}

void Playout::run_splice() noexcept {
    if (conv_ != nullptr) conv_->reset();
    ++st_.run_splices;
}

void Playout::fade_in_if_pending(float* l, float* r, std::uint32_t got) noexcept {
    if (!fade_in_ || got == 0) return;
    const std::uint32_t n = std::min(got, kFadeFrames);
    for (std::uint32_t i = 0; i < n; ++i) {
        const float g = static_cast<float>(i) / static_cast<float>(kFadeFrames);
        l[i] *= g;
        r[i] *= g;
    }
    fade_in_ = false;
    ++st_.fade_ins;
}

std::uint32_t Playout::render(float* l, float* r, bool new_input, std::uint64_t now_ns, bool regular) noexcept {
    ++st_.blocks;
    calls_this_tick_ = 0;
    std::uint32_t got = 0;
    std::uint32_t q = fifo_.size();
    std::uint32_t depth = q;
    if (tail_n_ > 0) {
        // The faded remainder of the broken span goes out first, alone in this block; the new
        // span (if already primed) starts on the next tick.
        std::memcpy(l, tail_l_.data(), std::size_t{tail_n_} * sizeof(float));
        std::memcpy(r, tail_r_.data(), std::size_t{tail_n_} * sizeof(float));
        got = tail_n_;
        tail_n_ = 0;
    } else if (q > kHardCeiling) {  // defensive: convert/push already enforce the ceiling
        discontinuity(BreakReason::overrun);
        ++st_.overruns;
    } else {
        if (conv_ != nullptr && !padded_ && span_input_ && have_input_ && !new_input &&
            (now_ns - last_input_ns_ >= quiet_ns() || (mode_ == PlayMode::streaming && q < kQuantum))) {
            // Quiet span begins (or processing looks suspended): freeze correction, feed one bounded
            // zero pad to reveal the converter's delayed tail, then drain even below B.
            if (mode_ == PlayMode::streaming) ++st_.suspected_starvations;
            padded_ = true;
            ++st_.tail_pads;
            const std::uint32_t pad = tail_pad_frames(input_hz_);
            if (convert(zeros_.data(), pad)) {
                mode_ = PlayMode::draining;
            }
            q = fifo_.size();
            depth = q;
        }
        if (mode_ == PlayMode::priming) {
            if (q >= kTargetFill) {
                mode_ = PlayMode::streaming;
            } else if (conv_ == nullptr && q > 0 && have_input_ && !new_input && now_ns - last_input_ns_ >= quiet_ns()) {
                mode_ = PlayMode::draining;  // raw path: short isolated event, play it out
            }
        } else if (conv_ == nullptr && mode_ == PlayMode::draining && q >= kTargetFill) {
            mode_ = PlayMode::streaming;
        }
        if (mode_ == PlayMode::streaming) {
            if (q >= kQuantum) {
                if (regular && conv_ != nullptr) {
                    ctrl_.update(q);
                    ++st_.controller_updates;
                }
                st_.depth_min = std::min(st_.depth_min, q);
                st_.depth_max = std::max(st_.depth_max, q);
            }
            got = fifo_.pop_planar(l, r, kQuantum);
            fade_in_if_pending(l, r, got);
            if (got < kQuantum) {
                // Below Q while streaming: quiet end of input or real starvation.
                if (new_input) {
                    ++st_.starvations;
                    if (conv_ != nullptr && got > 0) {  // fade the valid partial span to zero
                        const std::uint32_t n = std::min(got, kFadeFrames);
                        for (std::uint32_t i = 0; i < n; ++i) {
                            const float g = static_cast<float>(n - 1 - i) / static_cast<float>(n);
                            l[got - n + i] *= g;
                            r[got - n + i] *= g;
                        }
                        ++st_.fade_outs;
                    }
                    if (conv_ != nullptr) fade_in_ = true;
                } else {
                    ++st_.quiet_drains;
                }
                fifo_.clear();
                end_span();
                mode_ = PlayMode::priming;
            }
        } else if (mode_ == PlayMode::draining) {
            got = fifo_.pop_planar(l, r, kQuantum);
            fade_in_if_pending(l, r, got);
            if (fifo_.size() == 0) {
                ++st_.quiet_drains;
                end_span();  // reset after the FIFO drains
                mode_ = PlayMode::priming;
            }
        }
    }
    if (got < kQuantum) {
        std::memset(l + got, 0, std::size_t{kQuantum - got} * sizeof(float));
        std::memset(r + got, 0, std::size_t{kQuantum - got} * sizeof(float));
    }
    if (got == kQuantum) ++st_.audio_blocks;
    else if (got == 0) ++st_.silent_blocks;
    else ++st_.partial_blocks;
    st_.frames_out += got;
    tick_ = TickSample{depth, got, ctrl_.correction_ppm(), ctrl_.filtered_error(), mode_};
    return got;
}

void OutputGrid::anchor(std::uint64_t now_ns) noexcept {
    std::uint64_t t0 = now_ns;
    if (have_last_ && t0 < last_stamp_ + kTickNs) t0 = last_stamp_ + kTickNs;  // never repeat a stamp
    t0_ = t0;
    k_ = 0;
    anchored_ = true;
}

}  // namespace sb::rx
