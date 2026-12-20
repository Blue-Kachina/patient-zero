// SPDX-License-Identifier: MIT
// M8 (docs/12): TransportReader word/age/regression rules and the TransportFollow table.
#include "sb/transport_follow.hpp"

#include <initializer_list>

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
    bool split = false;  // global "new file each time Cubase plays"
    std::uint64_t epoch = 0;  // controller epoch (R9)
    Decision step(TransportSnapshot s, std::uint64_t dt_ms = 16, Control c = Control::one) {
        now += dt_ms * kMs;
        return f.tick({now, c, s, split, epoch});
    }
    // Runs `ms` of ticks and counts the actions of one kind.
    int count(TransportSnapshot s, std::uint64_t ms, Action a) {
        int n = 0;
        for (std::uint64_t t = 0; t < ms; t += 16) n += step(s).action == a ? 1 : 0;
        return n;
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

// ---- split on replay ("new file each time Cubase plays") ------------------------------------

namespace {
Rig owned_take(bool split) {
    Rig r;
    r.split = split;
    SB_CHECK(r.step(playing()).action == Action::start);
    r.f.on_recording_started();
    return r;
}
}  // namespace

SB_TEST(split_is_off_by_default) {
    Rig r = owned_take(false);
    SB_CHECK_EQ(r.count(playing(), 3000, Action::split), 0);
    SB_CHECK(r.run(stopped(), 1000).action == Action::none);
    SB_CHECK_EQ(r.count(playing(3), 3000, Action::split), 0);
}

SB_TEST(split_when_cubase_plays_again_during_the_hold) {
    Rig r = owned_take(true);
    SB_CHECK_EQ(r.count(playing(), 3000, Action::split), 0);  // continuous play never splits
    SB_CHECK(r.run(stopped(), 1000).action == Action::none);
    const Decision d = r.step(playing(3));
    SB_CHECK(d.action == Action::split);
    SB_CHECK(d.reason == Reason::split_replay);
    SB_CHECK(r.f.recording() && r.f.owned());                 // same recording, new file
    SB_CHECK_EQ(r.count(playing(3), 3000, Action::split), 0);  // one split per replay
    SB_CHECK(r.run(stopped(4), 1600).action == Action::stop);  // the hold still ends the take
}

SB_TEST(split_after_unknown_gap_like_a_multi_range_export) {
    // M8-O2: Cubase restarts the plug-in between export ranges. The transport reads unknown
    // for about 1.1 s, with a possible brief "playing" between two reconnects.
    Rig r = owned_take(true);
    int splits = r.count(playing(), 5770, Action::split);          // range 10 with pre/post-roll
    splits += r.count(unknown(), 500, Action::split);
    splits += r.count(playing(1), 48, Action::split);              // blip: splits (file is 5.8 s old)
    splits += r.count(unknown(), 500, Action::split);
    splits += r.count(playing(1), 9470, Action::split);            // range 11: file < 2 s old, no split
    SB_CHECK_EQ(splits, 1);
    SB_CHECK_EQ(r.count(unknown(), 300, Action::split), 0);         // export ends
    SB_CHECK(r.run(stopped(2), 1600).action == Action::stop);
}

SB_TEST(no_split_soon_after_the_take_starts) {
    Rig r = owned_take(true);
    SB_CHECK(r.run(playing(), 500).action == Action::none);
    SB_CHECK(r.run(stopped(), 500).action == Action::none);
    SB_CHECK_EQ(r.count(playing(3), 2000, Action::split), 0);  // file only ~1 s old at the replay
}

SB_TEST(no_split_of_a_manual_recording) {
    Rig r;
    r.split = true;
    r.f.on_recording_started();  // the user's recording
    SB_CHECK(r.run(playing(), 3000).action == Action::none);
    SB_CHECK(r.run(stopped(), 1000).action == Action::none);
    SB_CHECK(r.run(playing(3), 3000).action == Action::none);
}

SB_TEST(no_split_for_a_play_seen_only_through_the_count) {
    Rig r = owned_take(true);
    SB_CHECK(r.run(playing(), 3000).action == Action::none);
    SB_CHECK(r.run(stopped(2), 500).action == Action::none);
    SB_CHECK(r.step(stopped(4)).action == Action::none);  // stop->play->stop between ticks
}

SB_TEST(refused_split_is_reported_once) {
    Rig r = owned_take(true);
    SB_CHECK(r.run(playing(), 3000).action == Action::none);
    SB_CHECK(r.run(stopped(), 500).action == Action::none);
    SB_CHECK(r.step(playing(3)).action == Action::split);
    r.f.on_split_result(false);
    const Decision d = r.step(playing(3));
    SB_CHECK(d.action == Action::none);
    SB_CHECK(d.reason == Reason::split_refused);
    SB_CHECK(r.run(playing(3), 3000).action == Action::none);
    SB_CHECK(r.run(stopped(4), 500).action == Action::none);
    SB_CHECK(r.step(playing(5)).action == Action::split);  // still asks on the next replay
    r.f.on_split_result(false);
    SB_CHECK(r.step(playing(5)).reason == Reason::none);    // but logs only once
    SB_CHECK(r.f.recording() && r.f.owned());
}

// ---- R9: controller choice and count rebase ----------------------------------------------

namespace {
struct Pick {
    ControllerChooser c;
    std::uint64_t now = 1'000 * kMs;
    Choice at(std::uint64_t dt_ms, std::initializer_list<Candidate> list, bool follow = true) {
        now += dt_ms * kMs;
        return c.choose(follow, list.begin(), list.size(), now);
    }
};
}  // namespace

SB_TEST(chooser_follow_off_is_none) {
    Pick p;
    const Choice c = p.at(16, {{1, playing()}}, false);
    SB_CHECK(c.control == Control::none);
    SB_CHECK_EQ(c.key, std::uint64_t{0});
}

SB_TEST(chooser_no_candidates_follows_with_unknown) {
    Pick p;
    const Choice c = p.at(16, {});
    SB_CHECK(c.control == Control::one);
    SB_CHECK(c.snapshot.state == Transport::unknown);
    SB_CHECK_EQ(c.key, std::uint64_t{0});
}

SB_TEST(chooser_one_source) {
    Pick p;
    const Choice c = p.at(16, {{7, playing(3)}});
    SB_CHECK(c.control == Control::one);
    SB_CHECK_EQ(c.key, std::uint64_t{7});
    SB_CHECK_EQ(c.snapshot.count, std::uint64_t{3});
}

SB_TEST(chooser_two_agreeing_sources_never_conflict) {
    Pick p;
    Choice c{};
    for (int i = 0; i < 200; ++i) c = p.at(16, {{1, playing(1)}, {2, playing(9)}});
    SB_CHECK(c.control == Control::one);
    SB_CHECK_EQ(c.key, std::uint64_t{1});
}

SB_TEST(chooser_prefers_a_known_transport_and_keeps_it) {
    Pick p;
    Choice c = p.at(16, {{1, unknown()}, {2, stopped()}});
    SB_CHECK_EQ(c.key, std::uint64_t{2});
    const std::uint64_t e = c.epoch;
    // Source 1 becomes known too: the controller stays source 2 (sticky), no new epoch.
    c = p.at(16, {{1, stopped()}, {2, stopped()}});
    SB_CHECK_EQ(c.key, std::uint64_t{2});
    SB_CHECK_EQ(c.epoch, e);
}

SB_TEST(chooser_hands_over_when_the_controller_leaves_or_goes_unknown) {
    Pick p;
    Choice c = p.at(16, {{1, playing()}, {2, playing()}});
    SB_CHECK_EQ(c.key, std::uint64_t{1});
    const std::uint64_t e = c.epoch;
    c = p.at(16, {{2, playing()}});  // source 1 left Program
    SB_CHECK_EQ(c.key, std::uint64_t{2});
    SB_CHECK(c.epoch != e);
    c = p.at(16, {{1, stopped()}, {2, unknown()}});  // source 2 went unknown (silence suspend)
    SB_CHECK_EQ(c.key, std::uint64_t{1});
    SB_CHECK(c.snapshot.state == Transport::stopped);
}

SB_TEST(chooser_keeps_an_unknown_controller_when_none_is_known) {
    Pick p;
    Choice c = p.at(16, {{1, playing()}, {2, unknown()}});
    SB_CHECK_EQ(c.key, std::uint64_t{1});
    const std::uint64_t e = c.epoch;
    c = p.at(16, {{1, unknown()}, {2, unknown()}});  // export restart: everyone unknown
    SB_CHECK_EQ(c.key, std::uint64_t{1});
    SB_CHECK_EQ(c.epoch, e);
    SB_CHECK(c.snapshot.state == Transport::unknown);
}

SB_TEST(chooser_short_disagreement_is_not_a_conflict) {
    Pick p;
    Choice c = p.at(16, {{1, playing()}, {2, stopped()}});
    for (int i = 0; i < 31; ++i) c = p.at(16, {{1, playing()}, {2, stopped()}});  // ~0.5 s
    SB_CHECK(c.control == Control::one);
    SB_CHECK_EQ(c.key, std::uint64_t{1});
    c = p.at(16, {{1, playing()}, {2, playing()}});  // they agree again: the window resets
    for (int i = 0; i < 40; ++i) c = p.at(16, {{1, playing()}, {2, stopped()}});  // ~0.64 s
    SB_CHECK(c.control == Control::one);
}

SB_TEST(chooser_long_disagreement_fails_closed) {
    Pick p;
    Choice c{};
    for (int i = 0; i < 94; ++i) c = p.at(16, {{1, playing()}, {2, stopped()}});  // ~1.5 s
    SB_CHECK(c.control == Control::conflict);
    c = p.at(16, {{1, playing()}, {2, unknown()}});  // an unknown never disagrees
    SB_CHECK(c.control == Control::one);
}

SB_TEST(new_controller_count_is_a_baseline_not_a_play) {
    Rig r;
    r.run(stopped(2), 100);
    r.epoch = 1;  // the controller changes to a sender whose count is 40 higher
    const Decision d = r.step(stopped(42));
    SB_CHECK(d.action == Action::none);
    SB_CHECK(!r.f.start_pending());
    // A real short tap on the new controller still starts a take.
    const Decision tap = r.step(stopped(44));
    SB_CHECK(tap.action == Action::start);
    SB_CHECK(tap.reason == Reason::started_short_take);
}
