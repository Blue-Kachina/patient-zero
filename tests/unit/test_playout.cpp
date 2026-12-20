// SPDX-License-Identifier: MIT
// M3a playout and output grid (docs/06) on a fake nanosecond clock.
#include <vector>

#include "sb/playout.hpp"
#include "sb/signals.hpp"
#include "sbtest.hpp"

using namespace sb;
using namespace sb::rx;

namespace {
struct Feeder {
    std::uint64_t frame = 0;
    std::vector<float> buf;
    // Pushes n counter frames.
    bool push(Playout& p, std::uint32_t n, std::uint64_t now) {
        buf.resize(std::size_t{n} * 2);
        for (std::uint32_t i = 0; i < n; ++i) signals::counter_frame(frame + i, buf[2 * i], buf[2 * i + 1]);
        frame += n;
        return p.push(buf.data(), n, now);
    }
};
struct Out {
    float l[kQuantum], r[kQuantum];
};
}  // namespace

SB_TEST(fifo_wraps_and_deinterleaves_exactly) {
    StereoFifo f;
    std::vector<float> in(2 * 5000);
    for (std::size_t i = 0; i < 5000; ++i) { in[2 * i] = static_cast<float>(i); in[2 * i + 1] = -static_cast<float>(i); }
    float l[5000], r[5000];
    std::uint32_t next = 0;
    for (int round = 0; round < 7; ++round) {  // 7 x 5000 > 4 x 8192: forces wraps
        SB_CHECK(f.push(in.data(), 5000));
        SB_CHECK(!f.push(in.data(), 5000));  // all or nothing: 10000 > 8192
        SB_CHECK_EQ(f.size(), 5000u);
        SB_CHECK_EQ(f.pop_planar(l, r, 5000), 5000u);
        for (std::uint32_t i = 0; i < 5000; ++i) {
            if (l[i] != static_cast<float>(i) || r[i] != -static_cast<float>(i)) { SB_CHECK(false); break; }
        }
        next += 5000;
    }
    SB_CHECK_EQ(f.pop_planar(l, r, 10), 0u);
}

SB_TEST(primes_to_target_then_streams_exact_counter_sequence) {
    Playout p;
    Feeder fd;
    Out o;
    std::uint64_t now = 1'000'000'000, expect = 0;
    std::uint32_t silent_before = 0;
    bool started = false;
    for (int tick = 0; tick < 2000; ++tick) {
        // 128-frame callbacks at 48 kHz: 3.75 per 10 ms tick -> alternate 4,4,4,3 = 15 per 40 ms.
        const std::uint32_t callbacks = (tick % 4 == 3) ? 3 : 4;
        for (std::uint32_t c = 0; c < callbacks; ++c) SB_CHECK(fd.push(p, 128, now));
        now += kTickNs;
        const std::uint32_t got = p.render(o.l, o.r, true, now);
        if (!started) {
            if (got == 0) { ++silent_before; continue; }
            started = true;
        }
        SB_CHECK_EQ(got, kQuantum);
        for (std::uint32_t i = 0; i < got; ++i, ++expect) {
            float el, er;
            signals::counter_frame(expect, el, er);
            if (o.l[i] != el || o.r[i] != er) { SB_CHECK_MSG(false, "frame " + std::to_string(expect)); i = got; }
        }
    }
    // Priming waits for B = 1920 frames: input 512+512+512+384 reaches it on the 4th tick,
    // so exactly 3 silent blocks precede audio.
    SB_CHECK_EQ(silent_before, 3u);
    SB_CHECK(p.mode() == PlayMode::streaming);
    // B is the fill just before consumption; after popping Q it sits near B - Q = 1440,
    // varying by one 128-frame callback with the 4/4/4/3 arrival pattern.
    SB_CHECK_MSG(p.buffered() >= kTargetFill - kQuantum - 128 && p.buffered() <= kTargetFill - kQuantum + 128,
                 std::to_string(p.buffered()));
    SB_CHECK_EQ(p.stats().starvations, 0ull);
    SB_CHECK_EQ(p.stats().overruns, 0ull);
}

SB_TEST(quiet_end_drains_below_target_and_pads_with_zero) {
    Playout p;
    Feeder fd;
    Out o;
    std::uint64_t now = 1'000'000'000;
    SB_CHECK(fd.push(p, 2000, now));
    now += kTickNs;
    SB_CHECK_EQ(p.render(o.l, o.r, true, now), kQuantum);  // 2000 >= 1920: streaming
    std::uint32_t total = kQuantum;
    for (int i = 0; i < 6; ++i) {
        now += kTickNs;
        total += p.render(o.l, o.r, false, now);
    }
    SB_CHECK_EQ(total, 2000u);  // every input frame played, nothing invented
    SB_CHECK(o.l[0] == 0.0f && o.r[kQuantum - 1] == 0.0f);
    SB_CHECK_EQ(p.stats().quiet_drains, 1ull);
    SB_CHECK_EQ(p.stats().starvations, 0ull);
    SB_CHECK(p.mode() == PlayMode::priming);
}

