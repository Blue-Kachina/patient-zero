// SPDX-License-Identifier: MIT
// OBS panel view model (docs/13, decision R7; list layout docs/14, decision R9). Pure mapping from what the panel can read through
// public OBS interfaces (the source's status and transport procs, the companion's state proc,
// the frontend recording state) to the words, tones and letters the Specimen panel shows.
// No OS calls, no Qt, no libobs: the panel DLL fills SourceInput/GlobalInput and paints the views.
// Words follow the design canvas boards "OBS · panel dock (R7)", "OBS receiver states" and
// "OBS transport follow states".
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace sb::panel {

// Receiver status codes as the source's patient_zero_status proc reports them (sb::win::to_code).
enum class Status : std::uint8_t {
    none,  // no status (kept for parse compatibility; the list shows an empty state instead)
    inactive, off, wait, busy, prime, live, quiet, mode, format, version, access, stale, rate,
    unknown,  // a code this panel does not know (newer source module)
};
// "LIVE" -> Status::live. nullptr or an unrecognised code -> Status::unknown.
[[nodiscard]] Status parse_status(const char* code) noexcept;

enum class Tone : std::uint8_t { mute, ink, red, amber };

// ---- One source row (R9 dock list, docs/14) --------------------------------------------------

struct SourceInput {
    // Receiver (patient_zero_status).
    Status status = Status::inactive;
    std::uint32_t route = 0;            // 0 Off, 1-8 A-H (the persisted setting)
    std::uint32_t input_rate = 0;       // sender rate in Hz while live
    std::uint32_t buffered_frames = 0;  // at 48 kHz
    double correction_ppm = 0.0;
    std::uint64_t gaps = 0;
    std::uint32_t host_rate = 0;        // OBS mix (obs_get_audio_info) for the FORMAT message
    std::uint32_t host_channels = 0;
    bool controller = false;            // the companion follows this source's transport
};

struct RowView {
    std::string letter;         // "A".."H", or "–" (U+2013) when Off
    Tone letter_tone = Tone::mute;
    bool hearing = false;       // red box outline
    bool struck = false;        // vector in use by another source
    std::string tag;            // "IN USE" or empty
    std::string message;        // one or two sentences in the open row
    std::string status_label;   // upper case, beside the dot
    Tone status_tone = Tone::mute;
    bool status_pulse = false;  // work in progress or live audio
    std::string stats;          // "48.0 KHZ STEREO · 20 MS BUFFERED · +3 PPM · 0 GAPS" while live
    std::uint32_t selected = 0; // vector button shown pressed (0 Off, 1-8 A-H)
    bool followed = false;      // controlling source while following: the row shows "FOLLOWED"
};

[[nodiscard]] RowView make_row(const SourceInput& in);

// ---- OBS-wide part: settings popover and footer ------------------------------------------------

struct GlobalInput {
    bool companion_present = false;     // patient_zero_follow_present answered
    bool companion_state = false;       // patient_zero_follow_state answered (companion from M9 on)
    bool settings_supported = false;    // patient_zero_follow_settings_get answered (R9 companion)
    bool follow_on = false;             // global FollowTransport
    bool split_on = false;              // global FollowSplit
    bool obs_split_ready = false;       // OBS profile: Advanced output, standard recording, manual splitting
    std::uint8_t transport = 0;         // controlling source's transport: 0 unknown, 1 stopped, 2 playing
    bool recording = false;             // obs_frontend_recording_active
    bool owned = false;                 // companion started the running recording
    bool start_pending = false;
    bool stop_pending = false;          // stop requested, OBS has not reported it yet
    bool blocked = false;               // no restart until Cubase is seen stopped
    bool conflict = false;              // sources in Program disagree about the transport
    bool holding_unknown = false;       // owned take held while the transport is unknown
    std::uint32_t stop_hold_left_ms = 0;  // nonzero while the stop hold runs
};

struct SettingsView {
    bool follow_on = false;
    bool follow_enabled = false;
    bool split_on = false;
    bool split_enabled = false;  // only while following
    std::string help;            // one line under the switches
    Tone help_tone = Tone::mute;
    bool gear_dot = false;       // red dot on the gear while following
};

struct FooterView {
    std::string cubase;          // PLAYING / STOPPED / UNKNOWN
    Tone cubase_tone = Tone::mute;
    std::string rec;             // OBS recording readout
    Tone rec_tone = Tone::mute;
    bool rec_pulse = false;
};

[[nodiscard]] SettingsView make_settings(const GlobalInput& in);
[[nodiscard]] FooterView make_footer(const GlobalInput& in);

struct ListView {
    std::vector<RowView> rows;   // same order as the input
    std::string count;           // "SOURCES · 3"
    std::string hearing;         // "1 HEARING"
    std::string empty;           // shown instead of rows when there is no source
    SettingsView settings;
    FooterView footer;
};

[[nodiscard]] ListView make_list(const std::vector<SourceInput>& sources, const GlobalInput& in);

// "A".."H" for 1-8, "Off" for anything else (button captions).
[[nodiscard]] const char* vector_name(std::uint32_t route) noexcept;

}  // namespace sb::panel
