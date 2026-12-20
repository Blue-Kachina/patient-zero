// SPDX-License-Identifier: MIT
// docs/09 T14 through the fake-clock harness with libsamplerate: +/-1000 ppm (beyond the correction
// range), scheduler pauses (catch-up and beyond-bound), producer clock steps, 1 % marked record loss
// and abrupt route replacement. Pass: bounded queue and correction, visible recovery, no runaway
// playback, no old-route samples in new output, no NaN, and each intentional fault increments its
// matching metric.
#include <cmath>
#include <cstdio>

#include "clock_sim.hpp"
#include "sb/src_converter.hpp"
#include "sbtest.hpp"

namespace {

sbsim::Result run_src(const sbsim::Config& c) {
    sb::rx::SrcConverter conv;
    if (!conv.ok()) return {};
    auto r = sbsim::run(c, &conv);
    std::printf("  %s\n", sbsim::to_json(r, conv.name()).c_str());
    return r;
}

void bounded(const sbsim::Result& r) {
    SB_CHECK(r.reached_streaming);
    SB_CHECK(!r.any_nonfinite);
    SB_CHECK(r.depth_max <= 4800);
    SB_CHECK(r.u_min >= -500.0 && r.u_max <= 500.0);
}

}  // namespace

SB_TEST(t14_plus_1000_ppm_clamps_and_recovers_by_overrun) {
    sbsim::Config c;
    c.ppm = 1000;
    c.seconds = 300;
    const auto r = run_src(c);
    bounded(r);
    SB_CHECK(r.u_max == 500.0);                            // correction pinned at its bound
    SB_CHECK(r.stats.overruns + r.input_overruns >= 1);    // visible recovery, not runaway latency
    SB_CHECK(r.stats.breaks >= 1);
}

SB_TEST(t14_minus_1000_ppm_clamps_and_recovers_by_starvation) {
    sbsim::Config c;
    c.ppm = -1000;
    c.seconds = 300;
    const auto r = run_src(c);
    bounded(r);
    SB_CHECK(r.u_min == -500.0);
    SB_CHECK(r.stats.starvations + r.stats.suspected_starvations >= 1);
}

SB_TEST(t14_scheduler_pauses_catch_up_or_rebase) {
    sbsim::Config c;
    c.seconds = 180;  // the controller restarts from zero after the rebase; allow >= 120 s to converge
    c.ppm = 100;
    for (std::uint64_t t = 1000; t < 5000; t += 1000) c.pauses.push_back({t, 2});  // 20 ms: catch up
    c.pauses.push_back({5200, 20});                                                 // 200 ms: rebase at 52 s
    const auto r = run_src(c);
    bounded(r);
    SB_CHECK_EQ(r.catch_up_renders, 8ull);      // 4 pauses x 2 extra submissions, controller frozen
    SB_CHECK_EQ(r.timing_discontinuities, 1ull);
    SB_CHECK_EQ(r.stats.starvations, 0ull);
    SB_CHECK(std::fabs(r.mean_last30_ppm - 100.0) < 20.0);  // converges again after the rebase
}

SB_TEST(t14_producer_clock_steps) {
    // Forward step: 80 ms of extra frames appear at once -> bounded by the ceiling, overrun counted.
    sbsim::Config f;
    f.seconds = 60;
    f.step_at_tick = 2000;
    f.step_frames = 3840 + 1920;
    const auto rf = run_src(f);
    bounded(rf);
    SB_CHECK(rf.stats.overruns + rf.input_overruns >= 1);
    // Backward step: frames withheld for 80 ms -> quiet drain / suspected starvation, then recovery.
    sbsim::Config b;
    b.seconds = 60;
    b.step_at_tick = 2000;
    b.step_frames = -3840;
    const auto rb = run_src(b);
    bounded(rb);
    SB_CHECK(rb.stats.suspected_starvations + rb.stats.starvations + rb.stats.quiet_drains >= 1);
    SB_CHECK(rb.stats.audio_blocks > 5000);
}

SB_TEST(t14_one_percent_marked_record_loss) {
    sbsim::Config c;
    c.seconds = 60;
    c.loss = 0.01;
    const auto r = run_src(c);
    bounded(r);
    SB_CHECK(r.gaps_injected > 100);
    SB_CHECK(r.stats.breaks >= r.gaps_injected);  // every gap ended the span (re-prime, no splice)
    SB_CHECK(r.stats.controller_resets >= r.gaps_injected);
}

SB_TEST(t14_route_replacement_never_leaks_old_route_samples) {
    sbsim::Config c;
    c.seconds = 20;
    c.dc_signal = true;           // old route +0.25, new route -0.25
    c.route_switch_tick = 1000;
    const auto r = run_src(c);
    bounded(r);
    // Any trace of the old route would be positive; only the new source's converter start-up
    // ringing (well below the old level) may appear.
    std::printf("  largest sample after the replacement: %.4f\n", static_cast<double>(r.max_after_switch));
    SB_CHECK(r.max_after_switch < 0.05f);
}
