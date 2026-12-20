// SPDX-License-Identifier: MIT
#include "sb/src_converter.hpp"

#include <samplerate.h>

namespace sb::rx {

SrcConverter::SrcConverter() noexcept {
    int e = 0;
    state_ = src_new(SRC_SINC_MEDIUM_QUALITY, 2, &e);
    err_ = e;
}

SrcConverter::~SrcConverter() {
    if (state_) src_delete(static_cast<SRC_STATE*>(state_));
}

void SrcConverter::reset() noexcept {
    if (state_) err_ = src_reset(static_cast<SRC_STATE*>(state_));
}

bool SrcConverter::process(const float* in, std::uint32_t in_frames, float* out, std::uint32_t out_cap, double ratio,
                           std::uint32_t& used, std::uint32_t& made) noexcept {
    used = 0;
    made = 0;
    if (!state_ || src_is_valid_ratio(ratio) == 0) return false;
    SRC_DATA d{};
    d.data_in = in;
    d.data_out = out;
    d.input_frames = static_cast<long>(in_frames);
    d.output_frames = static_cast<long>(out_cap);
    d.end_of_input = 0;
    d.src_ratio = ratio;  // smooth ratio change from the previous call (no src_set_ratio step)
    err_ = src_process(static_cast<SRC_STATE*>(state_), &d);
    if (err_ != 0 || d.input_frames_used < 0 || d.output_frames_gen < 0) return false;
    used = static_cast<std::uint32_t>(d.input_frames_used);
    made = static_cast<std::uint32_t>(d.output_frames_gen);
    return used <= in_frames && made <= out_cap;
}

const char* SrcConverter::library_version() noexcept { return src_get_version(); }

}  // namespace sb::rx
