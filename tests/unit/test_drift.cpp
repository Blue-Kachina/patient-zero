// SPDX-License-Identifier: MIT
// M5 core logic without libsamplerate: controller arithmetic, the reference linear converter and
// the converter-backed playout rules (docs/06 "Receiver algorithm", "Quiet sources ...").
#include <cmath>
#include <vector>

#include "sb/drift.hpp"
#include "sb/playout.hpp"
#include "sbtest.hpp"

using namespace sb::rx;

namespace {

struct Out {
    std::vector<float> l = std::vector<float>(kQuantum), r = std::vector<float>(kQuantum);
};

std::vector<float> tone(std::uint32_t frames, float amp, std::uint64_t first = 0) {
    std::vector<float> v(std::size_t{frames} * 2);
    for (std::uint32_t i = 0; i < frames; ++i) {
        const double ph = 2.0 * 3.141592653589793 * static_cast<double>(first + i) / 64.0;
        v[std::size_t{i} * 2] = amp * static_cast<float>(std::sin(ph));
        v[std::size_t{i} * 2 + 1] = -v[std::size_t{i} * 2];
    }
    return v;
}

}  // namespace

SB_TEST(controller_follows_the_reference_pseudocode) {
    DriftController c;
    double e = 0, u = 0;
    const std::uint32_t qs[] = {1920, 2400, 2400, 1000, 4000, 4000, 4000, 1920, 500, 1920};
    for (int rep = 0; rep < 300; ++rep) {
        for (std::uint32_t q : qs) {
            c.update(q);
            e = e + 0.005 * ((static_cast<double>(q) - 1920.0) - e);
            const double target = std::fmax(-500.0, std::fmin(500.0, 2.0 * e));
            u = u + std::fmax(-2.0, std::fmin(2.0, target - u));
            SB_CHECK(std::fabs(c.filtered_error() - e) < 1e-12);
            SB_CHECK(std::fabs(c.correction_ppm() - u) < 1e-12);
        }
    }
    // Sign: a queue running high gives u > 0 and a ratio below nominal (fewer output frames).
    DriftController h;
    for (int i = 0; i < 1000; ++i) h.update(2920);
    SB_CHECK(h.correction_ppm() > 0);
    SB_CHECK(h.ratio(48000) < 1.0);
    SB_CHECK(std::fabs(h.ratio(44100) - (48000.0 / 44100.0) * (1 - h.correction_ppm() / 1e6)) < 1e-15);
    // Slew limit and clamp.
    DriftController s;
    s.update(100000);
    SB_CHECK(std::fabs(s.correction_ppm() - 2.0) < 1e-12);
    for (int i = 0; i < 5000; ++i) s.update(100000);
    SB_CHECK(std::fabs(s.correction_ppm() - 500.0) < 1e-12);
    SB_CHECK(s.clamp_ticks() > 0);
    // Negative control: no feedback, u stays 0.
    DriftController n;
    n.set_feedback(false);
    for (int i = 0; i < 1000; ++i) n.update(4000);
    SB_CHECK_EQ(n.correction_ppm(), 0.0);
    SB_CHECK(n.filtered_error() > 0);
}

SB_TEST(constants_match_the_reference_table) {
    SB_CHECK_EQ(tail_pad_frames(44100), 221u);  // ceil(220.5)
    SB_CHECK_EQ(tail_pad_frames(48000), 240u);
    SB_CHECK_EQ(tail_pad_frames(96000), 480u);
    SB_CHECK_EQ(max_input_frames_per_tick(96000), 9600u);
    SB_CHECK(supported_input_rate(44100) && supported_input_rate(48000) && supported_input_rate(96000));
    SB_CHECK(!supported_input_rate(88200) && !supported_input_rate(0));
}

