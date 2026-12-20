// SPDX-License-Identifier: MIT
// M9 (docs/13) and R9 (docs/14): the OBS dock view model. One case per state on the design canvas
// boards "OBS receiver states" and "OBS transport follow states" (the words are unchanged by R9),
// plus the list, the settings popover and the states the boards do not draw.
#include "sb/panel_model.hpp"

#include <iterator>
#include <string>
#include <vector>

#include "sbtest.hpp"

using namespace sb::panel;

#define SB_CHECK_STR(actual, expected) \
    SB_CHECK_MSG(std::string(actual) == std::string(expected), std::string("got \"") + (actual) + "\"")

namespace {

SourceInput source(Status st, std::uint32_t route = 2) {
    SourceInput in;
    in.status = st;
    in.route = route;
    return in;
}
RowView row(const SourceInput& in) { return make_row(in); }

// The R9 companion installed, following, controller on B.
GlobalInput follower(std::uint8_t transport) {
    GlobalInput in;
    in.companion_present = true;
    in.companion_state = true;
    in.settings_supported = true;
    in.follow_on = true;
    in.transport = transport;
    return in;
}

}  // namespace

// ---- status codes -------------------------------------------------------------------------

SB_TEST(parse_status_knows_every_receiver_code) {
    const char* codes[] = {"INACTIVE", "OFF", "WAIT", "BUSY", "PRIME", "LIVE", "QUIET",
                           "MODE", "FORMAT", "VERSION", "ACCESS", "STALE", "RATE"};
    const Status want[] = {Status::inactive, Status::off,    Status::wait,   Status::busy,  Status::prime,
                           Status::live,     Status::quiet,  Status::mode,   Status::format, Status::version,
                           Status::access,   Status::stale,  Status::rate};
    for (std::size_t i = 0; i < std::size(codes); ++i) SB_CHECK(parse_status(codes[i]) == want[i]);
    SB_CHECK(parse_status(nullptr) == Status::unknown);
    SB_CHECK(parse_status("") == Status::unknown);
    SB_CHECK(parse_status("live") == Status::unknown);  // codes are upper case
    SB_CHECK(parse_status("NEWTHING") == Status::unknown);
}

SB_TEST(vector_names) {
    SB_CHECK_STR(vector_name(0), "Off");
    SB_CHECK_STR(vector_name(1), "A");
    SB_CHECK_STR(vector_name(8), "H");
    SB_CHECK_STR(vector_name(9), "Off");
}

// ---- source rows (canvas "OBS receiver states") -------------------------------------------

SB_TEST(inactive_and_off) {
    RowView v = row(source(Status::inactive));
    SB_CHECK_STR(v.status_label, "INACTIVE");
    SB_CHECK(v.status_tone == Tone::mute);
    SB_CHECK_STR(v.message, "This source isn\u2019t in any scene that\u2019s showing.");
    SB_CHECK_STR(v.letter, "B");
    SB_CHECK(v.letter_tone == Tone::mute);
    SB_CHECK_EQ(v.selected, 2u);

    v = row(source(Status::off, 0));
    SB_CHECK_STR(v.status_label, "OFF");
    SB_CHECK_STR(v.message, "Choose the vector your Cubase track sends on.");
    SB_CHECK_STR(v.letter, "\u2013");
    SB_CHECK_EQ(v.selected, 0u);
}

SB_TEST(waiting_busy_connecting) {
    RowView v = row(source(Status::wait));
    SB_CHECK_STR(v.status_label, "WAITING");
    SB_CHECK(v.status_pulse);
    SB_CHECK_STR(v.message, "Waiting for a sender on B.");

    v = row(source(Status::busy));
    SB_CHECK_STR(v.status_label, "VECTOR IN USE");
    SB_CHECK(v.status_tone == Tone::red);
    SB_CHECK(v.struck);
    SB_CHECK(v.letter_tone == Tone::mute);
    SB_CHECK_STR(v.tag, "IN USE");
    SB_CHECK_STR(v.message, "B is already captured by another source. Use that source, or pick another vector.");

    v = row(source(Status::prime));
    SB_CHECK_STR(v.status_label, "CONNECTING");
    SB_CHECK(v.status_pulse);
    SB_CHECK_STR(v.message, "Connected to B. Filling the buffer.");
    SB_CHECK(v.tag.empty() && !v.struck);
}

