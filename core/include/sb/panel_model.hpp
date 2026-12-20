// SPDX-License-Identifier: MIT
// OBS panel view model (docs/13, decision R7). Pure mapping from what the panel can read through
// public OBS interfaces (the source's status and transport procs, the companion's state proc,
// the frontend recording state) to the words, tones and letters the Specimen panel shows.
// No OS calls, no Qt, no libobs: the panel DLL fills PanelInput and paints PanelView.
// Words follow the design canvas boards "OBS · panel dock (R7)", "OBS receiver states" and
// "OBS transport follow states".
#pragma once

#include <cstdint>
#include <string>

namespace sb::panel {

// Receiver status codes as the source's patient_zero_status proc reports them (sb::win::to_code).
enum class Status : std::uint8_t {
    none,  // no Patient Zero source to show
    inactive, off, wait, busy, prime, live, quiet, mode, format, version, access, stale, rate,
    unknown,  // a code this panel does not know (newer source module)
};
// "LIVE" -> Status::live. nullptr or an unrecognised code -> Status::unknown.
[[nodiscard]] Status parse_status(const char* code) noexcept;

enum class Tone : std::uint8_t { mute, ink, red, amber };

struct PanelInput {
    // Receiver (patient_zero_status).
    Status status = Status::none;
    std::uint32_t route = 0;            // 0 Off, 1-8 A-H (the persisted setting)
    std::uint32_t input_rate = 0;       // sender rate in Hz while live
    std::uint32_t buffered_frames = 0;  // at 48 kHz
    double correction_ppm = 0.0;
    std::uint64_t gaps = 0;
    std::uint32_t host_rate = 0;        // OBS mix (obs_get_audio_info) for the FORMAT message
    std::uint32_t host_channels = 0;
    // Transport follow (patient_zero_transport, the companion, the frontend).
    std::uint8_t transport = 0;         // 0 unknown, 1 stopped, 2 playing
    bool follow_on = false;             // this source's follow_transport setting
    bool companion_present = false;     // patient_zero_follow_present answered
    bool companion_state = false;       // patient_zero_follow_state answered (companion from M9 on)
    bool recording = false;             // obs_frontend_recording_active
    bool owned = false;                 // companion started the running recording
    bool start_pending = false;
    bool stop_pending = false;          // stop requested, OBS has not reported it yet
    bool blocked = false;               // no restart until Cubase is seen stopped
    bool conflict = false;              // two or more active sources follow
    bool holding_unknown = false;       // owned take held while the transport is unknown
    std::uint32_t stop_hold_left_ms = 0;  // nonzero while the stop hold runs
    // R8 split on replay.
    bool split_supported = false;       // the source's proc reports "split" (source from R8 on)
    bool split_on = false;              // this source's follow_split setting
    bool obs_split_ready = false;       // OBS profile: Advanced output, standard recording, manual splitting
};

struct PanelView {
    // Receiver area.
    std::string big;            // "A".."H", or "–" (U+2013) when Off or no source
    Tone big_tone = Tone::mute;
    bool big_struck = false;    // vector in use by another source
    std::string tag;            // "IN USE" or empty
    std::string message;        // one or two sentences under the letter
    std::string status_label;   // upper case, for the status line
    Tone status_tone = Tone::mute;
    bool status_pulse = false;  // work in progress or live audio
    std::string stats;          // "48.0 KHZ STEREO · 20 MS BUFFERED · +3 PPM · 0 GAPS" while live
    std::uint32_t selected = 0; // grid button to show pressed (0 Off, 1-8 A-H)
    bool grid_enabled = false;  // false when there is no source
    // Follow strip.
    bool switch_on = false;
    bool switch_enabled = false;
    std::string hint;           // shown instead of the readouts when the companion is missing
    std::string cubase;         // PLAYING / STOPPED / UNKNOWN
    Tone cubase_tone = Tone::mute;
    std::string rec;            // OBS recording readout
    Tone rec_tone = Tone::mute;
    bool rec_pulse = false;
    // R8: "New file each time Cubase plays", under the follow switch.
    bool split_visible = false;
    bool split_enabled = false; // only while following
    bool split_on = false;
    std::string split_note;     // OBS not set up for manual splitting; empty otherwise
    Tone split_note_tone = Tone::mute;
};

[[nodiscard]] PanelView make_view(const PanelInput& in);

// "A".."H" for 1-8, "Off" for anything else (button captions).
[[nodiscard]] const char* vector_name(std::uint32_t route) noexcept;

}  // namespace sb::panel