SB_TEST(linear_converter_counts_and_continuity_across_calls) {
    for (double ratio : {1.0, 48000.0 / 44100.0, 0.5, 1.0005, 0.9995}) {
        LinearConverter c;
        std::vector<float> out(8192 * 2);
        std::uint64_t in_total = 0, out_total = 0;
        std::uint32_t used = 0, made = 0;
        for (int call = 0; call < 2000; ++call) {
            const std::uint32_t n = 1 + static_cast<std::uint32_t>((call * 37) % 300);
            auto in = tone(n, 0.5f, in_total);
            SB_REQUIRE(c.process(in.data(), n, out.data(), 8192, ratio, used, made));
            SB_CHECK_EQ(used, n);
            in_total += used;
            out_total += made;
        }
        const double expect = static_cast<double>(in_total) * ratio;
        SB_CHECK(std::fabs(static_cast<double>(out_total) - expect) <= 2.0);
    }
    // Output capacity is honoured and the remainder stays unconsumed.
    LinearConverter c;
    auto in = tone(1000, 0.5f);
    std::vector<float> out(100 * 2);
    std::uint32_t used = 0, made = 0;
    SB_REQUIRE(c.process(in.data(), 1000, out.data(), 100, 1.0, used, made));
    SB_CHECK_EQ(made, 100u);
    SB_CHECK(used < 1000u);
    SB_CHECK(!c.process(in.data(), 10, out.data(), 100, 0.0, used, made));  // invalid ratio
    SB_CHECK(!c.process(in.data(), 10, out.data(), 100, NAN, used, made));
}

SB_TEST(configure_rejects_unsupported_rates) {
    Playout p;
    LinearConverter lc;
    SB_CHECK(!p.configure(nullptr, 44100));  // raw path is 48 kHz only
    SB_CHECK(p.configure(nullptr, 48000));
    SB_CHECK(!p.configure(&lc, 88200));
    SB_CHECK(p.configure(&lc, 44100) && p.input_hz() == 44100 && p.converting());
}

SB_TEST(converted_stream_primes_streams_and_updates_controller) {
    Playout p;
    LinearConverter lc;
    SB_REQUIRE(p.configure(&lc, 44100));
    Out o;
    std::uint64_t now = 0, sent = 0;
    double late = 0;
    for (int tick = 0; tick < 18000; ++tick) {  // 180 s, like the reference ideal model
        now += kTickNs;
        const std::uint64_t total = static_cast<std::uint64_t>(tick + 1) * 441;
        auto in = tone(static_cast<std::uint32_t>(total - sent), 0.25f, sent);
        SB_CHECK(p.push(in.data(), static_cast<std::uint32_t>(total - sent), now));
        sent = total;
        p.render(o.l.data(), o.r.data(), true, now);
        for (std::uint32_t i = 0; i < kQuantum; ++i) SB_CHECK(o.l[i] == -o.r[i]);  // channel pairing kept
        if (tick >= 15000) late += p.controller().correction_ppm();
    }
    SB_CHECK(p.mode() == PlayMode::streaming);
    SB_CHECK_EQ(p.stats().starvations + p.stats().suspected_starvations + p.stats().overruns, 0ull);
    SB_CHECK(p.stats().controller_updates > 17900);
    SB_CHECK(p.stats().depth_min >= 1440 && p.stats().depth_max <= 2400);
    SB_CHECK(std::fabs(late / 3000.0) < 20.0);  // last-30-s mean correction, no drift injected
}

SB_TEST(quiet_end_pads_once_drains_and_resets) {
    Playout p;
    LinearConverter lc;
    SB_REQUIRE(p.configure(&lc, 48000));
    Out o;
    std::uint64_t now = kTickNs;
    auto in = tone(2400, 0.25f);
    SB_CHECK(p.push(in.data(), 2400, now));
    SB_CHECK_EQ(p.render(o.l.data(), o.r.data(), true, now), kQuantum);
    std::uint64_t total = kQuantum;
    for (int i = 0; i < 20; ++i) {
        now += kTickNs;
        total += p.render(o.l.data(), o.r.data(), false, now);
    }
    // 2400 input frames + one pad of 240 frames, minus the converter's first-sample start.
    SB_CHECK(total >= 2400 - 2 && total <= 2400 + 240);
    SB_CHECK_EQ(p.stats().tail_pads, 1ull);
    SB_CHECK_EQ(p.stats().quiet_drains, 1ull);
    SB_CHECK_EQ(p.stats().suspected_starvations, 1ull);  // streaming fell below Q with no input
    SB_CHECK_EQ(p.stats().starvations, 0ull);
    SB_CHECK(p.mode() == PlayMode::priming && p.buffered() == 0);
    // No pad without new real input: further quiet ticks stay silent and do not pad again.
    for (int i = 0; i < 10; ++i) {
        now += kTickNs;
        SB_CHECK_EQ(p.render(o.l.data(), o.r.data(), false, now), 0u);
    }
    SB_CHECK_EQ(p.stats().tail_pads, 1ull);
}