SB_TEST(hearing_shows_red_letter_and_stats) {
    SourceInput in = source(Status::live);
    in.input_rate = 48000;
    in.buffered_frames = 960;
    in.correction_ppm = 3.1;
    in.gaps = 0;
    const RowView v = row(in);
    SB_CHECK_STR(v.status_label, "HEARING");
    SB_CHECK(v.status_tone == Tone::red && v.status_pulse);
    SB_CHECK(v.letter_tone == Tone::red && v.hearing);
    SB_CHECK_STR(v.message, "Capturing vector B from Cubase.");
    SB_CHECK_STR(v.stats, "48.0 KHZ STEREO \u00B7 20 MS BUFFERED \u00B7 +3 PPM \u00B7 0 GAPS");

    in.input_rate = 44100;
    in.correction_ppm = -12.4;
    in.gaps = 7;
    SB_CHECK_STR(row(in).stats, "44.1 KHZ STEREO \u00B7 20 MS BUFFERED \u00B7 -12 PPM \u00B7 7 GAPS");
}

SB_TEST(stats_only_while_hearing) {
    const Status others[] = {Status::inactive, Status::off,    Status::wait,  Status::busy,  Status::prime,
                             Status::quiet,    Status::mode,   Status::format, Status::version, Status::access,
                             Status::stale,    Status::rate,   Status::unknown};
    for (Status s : others) SB_CHECK(row(source(s)).stats.empty());
}

SB_TEST(connected_and_sender_paused) {
    RowView v = row(source(Status::quiet));
    SB_CHECK_STR(v.status_label, "CONNECTED");
    SB_CHECK(v.status_tone == Tone::ink && !v.status_pulse);
    SB_CHECK_STR(v.message, "Connected to B. Waiting for playback.");
    v = row(source(Status::mode));
    SB_CHECK_STR(v.status_label, "SENDER PAUSED");
    SB_CHECK_STR(v.message, "The sender on B is bypassed, prefetching or exporting offline.");
}

SB_TEST(amber_states) {
    SourceInput in = source(Status::format);
    in.host_rate = 32000;
    in.host_channels = 1;
    RowView v = row(in);
    SB_CHECK_STR(v.status_label, "FIX OBS AUDIO");
    SB_CHECK(v.status_tone == Tone::amber);
    SB_CHECK_STR(v.message, "Set OBS audio to 44.1 or 48 kHz stereo. It\u2019s at 32.0 kHz, 1 channels now.");
    in.host_rate = 0;  // audio subsystem unavailable
    SB_CHECK_STR(row(in).message, "Set OBS audio to 44.1 or 48 kHz stereo.");

    v = row(source(Status::access));
    SB_CHECK_STR(v.status_label, "ACCESS DENIED");
    SB_CHECK_STR(v.message, "Run OBS and Cubase as the same Windows user, both elevated or neither.");

    v = row(source(Status::stale));
    SB_CHECK_STR(v.status_label, "RECONNECTING");
    SB_CHECK(v.status_tone == Tone::amber && v.status_pulse);
    SB_CHECK_STR(v.message, "The sender on B stopped responding.");

    v = row(source(Status::rate));
    SB_CHECK_STR(v.status_label, "RATE NOT SUPPORTED");
    SB_CHECK_STR(v.message, "The sender on B runs at an unsupported rate. Use 44.1, 48 or 96 kHz.");

    v = row(source(Status::version));  // not drawn on the canvas
    SB_CHECK_STR(v.status_label, "UPDATE NEEDED");
    SB_CHECK(v.status_tone == Tone::amber);

    v = row(source(Status::unknown));
    SB_CHECK_STR(v.status_label, "UNAVAILABLE");
    SB_CHECK(v.status_tone == Tone::amber);
}

SB_TEST(invalid_route_reads_as_off) {
    const RowView v = row(source(Status::wait, 42));
    SB_CHECK_STR(v.letter, "\u2013");
    SB_CHECK_EQ(v.selected, 0u);
}

// ---- footer (canvas "OBS transport follow states"; words unchanged) -------------------------

SB_TEST(follow_not_installed) {
    GlobalInput in;
    in.follow_on = true;  // cannot be on without the companion
    in.transport = 2;
    const SettingsView s = make_settings(in);
    SB_CHECK(!s.follow_enabled && !s.follow_on && !s.split_enabled && !s.gear_dot);
    SB_CHECK_STR(s.help, "Install Patient Zero Follow to use this.");
    const FooterView f = make_footer(in);
    SB_CHECK_STR(f.cubase, "PLAYING");
    SB_CHECK_STR(f.rec, "NOT FOLLOWING");
}

SB_TEST(follow_off) {
    GlobalInput in = follower(2);
    in.follow_on = false;
    in.recording = true;
    const SettingsView s = make_settings(in);
    SB_CHECK(s.follow_enabled && !s.follow_on);
    const FooterView v = make_footer(in);
    SB_CHECK_STR(v.cubase, "PLAYING");
    SB_CHECK_STR(v.rec, "NOT FOLLOWING");
    SB_CHECK(v.rec_tone == Tone::mute);
}

