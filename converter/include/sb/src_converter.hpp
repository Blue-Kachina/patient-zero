// SPDX-License-Identifier: MIT
// libsamplerate-backed stereo converter (docs/06: SRC_SINC_MEDIUM_QUALITY, one continuous state,
// interleaved stereo converted together, src_process with end_of_input = 0 and src_ratio).
// Construction allocates (src_new); process() and reset() do not.
#pragma once

#include "sb/drift.hpp"

namespace sb::rx {

class SrcConverter final : public Converter {
public:
    SrcConverter() noexcept;  // check ok() afterwards
    ~SrcConverter() override;
    SrcConverter(const SrcConverter&) = delete;
    SrcConverter& operator=(const SrcConverter&) = delete;

    [[nodiscard]] bool ok() const noexcept { return state_ != nullptr; }
    [[nodiscard]] int last_error() const noexcept { return err_; }
    void reset() noexcept override;
    bool process(const float* in, std::uint32_t in_frames, float* out, std::uint32_t out_cap, double ratio,
                 std::uint32_t& used, std::uint32_t& made) noexcept override;
    [[nodiscard]] const char* name() const noexcept override { return "libsamplerate-0.2.2-sinc-medium"; }
    [[nodiscard]] static const char* library_version() noexcept;

private:
    void* state_ = nullptr;  // SRC_STATE*
    int err_ = 0;
};

}  // namespace sb::rx