SB_TEST(quiet_threshold_follows_sender_cadence_512_at_44100) {
    // Reproducer for the M5 process trial (44.1 kHz, 512-frame sender, 2-3 holes per 150 s while
    // 48/128 and 96/256 had none). A 512-frame sender (11.6 ms) leaves about one 10 ms tick in
    // seven without a new block, so "time since the last push" can already be 10 ms old when an
    // 18 ms system-wide stall (the trial's worst late wake) delays sender and receiver together.
    // The receiver wakes first, sees no record for >= 25 ms and, under a fixed 25 ms rule, pads
    // and drains in mid-stream. The stall here starts 1 ms after the tick following an empty tick.
    Playout p;
    LinearConverter lc;
    SB_REQUIRE(p.configure(&lc, 44100));
    Out o;
    const double block_s = 512.0 / 44100.0;
    std::uint64_t k = 0, now = 0, gaps_over_25ms = 0, last_push = 0, stalls = 0;
    double stall_from = -1, stall_to = -1;  // seconds
    bool prev_empty = false;
    for (int tick = 1; tick <= 6000; ++tick) {  // 60 s
        const double nominal = static_cast<double>(tick) * 0.010;
        if (prev_empty && tick % 300 > 150 && nominal > stall_to + 3.0) {  // about every 3 s
            stall_from = nominal - 0.009;
            stall_to = stall_from + 0.018;
            ++stalls;
        }
        const double t = (nominal >= stall_from && nominal < stall_to) ? stall_to : nominal;
        now = static_cast<std::uint64_t>(t * 1e9);
        std::uint32_t frames = 0;
        while (true) {
            double due = static_cast<double>(k + 1) * block_s;
            if (due >= stall_from && due < stall_to + 0.001) due = stall_to + 0.001;  // sender resumes 1 ms later
            if (due > t) break;
            frames += 512;
            ++k;
        }
        const bool in = frames != 0;
        if (in) {
            auto x = tone(frames, 0.25f, (k * 512) - frames);
            SB_CHECK(p.push(x.data(), frames, now));
            last_push = now;
        } else if (p.mode() == PlayMode::streaming && now - last_push >= kQuietNs) {
            ++gaps_over_25ms;  // the old fixed rule would have padded here
        }
        prev_empty = !in;
        p.render(o.l.data(), o.r.data(), in, now);
    }
    SB_CHECK(stalls >= 10);
    SB_CHECK(gaps_over_25ms > 0);  // the scenario really contains >= 20 ms visible gaps plus delay
    SB_CHECK_EQ(p.stats().tail_pads, 0ull);
    SB_CHECK_EQ(p.stats().suspected_starvations + p.stats().starvations, 0ull);
    SB_CHECK(p.mode() == PlayMode::streaming);
    // At least one block (2 x 11.6 ms + 10 ms); the burst after a stall (3 blocks, 34.8 ms) raises
    // it to about 80 ms for the rest of the span. That only delays the tail of an isolated short
    // event: a sender that stops while streaming is caught by the FIFO-below-Q clause (next check).
    SB_CHECK(p.quiet_ns() >= 33'000'000 && p.quiet_ns() <= 110'000'000);
    // A genuine stop is still detected (FIFO below Q, or the cadence-based quiet time).
    const std::uint64_t stop = now;
    while (p.stats().tail_pads == 0 && now - stop < 200'000'000) {
        now += kTickNs;
        p.render(o.l.data(), o.r.data(), false, now);
    }
    SB_CHECK_EQ(p.stats().tail_pads, 1ull);
    SB_CHECK(now - stop <= 60'000'000);
}

SB_TEST(quiet_threshold_floor_is_25ms_and_resets_with_the_span) {
    Playout p;
    LinearConverter lc;
    SB_REQUIRE(p.configure(&lc, 48000));
    SB_CHECK_EQ(p.quiet_ns(), kQuietNs);
    auto x = tone(240, 0.25f);
    SB_CHECK(p.push(x.data(), 240, kTickNs));  // 5 ms burst -> floor applies
    SB_CHECK_EQ(p.quiet_ns(), kQuietNs);
    auto y = tone(2048, 0.25f);
    SB_CHECK(p.push(y.data(), 2048, 2 * kTickNs));  // one 2048-frame host block: 42.7 ms burst
    SB_CHECK(p.quiet_ns() > 95'000'000 && p.quiet_ns() < 96'000'000);
    p.discontinuity(BreakReason::gap);
    SB_CHECK_EQ(p.quiet_ns(), kQuietNs);
}

