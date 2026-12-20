// SPDX-License-Identifier: MIT
#include "sb/drift.hpp"

#include <algorithm>
#include <cmath>

namespace sb::rx {

bool LinearConverter::process(const float* in, std::uint32_t in_frames, float* out, std::uint32_t out_cap,
                              double ratio, std::uint32_t& used, std::uint32_t& made) noexcept {
    used = 0;
    made = 0;
    if (!(ratio > 0.0) || !std::isfinite(ratio) || ratio > 256.0 || ratio < 1.0 / 256.0) return false;
    const double step = 1.0 / ratio;
    if (!have_) {
        if (in_frames == 0) return true;
        last_[0] = in[0];
        last_[1] = in[1];
        have_ = true;
        frac_ = 0.0;
        used = 1;
    }
    while (used < in_frames) {
        const float* x1 = in + std::size_t{used} * 2;
        while (frac_ < 1.0) {
            if (made == out_cap) return true;  // output full: the rest of the input stays unconsumed
            const auto f = static_cast<float>(frac_);
            out[std::size_t{made} * 2] = last_[0] + (x1[0] - last_[0]) * f;
            out[std::size_t{made} * 2 + 1] = last_[1] + (x1[1] - last_[1]) * f;
            ++made;
            frac_ += step;
        }
        frac_ -= 1.0;
        last_[0] = x1[0];
        last_[1] = x1[1];
        ++used;
    }
    return true;
}

void DriftController::update(std::uint32_t q) noexcept {
    e_ += kSmoothing * ((static_cast<double>(q) - 1920.0) - e_);
    double target = 0.0;
    if (feedback_) {
        target = kGainPpmPerFrame * e_;
        if (target > kRangePpm || target < -kRangePpm) ++clamp_ticks_;
        target = std::clamp(target, -kRangePpm, kRangePpm);
    }
    u_ += std::clamp(target - u_, -kSlewPpmPerTick, kSlewPpmPerTick);
}

}  // namespace sb::rx
