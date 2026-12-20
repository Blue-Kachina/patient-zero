// SPDX-License-Identifier: MIT
// M8 (docs/12): TransportReader word/age/regression rules and the TransportFollow table.
#include "sb/transport_follow.hpp"

#include "sbtest.hpp"

using namespace sb;
using namespace sb::follow;

namespace {

constexpr std::uint64_t kMs = 1'000'000;  // ns
constexpr std::uint64_t kFreq = 10'000'000;

TransportSnapshot playing(std::uint64_t count = 1) { return {Transport::playing, count, 1}; }
TransportSnapshot stopped(std::uint64_t count = 2) { return {Transport::stopped, count, 1}; }
TransportSnapshot unknown() { return {}; }

struct Rig {
    TransportFollow f;
    std::uint64_t now = 1'000 * kMs;
    Decision step(TransportSnapshot s, std::uint64_t dt_ms = 16, Control c = Control::one) {
        now += dt_ms * kMs;
        return f.tick({now, c, s});
    }
    // Runs `ms` of ticks with the same snapshot; returns the first action seen.
    Decision run(TransportSnapshot s, std::uint64_t ms, Control c = Control::one) {
        for (std::uint64_t t = 0; t < ms; t += 16) {
            const Decision d = step(s, 16, c);
            if (d.action != Action::none) return d;
        }
        return {};
    }
};

wire::TransportWord cls(std::uint64_t w) { return wire::classify_transport_word(w); }

}  // namespace

// ---- word and reader --------------------------------------------------------------------

SB_TEST(transport_word_layout) {
    SB_CHECK_EQ(wire::make_transport_word(true, true, 3), (3ull << 8) | 3ull);
    SB_CHECK_EQ(wire::make_transport_word(true, false, 4), (4ull << 8) | 1ull);
    SB_CHECK_EQ(wire::make_transport_word(false, true, 5), 5ull << 8);  // playing needs known
    SB_CHECK(cls(0) == wire::TransportWord::unknown);
    SB_CHECK(cls(1) == wire::TransportWord::stopped);
    SB_CHECK(cls(3) == wire::TransportWord::playing);
    SB_CHECK(cls(2) == wire::TransportWord::malformed);           // playing without known
    SB_CHECK(cls(1 | (1u << 2)) == wire::TransportWord::malformed);  // bit 2
    SB_CHECK(cls(1 | (1u << 7)) == wire::TransportWord::malformed);  // bit 7
    SB_CHECK_EQ(wire::transport_count_of(wire::make_transport_word(true, false, wire::kTransportCountMask)),
                wire::kTransportCountMask);
    SB_CHECK_EQ(wire::off::transport % 8, std::size_t{0});
    SB_CHECK_EQ(wire::off::transport_qpc % 8, std::size_t{0});
}

namespace {
TransportReader::Input live(std::uint64_t word, std::uint64_t qpc, std::uint64_t now) {
    TransportReader::Input in;
    in.attached = true;
    in.minor = 1;
    in.run_word = wire::make_run_word(5, wire::RunMode::eligible);
    in.word = word;
    in.qpc = qpc;
    in.now_qpc = now;
    in.qpc_freq = kFreq;
    return in;
}
}  // namespace