SB_TEST(short_isolated_event_is_not_stuck_in_priming) {
    Playout p;
    LinearConverter lc;
    SB_REQUIRE(p.configure(&lc, 48000));
    Out o;
    std::uint64_t now = kTickNs;
    auto in = tone(300, 0.25f);
    SB_CHECK(p.push(in.data(), 300, now));
    SB_CHECK_EQ(p.render(o.l.data(), o.r.data(), true, now), 0u);
    now += 2 * kTickNs;
    SB_CHECK_EQ(p.render(o.l.data(), o.r.data(), false, now), 0u);  // 20 ms quiet: still priming
    now += kTickNs;
    const std::uint32_t got = p.render(o.l.data(), o.r.data(), false, now);  // 30 ms: pad + drain
    SB_CHECK(got >= 299u);
    SB_CHECK_EQ(p.stats().suspected_starvations, 0ull);  // not established playback
    SB_CHECK_EQ(p.stats().tail_pads, 1ull);
}

SB_TEST(new_input_during_tail_drain_keeps_tail_and_reprimes) {
    Playout p;
    LinearConverter lc;
    SB_REQUIRE(p.configure(&lc, 48000));
    Out o;
    std::uint64_t now = kTickNs;
    auto first = tone(2400, 0.25f);
    SB_CHECK(p.push(first.data(), 2400, now));
    p.render(o.l.data(), o.r.data(), true, now);
    for (int i = 0; i < 4; ++i) {
        now += kTickNs;
        p.render(o.l.data(), o.r.data(), false, now);  // streaming -> pad -> draining
    }
    SB_CHECK(p.mode() == PlayMode::draining);
    const std::uint32_t tail = p.buffered();
    SB_CHECK(tail > 0);
    auto second = tone(500, 0.5f);
    SB_CHECK(p.push(second.data(), 500, now));
    SB_CHECK_EQ(p.stats().tail_rejoins, 1ull);
    SB_CHECK(p.mode() == PlayMode::priming);
    SB_CHECK(p.buffered() >= tail + 498);  // tail preserved, fresh audio appended in order
    SB_CHECK_EQ(p.stats().tail_pads, 1ull);
}

SB_TEST(starvation_with_new_input_counts_and_reprimes) {
    Playout p;
    LinearConverter lc;
    SB_REQUIRE(p.configure(&lc, 48000));
    Out o;
    std::uint64_t now = kTickNs;
    auto in = tone(2000, 0.25f);  // the converter's first frame yields no output: prime with margin
    SB_CHECK(p.push(in.data(), 2000, now));
    SB_CHECK_EQ(p.render(o.l.data(), o.r.data(), true, now), kQuantum);
    for (int i = 0; i < 8; ++i) {
        now += kTickNs;
        auto small = tone(100, 0.25f);
        SB_CHECK(p.push(small.data(), 100, now));
        p.render(o.l.data(), o.r.data(), true, now);
    }
    SB_CHECK_EQ(p.stats().starvations, 1ull);
    SB_CHECK(p.mode() == PlayMode::priming);
}

SB_TEST(overrun_and_hard_discontinuity_reset_controller_and_converter) {
    Playout p;
    LinearConverter lc;
    SB_REQUIRE(p.configure(&lc, 48000));
    Out o;
    std::uint64_t now = kTickNs;
    auto in = tone(2400, 0.25f);
    for (int i = 0; i < 400; ++i) {
        now += kTickNs;
        SB_CHECK(p.push(in.data(), 480, now));
        p.render(o.l.data(), o.r.data(), true, now);
    }
    auto big = tone(4096, 0.25f);
    SB_CHECK(p.push(big.data(), 4096, now) == false);  // exceeds the 4800 ceiling
    SB_CHECK_EQ(p.stats().overruns, 1ull);
    SB_CHECK(p.buffered() == 0 && p.controller().correction_ppm() == 0.0);
    SB_CHECK(p.mode() == PlayMode::priming);
}

// ---- M6: dropout fades (docs/06 "Quiet sources, losses and short events") -----------------

