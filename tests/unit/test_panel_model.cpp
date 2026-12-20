// SPDX-License-Identifier: MIT
// M9 (docs/13): the OBS panel view model. One case per state on the design canvas boards
// "OBS receiver states" and "OBS transport follow states", plus the states the boards do not
// draw (no source, VERSION, an unknown code, a companion from before M9, a start in flight).
#include "sb/panel_model.hpp"

#include <iterator>
#include <string>

#include "sbtest.hpp"

using namespace sb::panel;

#define SB_CHECK_STR(actual, expected) \
    SB_CHECK_MSG(std::string(actual) == std::string(expected), std::string("got \"") + (actual) + "\"")

namespace {

PanelInput source(Status st, std::uint32_t route = 2) {
    PanelInput in;
    in.status = st;
    in.route = route;
    return in;
}

// A source on B that follows the transport, with the companion (M9 build) installed.
PanelInput follower(std::uint8_t transport) {
    PanelInput in = source(Status::live);
    in.input_rate = 48000;
    in.companion_present = true;
    in.companion_state = true;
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

// ---- receiver area (canvas "OBS receiver states") -----------------------------------------

SB_TEST(no_source_disables_the_grid_and_strip) {
    const PanelView v = make_view(PanelInput{});
    SB_CHECK_STR(v.status_label, "NO SOURCE");
    SB_CHECK_STR(v.big, "\u2013");
    SB_CHECK(!v.grid_enabled);
    SB_CHECK(!v.switch_enabled);
    SB_CHECK(v.hint.empty() && v.cubase.empty() && v.rec.empty());
}

SB_TEST(inactive_and_off) {
    PanelView v = make_view(source(Status::inactive));
    SB_CHECK_STR(v.status_label, "INACTIVE");
    SB_CHECK(v.status_tone == Tone::mute);
    SB_CHECK_STR(v.message, "This source isn\u2019t in any scene that\u2019s showing.");
    SB_CHECK_STR(v.big, "B");
    SB_CHECK(v.big_tone == Tone::mute);
    SB_CHECK(v.grid_enabled);
    SB_CHECK_EQ(v.selected, 2u);

    v = make_view(source(Status::off, 0));
    SB_CHECK_STR(v.status_label, "OFF");
    SB_CHECK_STR(v.message, "Choose the vector your Cubase track sends on.");
    SB_CHECK_STR(v.big, "\u2013");
    SB_CHECK_EQ(v.selected, 0u);
}

SB_TEST(waiting_busy_connecting) {
    PanelView v = make_view(source(Status::wait));
    SB_CHECK_STR(v.status_label, "WAITING");
    SB_CHECK(v.status_pulse);
    SB_CHECK_STR(v.message, "Waiting for a sender on B.");

    v = make_view(source(Status::busy));
    SB_CHECK_STR(v.status_label, "VECTOR IN USE");
    SB_CHECK(v.status_tone == Tone::red);
    SB_CHECK(v.big_struck);
    SB_CHECK(v.big_tone == Tone::mute);
    SB_CHECK_STR(v.tag, "IN USE");
    SB_CHECK_STR(v.message, "B is already captured by another source. Use that source, or pick another vector.");

    v = make_view(source(Status::prime));
    SB_CHECK_STR(v.status_label, "CONNECTING");
    SB_CHECK(v.status_pulse);
    SB_CHECK_STR(v.message, "Connected to B. Filling the buffer.");
    SB_CHECK(v.tag.empty() && !v.big_struck);
}

SB_TEST(hearing_shows_red_letter_and_stats) {
    PanelInput in = source(Status::live);
    in.input_rate = 48000;
    in.buffered_frames = 960;
    in.correction_ppm = 3.1;
    in.gaps = 0;
    const PanelView v = make_view(in);
    SB_CHECK_STR(v.status_label, "HEARING");
    SB_CHECK(v.status_tone == Tone::red && v.status_pulse);
    SB_CHECK(v.big_tone == Tone::red);
    SB_CHECK_STR(v.message, "Capturing vector B from Cubase.");
    SB_CHECK_STR(v.stats, "48.0 KHZ STEREO \u00B7 20 MS BUFFERED \u00B7 +3 PPM \u00B7 0 GAPS");

    in.input_rate = 44100;
    in.correction_ppm = -12.4;
    in.gaps = 7;
    SB_CHECK_STR(make_view(in).stats, "44.1 KHZ STEREO \u00B7 20 MS BUFFERED \u00B7 -12 PPM \u00B7 7 GAPS");
}

SB_TEST(stats_only_while_hearing) {
    const Status others[] = {Status::inactive, Status::off,    Status::wait,  Status::busy,  Status::prime,
                             Status::quiet,    Status::mode,   Status::format, Status::version, Status::access,
                             Status::stale,    Status::rate,   Status::unknown};
    for (Status s : others) SB_CHECK(make_view(source(s)).stats.empty());
}

SB_TEST(connected_and_sender_paused) {
    PanelView v = make_view(source(Status::quiet));
    SB_CHECK_STR(v.status_label, "CONNECTED");
    SB_CHECK(v.status_tone == Tone::ink && !v.status_pulse);
    SB_CHECK_STR(v.message, "Connected to B. Waiting for playback.");
    v = make_view(source(Status::mode));
    SB_CHECK_STR(v.status_label, "SENDER PAUSED");
    SB_CHECK_STR(v.message, "The sender on B is bypassed, prefetching or exporting offline.");
}

SB_TEST(amber_states) {
    PanelInput in = source(Status::format);
    in.host_rate = 32000;
    in.host_channels = 1;
    PanelView v = make_view(in);
    SB_CHECK_STR(v.status_label, "FIX OBS AUDIO");
    SB_CHECK(v.status_tone == Tone::amber);
    SB_CHECK_STR(v.message, "Set OBS audio to 44.1 or 48 kHz stereo. It\u2019s at 32.0 kHz, 1 channels now.");
    in.host_rate = 0;  // audio subsystem unavailable
    SB_CHECK_STR(make_view(in).message, "Set OBS audio to 44.1 or 48 kHz stereo.");

    v = make_view(source(Status::access));
    SB_CHECK_STR(v.status_label, "ACCESS DENIED");
    SB_CHECK_STR(v.message, "Run OBS and Cubase as the same Windows user, both elevated or neither.");

    v = make_view(source(Status::stale));
    SB_CHECK_STR(v.status_label, "RECONNECTING");
    SB_CHECK(v.status_tone == Tone::amber && v.status_pulse);
    SB_CHECK_STR(v.message, "The sender on B stopped responding.");

    v = make_view(source(Status::rate));
    SB_CHECK_STR(v.status_label, "RATE NOT SUPPORTED");
    SB_CHECK_STR(v.message, "The sender on B runs at an unsupported rate. Use 44.1, 48 or 96 kHz.");

    v = make_view(source(Status::version));  // not drawn on the canvas
    SB_CHECK_STR(v.status_label, "UPDATE NEEDED");
    SB_CHECK(v.status_tone == Tone::amber);

    v = make_view(source(Status::unknown));
    SB_CHECK_STR(v.status_label, "UNAVAILABLE");
    SB_CHECK(v.status_tone == Tone::amber);
    SB_CHECK(v.grid_enabled);  // the vector can still be changed
}

SB_TEST(invalid_route_reads_as_off) {
    const PanelView v = make_view(source(Status::wait, 42));
    SB_CHECK_STR(v.big, "\u2013");
    SB_CHECK_EQ(v.selected, 0u);
}

// ---- follow strip (canvas "OBS transport follow states") ----------------------------------

SB_TEST(follow_not_installed) {
    PanelInput in = source(Status::live);
    in.follow_on = true;  // a stale setting must not show as on without the companion
    const PanelView v = make_view(in);
    SB_CHECK(!v.switch_enabled && !v.switch_on);
    SB_CHECK_STR(v.hint, "INSTALL PATIENT ZERO FOLLOW TO USE THIS");
    SB_CHECK(v.cubase.empty() && v.rec.empty());
}

SB_TEST(follow_off) {
    PanelInput in = follower(2);
    in.follow_on = false;
    in.recording = true;
    const PanelView v = make_view(in);
    SB_CHECK(v.switch_enabled && !v.switch_on);
    SB_CHECK(v.hint.empty());
    SB_CHECK_STR(v.cubase, "PLAYING");
    SB_CHECK_STR(v.rec, "NOT FOLLOWING");
    SB_CHECK(v.rec_tone == Tone::mute);
}

SB_TEST(follow_ready) {
    const PanelView v = make_view(follower(1));
    SB_CHECK(v.switch_enabled && v.switch_on);
    SB_CHECK_STR(v.cubase, "STOPPED");
    SB_CHECK_STR(v.rec, "READY \u00B7 STARTS ON PLAY");
    SB_CHECK(v.rec_tone == Tone::ink && !v.rec_pulse);
}

SB_TEST(follow_starting_and_recording_our_take) {
    PanelInput in = follower(2);
    in.start_pending = true;
    PanelView v = make_view(in);
    SB_CHECK_STR(v.rec, "REC \u00B7 STARTING");
    SB_CHECK(v.rec_pulse);

    in.start_pending = false;
    in.recording = true;
    in.owned = true;
    v = make_view(in);
    SB_CHECK_STR(v.cubase, "PLAYING");
    SB_CHECK(v.cubase_tone == Tone::red);
    SB_CHECK_STR(v.rec, "REC \u00B7 STARTED BY PATIENT ZERO");
    SB_CHECK(v.rec_tone == Tone::red && v.rec_pulse);
}

SB_TEST(follow_recording_seen_before_the_companion_owns_it) {
    PanelInput in = follower(2);
    in.recording = true;  // OBS already reports the take...
    in.start_pending = true;  // ...the companion has not processed RECORDING_STARTED yet
    const PanelView v = make_view(in);
    SB_CHECK_STR(v.rec, "REC \u00B7 STARTED BY PATIENT ZERO");
    SB_CHECK(v.rec_tone == Tone::red);
}

SB_TEST(follow_stop_hold_counts_down) {
    PanelInput in = follower(1);
    in.recording = true;
    in.owned = true;
    in.stop_hold_left_ms = 1500;
    PanelView v = make_view(in);
    SB_CHECK_STR(v.rec, "REC \u00B7 STOPS IN 1.5 S");
    SB_CHECK(v.rec_tone == Tone::red && !v.rec_pulse);
    in.stop_hold_left_ms = 260;
    SB_CHECK_STR(make_view(in).rec, "REC \u00B7 STOPS IN 0.3 S");
    // Trial M9 on 33.0.3: after the hold, until OBS reports the stop (~0.6 s), the take is ending,
    // not "started by Patient Zero" again.
    in.stop_hold_left_ms = 0;
    in.stop_pending = true;
    v = make_view(in);
    SB_CHECK_STR(v.rec, "REC \u00B7 STOPPING");
    SB_CHECK(v.rec_tone == Tone::red && !v.rec_pulse);
    in.transport = 0;  // stopping wins over holding: the request is already out
    SB_CHECK_STR(make_view(in).rec, "REC \u00B7 STOPPING");
}

SB_TEST(follow_manual_recording_and_manual_stop) {
    PanelInput in = follower(1);
    in.recording = true;  // started by hand: not owned
    PanelView v = make_view(in);
    SB_CHECK_STR(v.rec, "REC \u00B7 YOURS, LEFT RUNNING");
    SB_CHECK(v.rec_tone == Tone::ink);

    in = follower(2);
    in.blocked = true;  // stopped by hand while Cubase plays
    v = make_view(in);
    SB_CHECK_STR(v.rec, "WAITING FOR STOP");
}

SB_TEST(follow_holding_when_transport_unknown) {
    PanelInput in = follower(0);
    in.recording = true;
    in.owned = true;
    in.holding_unknown = true;
    const PanelView v = make_view(in);
    SB_CHECK_STR(v.cubase, "UNKNOWN");
    SB_CHECK(v.cubase_tone == Tone::amber);
    SB_CHECK_STR(v.rec, "REC \u00B7 HOLDING");
    SB_CHECK(v.rec_tone == Tone::amber && v.rec_pulse);
}

SB_TEST(follow_conflict_wins_over_recording_state) {
    PanelInput in = follower(2);
    in.conflict = true;
    in.recording = true;
    in.owned = true;
    const PanelView v = make_view(in);
    SB_CHECK_STR(v.rec, "TWO SOURCES FOLLOW \u00B7 NONE ACTS");
    SB_CHECK(v.rec_tone == Tone::amber);
}

SB_TEST(follow_with_a_companion_from_before_m9) {
    PanelInput in = follower(2);
    in.companion_state = false;
    in.recording = true;
    in.owned = true;  // cannot be known: ignored
    PanelView v = make_view(in);
    SB_CHECK_STR(v.rec, "REC");
    SB_CHECK(v.rec_tone == Tone::ink);
    in.recording = false;
    v = make_view(in);
    SB_CHECK_STR(v.rec, "READY \u00B7 STARTS ON PLAY");
}

// ---- R8 split toggle ------------------------------------------------------------------------

namespace {
PanelInput following_source() {
    PanelInput in;
    in.status = Status::live;
    in.route = 1;
    in.companion_present = true;
    in.companion_state = true;
    in.transport = 1;
    in.follow_on = true;
    in.split_supported = true;
    return in;
}
}  // namespace

SB_TEST(split_toggle_hidden_for_a_source_without_it) {
    PanelInput in = following_source();
    in.split_supported = false;  // source module from before R8
    in.split_on = true;
    const PanelView v = make_view(in);
    SB_CHECK(!v.split_visible);
    SB_CHECK(!v.split_enabled);
    SB_CHECK(!v.split_on);
    SB_CHECK(v.split_note.empty());
}

SB_TEST(split_toggle_hidden_without_companion_or_source) {
    PanelInput in = following_source();
    in.companion_present = false;
    SB_CHECK(!make_view(in).split_visible);
    PanelInput none;
    none.split_supported = true;
    SB_CHECK(!make_view(none).split_visible);
}

SB_TEST(split_toggle_enabled_only_while_following) {
    PanelInput in = following_source();
    PanelView v = make_view(in);
    SB_CHECK(v.split_visible && v.split_enabled && !v.split_on);
    in.follow_on = false;
    in.split_on = true;
    v = make_view(in);
    SB_CHECK(v.split_visible && !v.split_enabled && v.split_on);  // shows the saved value, greyed
    SB_CHECK(v.split_note.empty());                               // no warning while not following
}

SB_TEST(split_warns_when_obs_is_not_set_up) {
    PanelInput in = following_source();
    in.split_on = true;
    in.obs_split_ready = false;
    PanelView v = make_view(in);
    SB_CHECK(v.split_note.find("SPLIT ONLY MANUALLY") != std::string::npos);
    SB_CHECK(v.split_note_tone == Tone::amber);
    in.obs_split_ready = true;
    v = make_view(in);
    SB_CHECK(v.split_note.empty());
    in.split_on = false;
    in.obs_split_ready = false;
    SB_CHECK(make_view(in).split_note.empty());  // no warning for an option that is off
}

SB_TEST(split_does_not_change_the_follow_readouts) {
    PanelInput in = following_source();
    const PanelView a = make_view(in);
    in.split_on = true;
    in.obs_split_ready = true;
    const PanelView b = make_view(in);
    SB_CHECK(a.rec == b.rec && a.cubase == b.cubase && a.switch_on == b.switch_on);
}
