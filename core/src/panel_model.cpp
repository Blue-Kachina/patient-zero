// SPDX-License-Identifier: MIT
#include "sb/panel_model.hpp"

#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <utility>

namespace sb::panel {

namespace {

constexpr const char* kDash = "\u2013";  // en dash: no vector
constexpr const char* kDot = " \u00B7 ";  // middle dot separator

struct Code {
    const char* text;
    Status status;
};
constexpr Code kCodes[] = {
    {"INACTIVE", Status::inactive}, {"OFF", Status::off},       {"WAIT", Status::wait},
    {"BUSY", Status::busy},         {"PRIME", Status::prime},   {"LIVE", Status::live},
    {"QUIET", Status::quiet},       {"MODE", Status::mode},     {"FORMAT", Status::format},
    {"VERSION", Status::version},   {"ACCESS", Status::access}, {"STALE", Status::stale},
    {"RATE", Status::rate},
};

std::string format(const char* fmt, ...) {
    char b[256];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    return b;
}

void receiver(const PanelInput& in, PanelView& v) {
    const bool assigned = in.route >= 1 && in.route <= 8;
    const char* name = vector_name(in.route);
    v.selected = assigned ? in.route : 0;
    v.grid_enabled = in.status != Status::none;
    v.big = assigned && in.status != Status::none ? name : kDash;
    v.big_tone = Tone::ink;
    auto set = [&v](const char* label, Tone tone, bool pulse, std::string msg) {
        v.status_label = label;
        v.status_tone = tone;
        v.status_pulse = pulse;
        v.message = std::move(msg);
    };
    switch (in.status) {
        case Status::none:
            set("NO SOURCE", Tone::mute, false, "Add a Patient Zero audio source to a scene.");
            v.big_tone = Tone::mute;
            break;
        case Status::inactive:
            set("INACTIVE", Tone::mute, false, "This source isn\u2019t in any scene that\u2019s showing.");
            v.big_tone = Tone::mute;
            break;
        case Status::off:
            set("OFF", Tone::mute, false, "Choose the vector your Cubase track sends on.");
            v.big = kDash;
            v.big_tone = Tone::mute;
            break;
        case Status::wait: set("WAITING", Tone::ink, true, format("Waiting for a sender on %s.", name)); break;
        case Status::busy:
            set("VECTOR IN USE", Tone::red, false,
                format("%s is already captured by another source. Use that source, or pick another vector.", name));
            v.big_tone = Tone::mute;
            v.big_struck = true;
            v.tag = "IN USE";
            break;
        case Status::prime: set("CONNECTING", Tone::ink, true, format("Connected to %s. Filling the buffer.", name)); break;
        case Status::live:
            set("HEARING", Tone::red, true, format("Capturing vector %s from Cubase.", name));
            v.big_tone = Tone::red;
            v.stats = format("%.1f KHZ STEREO%s%u MS BUFFERED%s%+.0f PPM%s%llu GAPS", in.input_rate / 1000.0, kDot,
                             in.buffered_frames / 48u, kDot, in.correction_ppm, kDot,
                             static_cast<unsigned long long>(in.gaps));
            break;
        case Status::quiet: set("CONNECTED", Tone::ink, false, format("Connected to %s. Waiting for playback.", name)); break;
        case Status::mode:
            set("SENDER PAUSED", Tone::ink, false,
                format("The sender on %s is bypassed, prefetching or exporting offline.", name));
            break;
        case Status::format:
            set("FIX OBS AUDIO", Tone::amber, false,
                in.host_rate ? format("Set OBS audio to 44.1 or 48 kHz stereo. It\u2019s at %.1f kHz, %u channels now.",
                                      in.host_rate / 1000.0, in.host_channels)
                             : std::string("Set OBS audio to 44.1 or 48 kHz stereo."));
            break;
        case Status::version:
            set("UPDATE NEEDED", Tone::amber, false,
                format("The sender on %s is a different Patient Zero version. Install the matching pair.", name));
            break;
        case Status::access:
            set("ACCESS DENIED", Tone::amber, false,
                "Run OBS and Cubase as the same Windows user, both elevated or neither.");
            break;
        case Status::stale: set("RECONNECTING", Tone::amber, true, format("The sender on %s stopped responding.", name)); break;
        case Status::rate:
            set("RATE NOT SUPPORTED", Tone::amber, false,
                format("The sender on %s runs at an unsupported rate. Use 44.1, 48 or 96 kHz.", name));
            break;
        case Status::unknown:
            set("UNAVAILABLE", Tone::amber, false, "This source reports a state this panel doesn\u2019t know. Update the panel.");
            break;
    }
}

void follow(const PanelInput& in, PanelView& v) {
    if (in.status == Status::none) return;  // nothing to follow; strip stays empty
    if (!in.companion_present) {
        v.switch_on = false;
        v.switch_enabled = false;
        v.hint = "INSTALL PATIENT ZERO FOLLOW TO USE THIS";
        return;
    }
    v.switch_enabled = true;
    v.switch_on = in.follow_on;
    v.split_visible = in.split_supported;
    v.split_on = in.split_supported && in.split_on;
    v.split_enabled = in.split_supported && in.follow_on;
    if (v.split_enabled && v.split_on && !in.obs_split_ready) {
        v.split_note = "OBS WON\u2019T SPLIT \u00B7 SETTINGS \u203A OUTPUT \u203A RECORDING: ADVANCED, SPLIT ONLY MANUALLY";
        v.split_note_tone = Tone::amber;
    }
    switch (in.transport) {
        case 2: v.cubase = "PLAYING"; v.cubase_tone = Tone::ink; break;
        case 1: v.cubase = "STOPPED"; v.cubase_tone = Tone::ink; break;
        default: v.cubase = "UNKNOWN"; v.cubase_tone = Tone::amber; break;
    }
    auto rec = [&v](const char* text, Tone tone, bool pulse = false) {
        v.rec = text;
        v.rec_tone = tone;
        v.rec_pulse = pulse;
    };
    if (!in.follow_on) {
        v.cubase_tone = in.transport == 0 ? Tone::mute : Tone::ink;
        rec("NOT FOLLOWING", Tone::mute);
        return;
    }
    if (!in.companion_state) {
        // Companion from before M9: it follows, but cannot tell whose take is running.
        if (in.recording) rec("REC", Tone::ink);
        else rec("READY \u00B7 STARTS ON PLAY", Tone::ink);
        return;
    }
    if (in.conflict) {
        rec("TWO SOURCES FOLLOW \u00B7 NONE ACTS", Tone::amber);
        return;
    }
    // A recording that runs while our start is still pending is our take: OBS reports it one
    // companion tick before the companion marks it owned (trial M9 on 33.1.0-beta1).
    if (in.recording && (in.owned || in.start_pending)) {
        if (in.stop_pending) {
            rec("REC \u00B7 STOPPING", Tone::red);
        } else if (in.holding_unknown || in.transport == 0) {
            rec("REC \u00B7 HOLDING", Tone::amber, true);
        } else if (in.stop_hold_left_ms > 0) {
            v.rec = format("REC \u00B7 STOPS IN %.1f S", in.stop_hold_left_ms / 1000.0);
            v.rec_tone = Tone::red;
        } else {
            rec("REC \u00B7 STARTED BY PATIENT ZERO", Tone::red, true);
            if (in.transport == 2) v.cubase_tone = Tone::red;
        }
        return;
    }
    if (in.recording) {
        rec("REC \u00B7 YOURS, LEFT RUNNING", Tone::ink);
        return;
    }
    if (in.start_pending) {
        rec("REC \u00B7 STARTING", Tone::red, true);
        return;
    }
    if (in.blocked) {
        rec("WAITING FOR STOP", Tone::ink);
        return;
    }
    rec("READY \u00B7 STARTS ON PLAY", Tone::ink);
}

}  // namespace

Status parse_status(const char* code) noexcept {
    if (!code) return Status::unknown;
    for (const Code& c : kCodes) {
        if (std::strcmp(c.text, code) == 0) return c.status;
    }
    return Status::unknown;
}

const char* vector_name(std::uint32_t route) noexcept {
    static const char* names[] = {"Off", "A", "B", "C", "D", "E", "F", "G", "H"};
    return route <= 8 ? names[route] : names[0];
}

PanelView make_view(const PanelInput& in) {
    PanelView v;
    receiver(in, v);
    follow(in, v);
    return v;
}

}  // namespace sb::panel