SB_TEST(short_isolated_event_below_target_plays_after_25ms_quiet) {
    Playout p;
    Feeder fd;
    Out o;
    std::uint64_t now = 1'000'000'000;
    SB_CHECK(fd.push(p, 300, now));  // a short note, far below B
    now += kTickNs;
    SB_CHECK_EQ(p.render(o.l, o.r, true, now), 0u);
    now += kTickNs;
    SB_CHECK_EQ(p.render(o.l, o.r, false, now), 0u);  // 20 ms quiet: still waiting
    now += kTickNs;
    SB_CHECK_EQ(p.render(o.l, o.r, false, now), 300u);  // 30 ms quiet: drained, not lost
    SB_CHECK(o.l[1] == 1.0f && o.r[1] == -1.0f && o.l[300] == 0.0f);
    SB_CHECK(p.mode() == PlayMode::priming);
}

SB_TEST(starvation_with_input_is_counted_and_reprimes) {
    Playout p;
    Feeder fd;
    Out o;
    std::uint64_t now = 1'000'000'000;
    SB_CHECK(fd.push(p, 1920, now));
    now += kTickNs;
    SB_CHECK_EQ(p.render(o.l, o.r, true, now), kQuantum);
    // Input slows to 100 frames per tick: queue empties while records keep arriving.
    std::uint32_t partial = 0;
    for (int i = 0; i < 6; ++i) {
        SB_CHECK(fd.push(p, 100, now));
        now += kTickNs;
        const std::uint32_t got = p.render(o.l, o.r, true, now);
        if (got > 0 && got < kQuantum) ++partial;
    }
    SB_CHECK_EQ(p.stats().starvations, 1ull);
    SB_CHECK_EQ(partial, 1u);
    SB_CHECK(p.mode() == PlayMode::priming);
}

SB_TEST(ceiling_overrun_drops_history_and_reprimes) {
    Playout p;
    Feeder fd;
    Out o;
    const std::uint64_t now = 1'000'000'000;
    SB_CHECK(fd.push(p, 4800, now));  // exactly at the ceiling is allowed
    SB_CHECK(!fd.push(p, 1, now));     // one more frame is an overrun
    SB_CHECK_EQ(p.buffered(), 0u);
    SB_CHECK_EQ(p.stats().overruns, 1ull);
    SB_CHECK_EQ(p.render(o.l, o.r, true, now + kTickNs), 0u);
}

SB_TEST(discontinuity_discards_old_span_never_replays) {
    Playout p;
    Feeder fd;
    Out o;
    std::uint64_t now = 1'000'000'000;
    SB_CHECK(fd.push(p, 2400, now));
    now += kTickNs;
    SB_CHECK_EQ(p.render(o.l, o.r, true, now), kQuantum);
    p.discontinuity(BreakReason::route_change);
    SB_CHECK_EQ(p.buffered(), 0u);
    now += kTickNs;
    SB_CHECK_EQ(p.render(o.l, o.r, false, now), 0u);
    fd.frame = 1'000'000;  // new span elsewhere
    SB_CHECK(fd.push(p, 1920, now));
    now += kTickNs;
    SB_CHECK_EQ(p.render(o.l, o.r, true, now), kQuantum);
    SB_CHECK(o.l[0] == static_cast<float>(1'000'000 & 0xFFFFFF));  // first frame of the new span
}

SB_TEST(grid_stamps_are_exact_and_due_one_tick_after_stamp) {
    OutputGrid g;
    g.anchor(5'000'000'123);
    SB_CHECK_EQ(g.stamp_ns(), 5'000'000'123ull);
    SB_CHECK_EQ(g.due_ns(), 5'010'000'123ull);
    SB_CHECK_EQ(g.deadlines_passed(5'010'000'122), 0ull);
    SB_CHECK_EQ(g.deadlines_passed(5'010'000'123), 1ull);
    SB_CHECK_EQ(g.deadlines_passed(5'019'999'999), 1ull);  // late by < T: keep the grid
    SB_CHECK_EQ(g.deadlines_passed(5'030'000'123), 3ull);  // two whole deadlines missed
    for (int k = 0; k < 1000; ++k) {
        SB_CHECK_EQ(g.stamp_ns(), 5'000'000'123ull + static_cast<std::uint64_t>(k) * kTickNs);
        g.advance();
    }
}

SB_TEST(grid_rapid_reactivation_never_repeats_a_timestamp) {
    OutputGrid g;
    g.anchor(1'000'000'000);
    g.advance();
    g.advance();  // last stamp = t0 + T
    const std::uint64_t last = g.last_stamp_ns();
    g.disarm();
    g.anchor(last + 3'000'000);  // reactivated 3 ms later
    SB_CHECK_EQ(g.stamp_ns(), last + kTickNs);
    g.disarm();
    OutputGrid h;
    h.anchor(1'000'000'000);
    h.advance();
    h.disarm();
    h.anchor(9'000'000'000);  // long pause: anchor at now
    SB_CHECK_EQ(h.stamp_ns(), 9'000'000'000ull);
}

// Decision R5: the OBS mix may run at 44.1 or 48 kHz stereo; the receiver still submits 48 kHz.
SB_TEST(host_mix_rate_gate) {
    SB_CHECK(rx::host_mix_supported(48000, 2));
    SB_CHECK(rx::host_mix_supported(44100, 2));
    SB_CHECK(!rx::host_mix_supported(96000, 2));
    SB_CHECK(!rx::host_mix_supported(32000, 2));
    SB_CHECK(!rx::host_mix_supported(0, 2));
    SB_CHECK(!rx::host_mix_supported(48000, 1));
    SB_CHECK(!rx::host_mix_supported(44100, 6));
}