SB_TEST(reader_states_and_age) {
    TransportReader r;
    const std::uint64_t now = 50'000'000;
    auto s = r.update(live(wire::make_transport_word(true, true, 1), now - 10'000, now));  // 1 ms old
    SB_CHECK(s.state == Transport::playing);
    SB_CHECK_EQ(s.count, 1ull);
    SB_CHECK_EQ(s.age_ms, 1u);
    s = r.update(live(wire::make_transport_word(true, false, 2), now - 2'500'000, now));  // 250 ms: still fresh
    SB_CHECK(s.state == Transport::stopped);
    s = r.update(live(wire::make_transport_word(true, false, 2), now - 2'510'000, now));  // 251 ms: stale
    SB_CHECK(s.state == Transport::unknown);
    SB_CHECK_EQ(s.age_ms, 251u);
    s = r.update(live(wire::make_transport_word(true, false, 2), 0, now));  // never refreshed
    SB_CHECK(s.state == Transport::unknown);
    SB_CHECK_EQ(r.malformed(), 0ull);
}

SB_TEST(reader_unknown_cases_never_malformed) {
    TransportReader r;
    const std::uint64_t now = 50'000'000;
    auto in = live(wire::make_transport_word(true, true, 1), now, now);
    in.attached = false;
    SB_CHECK(r.update(in).state == Transport::unknown);
    in = live(wire::make_transport_word(true, true, 1), now, now);
    in.minor = 0;  // 1.0 writer: reserved bytes ignored
    SB_CHECK(r.update(in).state == Transport::unknown);
    for (auto mode : {wire::RunMode::waiting, wire::RunMode::bypass, wire::RunMode::prefetch, wire::RunMode::offline}) {
        in = live(wire::make_transport_word(true, true, 1), now, now);
        in.run_word = wire::make_run_word(5, mode);  // offline export must never start a take
        SB_CHECK(r.update(in).state == Transport::unknown);
    }
    SB_CHECK(r.update(live(wire::make_transport_word(false, false, 1), now, now)).state == Transport::unknown);
    SB_CHECK_EQ(r.malformed(), 0ull);
}

SB_TEST(reader_malformed_reads_unknown_and_counts) {
    TransportReader r;
    const std::uint64_t now = 50'000'000;
    SB_CHECK(r.update(live(2, now, now)).state == Transport::unknown);              // playing w/o known
    SB_CHECK(r.update(live((1ull << 8) | 0x11, now, now)).state == Transport::unknown);  // bit 4
    SB_CHECK_EQ(r.malformed(), 2ull);
    SB_CHECK(r.update(live(wire::make_transport_word(true, true, 7), now, now)).state == Transport::playing);
    SB_CHECK(r.update(live(wire::make_transport_word(true, false, 6), now, now)).state == Transport::unknown);  // backwards
    SB_CHECK_EQ(r.malformed(), 3ull);
    // 21 ms in the future: beyond the 20 ms skew allowance.
    SB_CHECK(r.update(live(wire::make_transport_word(true, false, 8), now + 210'000, now)).state == Transport::unknown);
    SB_CHECK_EQ(r.malformed(), 4ull);
    // Small future skew is accepted with age 0.
    auto s = r.update(live(wire::make_transport_word(true, false, 8), now + 100'000, now));
    SB_CHECK(s.state == Transport::stopped);
    SB_CHECK_EQ(s.age_ms, 0u);
    // A new attachment (generation) may restart the count.
    r.reset();
    SB_CHECK(r.update(live(wire::make_transport_word(true, true, 1), now, now)).state == Transport::playing);
}

// ---- state machine table (docs/12) ----------------------------------------------------------

SB_TEST(play_starts_and_stop_hold_stops_owned) {
    Rig r;
    SB_CHECK(r.step(stopped()).action == Action::none);
    Decision d = r.step(playing());
    SB_CHECK(d.action == Action::start);
    SB_CHECK(d.reason == Reason::started_playing);
    SB_CHECK(r.f.start_pending());
    SB_CHECK(r.step(playing()).action == Action::none);  // no duplicate request while pending
    r.f.on_recording_started();
    SB_CHECK(r.f.owned());
    SB_CHECK(r.run(playing(), 5000).action == Action::none);
    // Stopped: nothing before 1.5 s, stop after.
    const std::uint64_t t0 = r.now;
    SB_CHECK(r.run(stopped(), 1400).action == Action::none);
    d = r.run(stopped(), 400);
    SB_CHECK(d.action == Action::stop);
    SB_CHECK(d.reason == Reason::stopped_hold);
    SB_CHECK(r.now - t0 >= 1500 * kMs);
    SB_CHECK(r.f.stop_pending());
    SB_CHECK(r.run(stopped(), 500).action == Action::none);  // no duplicate stop
    r.f.on_recording_stopped();
    SB_CHECK(!r.f.recording());
    SB_CHECK(!r.f.blocked());  // our own stop never blocks
    SB_CHECK(r.step(playing()).action == Action::start);  // next take
}

SB_TEST(m9_hold_views_for_the_panel) {
    Rig r;
    SB_CHECK_EQ(r.f.stop_hold_left_ns(r.now), std::uint64_t{0});
    SB_CHECK(r.step(playing()).action == Action::start);
    r.f.on_recording_started();
    SB_CHECK(r.run(playing(), 200).action == Action::none);
    SB_CHECK_EQ(r.f.stop_hold_left_ns(r.now), std::uint64_t{0});  // playing: no hold
    SB_CHECK(r.step(stopped()).action == Action::none);
    const std::uint64_t left0 = r.f.stop_hold_left_ns(r.now);
    SB_CHECK(left0 > 0 && left0 <= 1500 * kMs);
    SB_CHECK(r.run(stopped(), 500).action == Action::none);
    const std::uint64_t left1 = r.f.stop_hold_left_ns(r.now);
    SB_CHECK(left1 < left0 && left1 > 0);
    SB_CHECK_EQ(r.f.stop_hold_left_ns(r.now + 10'000 * kMs), std::uint64_t{0});  // never underflows
    SB_CHECK(!r.f.in_unknown_hold());
    SB_CHECK(r.step(unknown()).action == Action::none);
    SB_CHECK(r.f.in_unknown_hold());
    SB_CHECK_EQ(r.f.stop_hold_left_ns(r.now), std::uint64_t{0});  // unknown cancels the stop hold
}

SB_TEST(play_during_hold_cancels_it) {
    Rig r;
    SB_CHECK(r.step(playing()).action == Action::start);
    r.f.on_recording_started();
    SB_CHECK(r.run(stopped(), 1200).action == Action::none);
    SB_CHECK(r.step(playing(3)).action == Action::none);
    SB_CHECK(r.run(stopped(4), 1200).action == Action::none);  // hold restarted from zero
    SB_CHECK(r.run(stopped(4), 400).action == Action::stop);
}

SB_TEST(manual_recording_is_never_stopped) {
    Rig r;
    r.f.on_recording_started();  // the user pressed Start Recording
    SB_CHECK(!r.f.owned());
    SB_CHECK(r.run(playing(), 1000).action == Action::none);
    SB_CHECK(r.run(stopped(), 120000).action == Action::none);
    SB_CHECK(r.run(unknown(), 120000).action == Action::none);
    SB_CHECK(r.f.recording());
}

SB_TEST(stopped_not_recording_does_nothing) {
    Rig r;
    SB_CHECK(r.run(stopped(), 10000).action == Action::none);
}

SB_TEST(unknown_never_starts_and_holds_owned_then_times_out) {
    Rig r;
    SB_CHECK(r.run(unknown(), 5000).action == Action::none);
    SB_CHECK(r.step(playing()).action == Action::start);
    r.f.on_recording_started();
    Decision d = r.step(unknown());
    SB_CHECK(d.action == Action::none);
    SB_CHECK(d.reason == Reason::holding_unknown);
    SB_CHECK(r.run(unknown(), 59000).action == Action::none);
    d = r.run(unknown(), 2000);
    SB_CHECK(d.action == Action::stop);
    SB_CHECK(d.reason == Reason::stopped_unknown);
}

SB_TEST(unknown_then_playing_resets_timeout) {
    Rig r;
    SB_CHECK(r.step(playing()).action == Action::start);
    r.f.on_recording_started();
    SB_CHECK(r.run(unknown(), 50000).action == Action::none);
    SB_CHECK(r.step(playing()).action == Action::none);
    SB_CHECK(r.run(unknown(), 50000).action == Action::none);  // timer restarted
}

SB_TEST(cubase_stops_before_recording_started) {
    Rig r;
    SB_CHECK(r.step(playing()).action == Action::start);
    SB_CHECK(r.run(stopped(), 3000).action == Action::none);  // no stop while the start is pending
    r.f.on_recording_started();
    SB_CHECK(r.f.owned());
    const std::uint64_t t0 = r.now;
    const Decision d = r.run(stopped(), 3000);
    SB_CHECK(d.action == Action::stop);
    SB_CHECK(r.now - t0 >= 1500 * kMs);  // hold measured from the start, not from Cubase stop
}

SB_TEST(short_tap_between_ticks_makes_a_take) {
    Rig r;
    SB_CHECK(r.step(stopped(2)).action == Action::none);
    const Decision d = r.step(stopped(4));  // stop -> play -> stop inside one tick
    SB_CHECK(d.action == Action::start);
    SB_CHECK(d.reason == Reason::started_short_take);
    r.f.on_recording_started();
    SB_CHECK(r.run(stopped(4), 2000).action == Action::stop);
    // A single increment (for example unknown -> stopped at the sender) is not a play edge.
    Rig q;
    SB_CHECK(q.step(stopped(2)).action == Action::none);
    SB_CHECK(q.step(stopped(3)).action == Action::none);
}

SB_TEST(manual_stop_while_playing_is_not_refought) {
    Rig r;
    SB_CHECK(r.step(playing()).action == Action::start);
    r.f.on_recording_started();
    SB_CHECK(r.run(playing(), 1000).action == Action::none);
    r.f.on_recording_stopped();  // user pressed Stop Recording
    SB_CHECK(r.f.blocked());
    SB_CHECK(r.step(playing()).reason == Reason::manual_stop);
    SB_CHECK(r.run(playing(), 10000).action == Action::none);  // no restart while Cubase plays
    SB_CHECK(r.step(stopped(3)).action == Action::none);
    SB_CHECK(!r.f.blocked());
    SB_CHECK(r.step(playing(4)).action == Action::start);  // next play makes a new take
}

SB_TEST(manual_stop_of_manual_recording_is_not_refought) {
    Rig r;
    r.f.on_recording_started();
    SB_CHECK(r.run(playing(), 1000).action == Action::none);
    r.f.on_recording_stopped();
    SB_CHECK(r.run(playing(), 5000).action == Action::none);
}

SB_TEST(disabling_follow_drops_ownership_and_leaves_recording) {
    Rig r;
    SB_CHECK(r.step(playing()).action == Action::start);
    r.f.on_recording_started();
    const Decision d = r.step(stopped(), 16, Control::none);
    SB_CHECK(d.action == Action::none);
    SB_CHECK(d.reason == Reason::released);
    SB_CHECK(!r.f.owned());
    SB_CHECK(r.run(stopped(), 5000, Control::none).action == Action::none);
    // Re-enabled: the running recording is now not owned, so a Cubase stop leaves it alone.
    SB_CHECK(r.run(stopped(), 5000).action == Action::none);
    SB_CHECK(r.f.recording());
}

SB_TEST(released_start_request_is_not_owned) {
    Rig r;
    SB_CHECK(r.step(playing()).action == Action::start);
    (void)r.step(playing(), 16, Control::none);
    r.f.on_recording_started();
    SB_CHECK(!r.f.owned());
}

SB_TEST(two_followers_fail_closed) {
    Rig r;
    Decision d = r.step(playing(), 16, Control::conflict);
    SB_CHECK(d.action == Action::none);
    SB_CHECK(d.reason == Reason::conflict);
    d = r.run(playing(), 5000, Control::conflict);
    SB_CHECK(d.action == Action::none);
    // Owned recording is not stopped while in conflict either.
    Rig q;
    SB_CHECK(q.step(playing()).action == Action::start);
    q.f.on_recording_started();
    SB_CHECK(q.run(stopped(), 5000, Control::conflict).action == Action::none);
    SB_CHECK(q.f.owned());
}

SB_TEST(unconfirmed_start_times_out_without_retry_storm) {
    Rig r;
    SB_CHECK(r.step(playing()).action == Action::start);
    Decision d = r.run(playing(), 9900);
    SB_CHECK(d.action == Action::none);
    d = r.step(playing(), 200);
    SB_CHECK(d.reason == Reason::start_timed_out);
    SB_CHECK(r.run(playing(), 20000).action == Action::none);  // blocked until Cubase stops
    SB_CHECK(r.step(stopped(3)).action == Action::none);
    SB_CHECK(r.step(playing(4)).action == Action::start);
}

SB_TEST(unconfirmed_stop_is_retried) {
    Rig r;
    SB_CHECK(r.step(playing()).action == Action::start);
    r.f.on_recording_started();
    SB_CHECK(r.run(stopped(), 2000).action == Action::stop);
    SB_CHECK(r.run(stopped(), 9800).action == Action::none);
    SB_CHECK(r.run(stopped(), 400).action == Action::none);  // timeout tick reports stop_timed_out
    SB_CHECK(r.run(stopped(), 2000).action == Action::stop);
}

SB_TEST(min_take_delays_the_stop) {
    FollowSettings s;
    s.min_take_ns = 5000 * kMs;
    Rig r{TransportFollow(s)};
    SB_CHECK(r.step(playing()).action == Action::start);
    r.f.on_recording_started();
    (void)r.step(playing());
    const std::uint64_t t0 = r.now;
    const Decision d = r.run(stopped(), 10000);
    SB_CHECK(d.action == Action::stop);
    SB_CHECK(r.now - t0 >= 4900 * kMs);
}

SB_TEST(recording_already_running_at_load_is_not_owned) {
    Rig r;
    r.f.assume_recording(true);
    SB_CHECK(r.run(playing(), 1000).action == Action::none);
    SB_CHECK(r.run(stopped(), 5000).action == Action::none);
}