SB_TEST(follow_ready) {
    const GlobalInput in = follower(1);
    SB_CHECK(make_settings(in).follow_enabled && make_settings(in).follow_on);
    const FooterView v = make_footer(in);
    SB_CHECK_STR(v.cubase, "STOPPED");
    SB_CHECK_STR(v.rec, "READY \u00B7 STARTS ON PLAY");
    SB_CHECK(v.rec_tone == Tone::ink && !v.rec_pulse);
}

SB_TEST(follow_starting_and_recording_our_take) {
    GlobalInput in = follower(2);
    in.start_pending = true;
    FooterView v = make_footer(in);
    SB_CHECK_STR(v.rec, "REC \u00B7 STARTING");
    SB_CHECK(v.rec_pulse);

    in.start_pending = false;
    in.recording = true;
    in.owned = true;
    v = make_footer(in);
    SB_CHECK_STR(v.cubase, "PLAYING");
    SB_CHECK(v.cubase_tone == Tone::red);
    SB_CHECK_STR(v.rec, "REC \u00B7 STARTED BY PATIENT ZERO");
    SB_CHECK(v.rec_tone == Tone::red && v.rec_pulse);
}

SB_TEST(follow_recording_seen_before_the_companion_owns_it) {
    GlobalInput in = follower(2);
    in.recording = true;      // OBS already reports the take...
    in.start_pending = true;  // ...the companion has not processed RECORDING_STARTED yet
    const FooterView v = make_footer(in);
    SB_CHECK_STR(v.rec, "REC \u00B7 STARTED BY PATIENT ZERO");
    SB_CHECK(v.rec_tone == Tone::red);
}

SB_TEST(follow_stop_hold_counts_down) {
    GlobalInput in = follower(1);
    in.recording = true;
    in.owned = true;
    in.stop_hold_left_ms = 1500;
    FooterView v = make_footer(in);
    SB_CHECK_STR(v.rec, "REC \u00B7 STOPS IN 1.5 S");
    SB_CHECK(v.rec_tone == Tone::red && !v.rec_pulse);
    in.stop_hold_left_ms = 260;
    SB_CHECK_STR(make_footer(in).rec, "REC \u00B7 STOPS IN 0.3 S");
    in.stop_hold_left_ms = 0;
    in.stop_pending = true;
    v = make_footer(in);
    SB_CHECK_STR(v.rec, "REC \u00B7 STOPPING");
    SB_CHECK(v.rec_tone == Tone::red && !v.rec_pulse);
    in.transport = 0;  // stopping wins over holding: the request is already out
    SB_CHECK_STR(make_footer(in).rec, "REC \u00B7 STOPPING");
}

SB_TEST(follow_manual_recording_and_manual_stop) {
    GlobalInput in = follower(1);
    in.recording = true;  // started by hand: not owned
    FooterView v = make_footer(in);
    SB_CHECK_STR(v.rec, "REC \u00B7 YOURS, LEFT RUNNING");
    SB_CHECK(v.rec_tone == Tone::ink);

    in = follower(2);
    in.blocked = true;  // stopped by hand while Cubase plays
    v = make_footer(in);
    SB_CHECK_STR(v.rec, "WAITING FOR STOP");
}

SB_TEST(follow_holding_when_transport_unknown) {
    GlobalInput in = follower(0);
    in.recording = true;
    in.owned = true;
    in.holding_unknown = true;
    const FooterView v = make_footer(in);
    SB_CHECK_STR(v.cubase, "UNKNOWN");
    SB_CHECK(v.cubase_tone == Tone::amber);
    SB_CHECK_STR(v.rec, "REC \u00B7 HOLDING");
    SB_CHECK(v.rec_tone == Tone::amber && v.rec_pulse);
}

SB_TEST(follow_conflict_wins_over_recording_state) {
    GlobalInput in = follower(2);
    in.conflict = true;
    in.recording = true;
    in.owned = true;
    const FooterView v = make_footer(in);
    SB_CHECK_STR(v.rec, "SOURCES DISAGREE \u00B7 NONE ACTS");
    SB_CHECK(v.rec_tone == Tone::amber);
}

// ---- R9: settings popover -----------------------------------------------------------------

SB_TEST(companion_from_before_r9_disables_the_switches) {
    GlobalInput in = follower(2);
    in.settings_supported = false;  // M8/M9 companion: no settings proc
    const SettingsView s = make_settings(in);
    SB_CHECK(!s.follow_enabled && !s.follow_on && !s.split_enabled && !s.gear_dot);
    SB_CHECK_STR(s.help, "Update Patient Zero Follow to use this.");
    SB_CHECK(s.help_tone == Tone::amber);
    SB_CHECK_STR(make_footer(in).rec, "UPDATE PATIENT ZERO FOLLOW");
}