namespace {
std::vector<float> dc(std::uint32_t frames, float v) {
    std::vector<float> x(std::size_t{frames} * 2);
    for (std::uint32_t i = 0; i < frames; ++i) {
        x[std::size_t{i} * 2] = v;
        x[std::size_t{i} * 2 + 1] = -v;
    }
    return x;
}
// Streams DC 0.5 through the reference converter until the output is steady.
void stream_dc(Playout& p, std::uint64_t& now, int ticks, Out& o) {
    for (int t = 0; t < ticks; ++t) {
        now += kTickNs;
        auto x = dc(480, 0.5f);
        SB_CHECK(p.push(x.data(), 480, now));
        p.render(o.l.data(), o.r.data(), true, now);
    }
}
}  // namespace

SB_TEST(m6_gap_fades_remaining_audio_out_then_recovery_fades_in) {
    for (BreakReason why : {BreakReason::gap, BreakReason::overrun, BreakReason::stale, BreakReason::timing}) {
        Playout p;
        LinearConverter lc;
        SB_REQUIRE(p.configure(&lc, 48000));
        Out o;
        std::uint64_t now = 0;
        stream_dc(p, now, 20, o);
        SB_REQUIRE(p.mode() == PlayMode::streaming);
        SB_CHECK(std::fabs(o.l[kQuantum - 1] - 0.5f) < 1e-6f);
        p.discontinuity(why);
        now += kTickNs;
        const std::uint32_t got = p.render(o.l.data(), o.r.data(), false, now);
        SB_CHECK_EQ(got, kFadeFrames);
        SB_CHECK(std::fabs(o.l[0] - 0.5f * 47.0f / 48.0f) < 1e-6f);  // starts just below the old level
        SB_CHECK_EQ(o.l[kFadeFrames - 1], 0.0f);                      // ends at exactly zero
        for (std::uint32_t i = 1; i < kFadeFrames; ++i) SB_CHECK(o.l[i] <= o.l[i - 1] && o.r[i] == -o.l[i]);
        for (std::uint32_t i = kFadeFrames; i < kQuantum; ++i) SB_CHECK(o.l[i] == 0.0f && o.r[i] == 0.0f);
        SB_CHECK_EQ(p.stats().fade_outs, 1ull);
        // Recovery: re-prime, then the first audio ramps from zero over 48 frames.
        bool seen = false;
        for (int t = 0; t < 10 && !seen; ++t) {
            now += kTickNs;
            auto x = dc(480, 0.5f);
            SB_CHECK(p.push(x.data(), 480, now));
            if (p.render(o.l.data(), o.r.data(), true, now) == kQuantum) {
                seen = true;
                SB_CHECK_EQ(o.l[0], 0.0f);
                for (std::uint32_t i = 1; i < kFadeFrames; ++i) SB_CHECK(o.l[i] > o.l[i - 1]);
                SB_CHECK(std::fabs(o.l[kFadeFrames] - 0.5f) < 1e-6f);  // full level from frame 48 on
            }
        }
        SB_CHECK(seen);
        SB_CHECK_EQ(p.stats().fade_ins, 1ull);
    }
}

SB_TEST(m6_route_change_suppression_and_stop_cut_immediately_and_keep_the_next_attack) {
    for (BreakReason why : {BreakReason::route_change, BreakReason::suppressed, BreakReason::stop}) {
        Playout p;
        LinearConverter lc;
        SB_REQUIRE(p.configure(&lc, 48000));
        Out o;
        std::uint64_t now = 0;
        stream_dc(p, now, 20, o);
        p.discontinuity(why);
        now += kTickNs;
        SB_CHECK_EQ(p.render(o.l.data(), o.r.data(), false, now), 0u);  // no old material at all
        stream_dc(p, now, 10, o);
        SB_CHECK(std::fabs(o.l[0] - 0.5f) < 1e-6f);  // the next source starts at full level
        SB_CHECK_EQ(p.stats().fade_outs + p.stats().fade_ins, 0ull);
    }
}

