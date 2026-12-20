// SPDX-License-Identifier: MIT
// Reader policy on a deterministic fake clock (docs/03 "Reader lifetime", "Run transition
// race", "Gap versus corruption"; docs/08 M2 "deterministic fake clocks in unit tests").
#include "sb/receiver_policy.hpp"
#include "sb/signals.hpp"
#include "sbtest.hpp"

using namespace sb;
using namespace sb::rx;

namespace {
constexpr std::uint64_t kFreq = 10'000'000;
const std::uint64_t kRunA = wire::make_run_word(11, wire::RunMode::eligible);
const std::uint64_t kRunB = wire::make_run_word(12, wire::RunMode::eligible);

wire::RecordHeader rec(std::uint64_t run, std::uint64_t first, std::uint32_t frames, std::uint64_t qpc) {
    wire::RecordHeader h{};
    h.run = run;
    h.first_frame = first;
    h.frames = frames;
    h.qpc = qpc;
    return h;
}
}  // namespace

SB_TEST(contiguous_records_accepted_with_nonzero_initial_index) {
    FakeClock c(kFreq, 1'000'000'000);
    RecordFilter f(kFreq, c.now());
    c.advance_ms(1);
    SB_CHECK(f.classify(rec(kRunA, 5000, 128, c.now()), kRunA, c.now()) == Verdict::accept);
    SB_CHECK(f.classify(rec(kRunA, 5128, 128, c.now()), kRunA, c.now()) == Verdict::accept);
    SB_CHECK_EQ(f.next_expected_frame(), 5256ull);
    SB_CHECK_EQ(f.stats().accepted_frames, 256ull);
    SB_CHECK_EQ(f.stats().gaps, 0ull);
}

SB_TEST(forward_break_is_gap_and_first_post_gap_record_is_kept) {
    FakeClock c(kFreq, 1'000'000'000);
    RecordFilter f(kFreq, c.now());
    c.advance_ms(1);
    SB_CHECK(f.classify(rec(kRunA, 0, 128, c.now()), kRunA, c.now()) == Verdict::accept);
    SB_CHECK(f.classify(rec(kRunA, 384, 128, c.now()), kRunA, c.now()) == Verdict::accept_after_gap);
    SB_CHECK_EQ(f.stats().gaps, 1ull);
    SB_CHECK_EQ(f.stats().gap_frames, 256ull);
    SB_CHECK_EQ(f.stats().accepted_records, 2ull);
}

SB_TEST(reversed_or_repeated_index_in_one_run_is_fault) {
    FakeClock c(kFreq, 1'000'000'000);
    RecordFilter f(kFreq, c.now());
    c.advance_ms(1);
    SB_CHECK(f.classify(rec(kRunA, 1000, 128, c.now()), kRunA, c.now()) == Verdict::accept);
    SB_CHECK(f.classify(rec(kRunA, 1000, 128, c.now()), kRunA, c.now()) == Verdict::fault);  // repeat
    RecordFilter g(kFreq, 0);
    SB_CHECK(g.classify(rec(kRunA, 1000, 128, c.now()), kRunA, c.now()) == Verdict::accept);
    SB_CHECK(g.classify(rec(kRunA, 1100, 128, c.now()), kRunA, c.now()) == Verdict::fault);  // overlap
}

SB_TEST(stale_record_skipped_then_gap_reported) {
    FakeClock c(kFreq, 1'000'000'000);
    RecordFilter f(kFreq, c.now());
    c.advance_ms(1);
    SB_CHECK(f.classify(rec(kRunA, 0, 128, c.now()), kRunA, c.now()) == Verdict::accept);
    const std::uint64_t stamp = c.now();
    c.advance_ms(101);  // older than 100 ms when read
    SB_CHECK(f.classify(rec(kRunA, 128, 128, stamp), kRunA, c.now()) == Verdict::skip_stale);
    SB_CHECK(f.classify(rec(kRunA, 256, 128, c.now()), kRunA, c.now()) == Verdict::accept_after_gap);
    SB_CHECK_EQ(f.stats().stale_frames, 128ull);
    SB_CHECK_EQ(f.stats().gap_frames, 128ull);
    // Exactly 100 ms is still fresh.
    const std::uint64_t s2 = c.now();
    c.advance_ms(100);
    SB_CHECK(f.classify(rec(kRunA, 384, 128, s2), kRunA, c.now()) == Verdict::accept);
}

SB_TEST(backlog_before_attach_cutoff_is_skipped_not_replayed) {
    FakeClock c(kFreq, 1'000'000'000);
    const std::uint64_t before = c.now();
    c.advance_ms(5);
    RecordFilter f(kFreq, c.now());  // attachment cutoff
    SB_CHECK(f.classify(rec(kRunA, 0, 128, before), kRunA, c.now()) == Verdict::skip_pre_attach);
    SB_CHECK(!f.has_position());
    c.advance_ms(1);
    SB_CHECK(f.classify(rec(kRunA, 128, 128, c.now()), kRunA, c.now()) == Verdict::accept);
    SB_CHECK_EQ(f.stats().pre_attach_records, 1ull);
    SB_CHECK_EQ(f.stats().gaps, 0ull);
}

SB_TEST(future_stamp_beyond_skew_is_fault_within_skew_is_fresh) {
    FakeClock c(kFreq, 1'000'000'000);
    RecordFilter f(kFreq, 0);
    SB_CHECK(f.classify(rec(kRunA, 0, 1, c.now() + ms_to_ticks(kFutureSkewMs, kFreq)), kRunA, c.now()) ==
             Verdict::accept);
    SB_CHECK(f.classify(rec(kRunA, 1, 1, c.now() + ms_to_ticks(kFutureSkewMs, kFreq) + 1), kRunA, c.now()) ==
             Verdict::fault);
}

SB_TEST(run_transition_keeps_current_run_discards_old_and_resets_continuity) {
    FakeClock c(kFreq, 1'000'000'000);
    RecordFilter f(kFreq, 0);
    SB_CHECK(f.classify(rec(kRunA, 0, 128, c.now()), kRunA, c.now()) == Verdict::accept);
    // Header moved to run B while run-A records remain queued: mixed queue is legal.
    SB_CHECK(f.classify(rec(kRunA, 128, 128, c.now()), kRunB, c.now()) == Verdict::skip_old_run);
    // Run B may restart its index anywhere; no gap/fault against run A's position.
    SB_CHECK(f.classify(rec(kRunB, 0, 128, c.now()), kRunB, c.now()) == Verdict::accept);
    SB_CHECK(f.classify(rec(kRunB, 128, 128, c.now()), kRunB, c.now()) == Verdict::accept);
    SB_CHECK_EQ(f.stats().run_changes, 1ull);
    SB_CHECK_EQ(f.stats().old_run_records, 1ull);
    SB_CHECK_EQ(f.stats().gaps, 0ull);
}

SB_TEST(suppressed_header_mode_discards_records) {
    FakeClock c(kFreq, 1'000'000'000);
    RecordFilter f(kFreq, 0);
    const std::uint64_t bypass = wire::make_run_word(11, wire::RunMode::bypass);
    SB_CHECK(f.classify(rec(kRunA, 0, 128, c.now()), bypass, c.now()) == Verdict::skip_suppressed);
    SB_CHECK_EQ(f.stats().suppressed_records, 1ull);
    SB_CHECK(!f.has_position());
}

SB_TEST(invalid_run_words_are_faults) {
    FakeClock c(kFreq, 1'000'000'000);
    RecordFilter f(kFreq, 0);
    const std::uint64_t bad_mode = (std::uint64_t{9} << 56) | 11;
    SB_CHECK(f.classify(rec(bad_mode, 0, 1, c.now()), kRunA, c.now()) == Verdict::fault);
    SB_CHECK(f.classify(rec(kRunA, 0, 1, c.now()), bad_mode, c.now()) == Verdict::fault);
    // A record must carry an eligible run.
    const std::uint64_t waiting = wire::make_run_word(11, wire::RunMode::waiting);
    SB_CHECK(f.classify(rec(waiting, 0, 1, c.now()), waiting, c.now()) == Verdict::fault);
}

SB_TEST(heartbeat_expiry_and_future_detection_on_fake_clock) {
    FakeClock c(kFreq, 5'000'000'000);
    const std::uint64_t hb = c.now();
    c.advance_ms(750);
    SB_CHECK(check_heartbeat(hb, c.now(), kFreq) == Liveness::alive);
    c.advance_ticks(1);
    SB_CHECK(check_heartbeat(hb, c.now(), kFreq) == Liveness::expired);
    // Heartbeat written between our two samples: small future skew tolerated.
    SB_CHECK(check_heartbeat(c.now() + ms_to_ticks(1, kFreq), c.now(), kFreq) == Liveness::alive);
    SB_CHECK(check_heartbeat(c.now() + ms_to_ticks(kFutureSkewMs + 1, kFreq), c.now(), kFreq) == Liveness::future);
}

SB_TEST(retry_clock_schedules_waiting_and_fault_backoff) {
    FakeClock c(kFreq, 0);
    RetryClock r(kFreq);
    SB_CHECK(r.due(c.now()));
    r.schedule(c.now(), kWaitingRetryMs);
    c.advance_ms(249);
    SB_CHECK(!r.due(c.now()));
    c.advance_ms(1);
    SB_CHECK(r.due(c.now()));
    r.schedule(c.now(), kFaultRetryMs);
    c.advance_ms(999);
    SB_CHECK(!r.due(c.now()));
    c.advance_ms(1);
    SB_CHECK(r.due(c.now()));
}

SB_TEST(signals_counter_is_exact_24_bit_with_opposite_right_sign) {
    float l = 0, r = 0;
    signals::counter_frame(0, l, r);
    SB_CHECK(l == 0.0f && r == 0.0f);
    signals::counter_frame(0xFFFFFF, l, r);
    SB_CHECK(l == 16777215.0f && r == -16777215.0f);
    signals::counter_frame(0x1000000, l, r);  // wraps to 0
    SB_CHECK(l == 0.0f);
    signals::counter_frame(0x1234567, l, r);
    SB_CHECK(l == static_cast<float>(0x234567));
    // Every 24-bit value is exactly representable in binary32.
    for (std::uint64_t n = 0xFFFF00; n <= 0xFFFFFF; ++n) {
        signals::counter_frame(n, l, r);
        SB_CHECK(static_cast<std::uint64_t>(l) == n && -r == l);
    }
}

SB_TEST(signals_stereo_id_peak_and_periodicity) {
    float l = 0, r = 0, l2 = 0, r2 = 0, peak_l = 0, peak_r = 0;
    for (std::uint64_t n = 0; n < 48000; ++n) {
        signals::stereo_id_frame(n, 48000, l, r);
        peak_l = l > peak_l ? l : peak_l;
        peak_r = r > peak_r ? r : peak_r;
        signals::stereo_id_frame(n + 48000 * 7, 48000, l2, r2);
        if (n % 997 == 0) SB_CHECK(l == l2 && r == r2);
    }
    SB_CHECK(peak_l <= 0.1f && peak_l > 0.0999f);  // -20 dBFS peak
    SB_CHECK(peak_r <= 0.1f && peak_r > 0.0999f);
}

SB_TEST(signals_bursts_match_audio_check_envelope) {
    float l = 0, r = 0;
    signals::bursts_frame(0, 48000, l, r);
    SB_CHECK(l == 0.0f && r == 0.0f);                // lead
    signals::bursts_frame(11999, 48000, l, r);
    SB_CHECK(l == 0.0f && r == 0.0f);
    float peak = 0;
    for (std::uint64_t n = 12000; n < 36000; ++n) {
        signals::bursts_frame(n, 48000, l, r);
        peak = l > peak ? l : peak;
    }
    SB_CHECK(peak <= 0.1f && peak > 0.0999f);        // -20 dBFS peak
    signals::bursts_frame(36000, 48000, l, r);
    SB_CHECK(l == 0.0f && r == 0.0f);                // rest
    signals::bursts_frame(48000 + 20000, 48000, l, r);
    float l2 = 0, r2 = 0;
    signals::bursts_frame(20000, 48000, l2, r2);
    SB_CHECK(l == l2 && r == r2);                    // repeats every second
}