SB_TEST(split_switch_enabled_only_while_following) {
    GlobalInput in = follower(1);
    SettingsView s = make_settings(in);
    SB_CHECK(s.split_enabled && !s.split_on);
    in.follow_on = false;
    in.split_on = true;
    s = make_settings(in);
    SB_CHECK(!s.split_enabled && s.split_on);  // shows the saved value, greyed
    SB_CHECK(s.help_tone == Tone::mute);       // no warning while not following
}

SB_TEST(split_help_turns_amber_when_obs_is_not_set_up) {
    GlobalInput in = follower(1);
    in.split_on = true;
    in.obs_split_ready = false;
    SettingsView s = make_settings(in);
    SB_CHECK(s.help.find("split only manually") != std::string::npos);
    SB_CHECK(s.help_tone == Tone::amber);
    in.obs_split_ready = true;
    s = make_settings(in);
    SB_CHECK_STR(s.help, "OBS is set up to split files manually.");
    SB_CHECK(s.help_tone == Tone::mute);
    in.split_on = false;
    in.obs_split_ready = false;
    SB_CHECK(make_settings(in).help_tone == Tone::mute);  // no warning for an option that is off
}

SB_TEST(split_does_not_change_the_footer) {
    GlobalInput in = follower(1);
    const FooterView a = make_footer(in);
    in.split_on = true;
    in.obs_split_ready = true;
    const FooterView b = make_footer(in);
    SB_CHECK(a.rec == b.rec && a.cubase == b.cubase);
}

SB_TEST(gear_dot_exactly_while_following) {
    GlobalInput in = follower(1);
    SB_CHECK(make_settings(in).gear_dot);
    in.follow_on = false;
    SB_CHECK(!make_settings(in).gear_dot);
    in.follow_on = true;
    in.companion_present = false;
    SB_CHECK(!make_settings(in).gear_dot);
}

// ---- R9: the list -------------------------------------------------------------------------

SB_TEST(list_count_line_and_empty_state) {
    ListView v = make_list({}, GlobalInput{});
    SB_CHECK(v.rows.empty());
    SB_CHECK_STR(v.count, "SOURCES \u00B7 0");
    SB_CHECK_STR(v.hearing, "0 HEARING");
    SB_CHECK_STR(v.empty, "Add a Patient Zero audio source to a scene to capture a Cubase track.");

    v = make_list({source(Status::live, 1)}, GlobalInput{});
    SB_CHECK_STR(v.count, "SOURCES \u00B7 1");
    SB_CHECK_STR(v.hearing, "1 HEARING");
    SB_CHECK(v.empty.empty());

    v = make_list({source(Status::live, 1), source(Status::busy, 1), source(Status::off, 0)}, GlobalInput{});
    SB_CHECK_EQ(v.rows.size(), std::size_t{3});
    SB_CHECK_STR(v.count, "SOURCES \u00B7 3");
    SB_CHECK_STR(v.hearing, "1 HEARING");
}

SB_TEST(list_strikes_only_the_source_that_lost_the_vector) {
    const ListView v = make_list({source(Status::live, 1), source(Status::busy, 1)}, GlobalInput{});
    SB_CHECK(!v.rows[0].struck && v.rows[0].tag.empty() && v.rows[0].hearing);
    SB_CHECK(v.rows[1].struck);
    SB_CHECK_STR(v.rows[1].tag, "IN USE");
    SB_CHECK(!v.rows[1].hearing);
}

SB_TEST(list_marks_the_followed_row_only_while_following) {
    SourceInput a = source(Status::live, 1);
    SourceInput b = source(Status::live, 2);
    b.controller = true;
    ListView v = make_list({a, b}, follower(2));
    SB_CHECK(!v.rows[0].followed && v.rows[1].followed);
    GlobalInput off = follower(2);
    off.follow_on = false;
    v = make_list({a, b}, off);
    SB_CHECK(!v.rows[1].followed);
}

SB_TEST(row_words_match_the_list_rows) {
    const Status all[] = {Status::inactive, Status::off,    Status::wait,   Status::busy,    Status::prime,
                          Status::live,     Status::quiet,  Status::mode,   Status::format,  Status::version,
                          Status::access,   Status::stale,  Status::rate,   Status::unknown};
    for (Status st : all) {
        const SourceInput in = source(st);
        const RowView a = make_row(in);
        const RowView b = make_list({in}, GlobalInput{}).rows[0];
        SB_CHECK(a.status_label == b.status_label && a.message == b.message && a.status_tone == b.status_tone);
    }
}