SB_TEST(m6_starvation_fades_the_partial_span_and_recovery_fades_in) {
    Playout p;
    LinearConverter lc;
    SB_REQUIRE(p.configure(&lc, 48000));
    Out o;
    std::uint64_t now = 0;
    stream_dc(p, now, 20, o);
    // Input keeps arriving but too little of it: the FIFO runs out mid-block.
    std::uint32_t got = kQuantum;
    for (int t = 0; t < 20 && got == kQuantum; ++t) {
        now += kTickNs;
        auto x = dc(100, 0.5f);
        SB_CHECK(p.push(x.data(), 100, now));
        got = p.render(o.l.data(), o.r.data(), true, now);
    }
    SB_REQUIRE(got > kFadeFrames && got < kQuantum);
    SB_CHECK_EQ(p.stats().starvations, 1ull);
    SB_CHECK_EQ(o.l[got - 1], 0.0f);
    SB_CHECK(std::fabs(o.l[got - kFadeFrames - 1] - 0.5f) < 1e-6f);  // untouched before the fade
    for (std::uint32_t i = got - kFadeFrames + 1; i < got; ++i) SB_CHECK(o.l[i] < o.l[i - 1]);
    SB_CHECK_EQ(p.stats().fade_outs, 1ull);
    stream_dc(p, now, 10, o);
    SB_CHECK_EQ(p.stats().fade_ins, 1ull);
}

SB_TEST(m6_raw_transport_path_is_never_faded) {
    Playout p;
    SB_REQUIRE(p.configure(nullptr, 48000));
    Out o;
    std::uint64_t now = 0;
    for (int t = 0; t < 10; ++t) {
        now += kTickNs;
        auto x = dc(480, 0.5f);
        SB_CHECK(p.push(x.data(), 480, now));
        p.render(o.l.data(), o.r.data(), true, now);
    }
    p.discontinuity(BreakReason::gap);
    now += kTickNs;
    SB_CHECK_EQ(p.render(o.l.data(), o.r.data(), false, now), 0u);
    for (int t = 0; t < 10; ++t) {
        now += kTickNs;
        auto x = dc(480, 0.5f);
        SB_CHECK(p.push(x.data(), 480, now));
        if (p.render(o.l.data(), o.r.data(), true, now) == kQuantum) SB_CHECK_EQ(o.l[0], 0.5f);
    }
    SB_CHECK_EQ(p.stats().fade_outs + p.stats().fade_ins, 0ull);
}

// ---- Run transition (docs/03 "Run transition race": clear old conversion history) ----------

namespace {
struct CountingConverter final : Converter {
    LinearConverter inner;
    int resets = 0;
    void reset() noexcept override {
        ++resets;
        inner.reset();
    }
    bool process(const float* in, std::uint32_t in_frames, float* out, std::uint32_t out_cap, double ratio,
                 std::uint32_t& used, std::uint32_t& made) noexcept override {
        return inner.process(in, in_frames, out, out_cap, ratio, used, made);
    }
    [[nodiscard]] const char* name() const noexcept override { return "counting"; }
};
}  // namespace

SB_TEST(run_splice_clears_converter_history_and_keeps_queued_audio) {
    // Reproducer: before the fix an eligible->eligible run change (e.g. a same-value restore on the
    // sender) spliced new-run input onto the old run's converter history with no reset.
    Playout p;
    CountingConverter cc;
    SB_REQUIRE(p.configure(&cc, 48000));
    Out o;
    std::uint64_t now = kTickNs;
    stream_dc(p, now, 50, o);
    SB_REQUIRE(p.mode() == PlayMode::streaming);
    const std::uint32_t buffered = p.buffered();
    const int resets = cc.resets;
    const std::uint64_t breaks = p.stats().breaks, primes = p.stats().primes;
    const double ppm = p.controller().correction_ppm();

    p.run_splice();
    SB_CHECK_EQ(cc.resets, resets + 1);           // history cleared
    SB_CHECK_EQ(p.buffered(), buffered);          // queued audio kept (no jump, no re-prime)
    SB_CHECK(p.mode() == PlayMode::streaming);
    SB_CHECK_EQ(p.stats().breaks, breaks);        // not a discontinuity
    SB_CHECK_EQ(p.stats().fade_outs, 0ull);
    SB_CHECK(p.controller().correction_ppm() == ppm);
    SB_CHECK_EQ(p.stats().run_splices, 1ull);

    stream_dc(p, now, 20, o);  // the new run continues without re-priming
    SB_CHECK(p.mode() == PlayMode::streaming);
    SB_CHECK_EQ(p.stats().primes, primes);
}

SB_TEST(run_splice_on_the_raw_path_only_counts) {
    Playout p;
    SB_REQUIRE(p.configure(nullptr, 48000));
    auto x = dc(960, 0.5f);
    SB_CHECK(p.push(x.data(), 960, kTickNs));
    p.run_splice();
    SB_CHECK_EQ(p.buffered(), 960u);
    SB_CHECK_EQ(p.stats().run_splices, 1ull);
}
