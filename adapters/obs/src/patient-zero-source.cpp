/*
Patient Zero for OBS (Otitis Media)
SPDX-License-Identifier: GPL-2.0-or-later

This program is free software; you can redistribute it and/or modify it under the terms of the
GNU General Public License as published by the Free Software Foundation; either version 2 of the
License, or (at your option) any later version. See LICENSE.

Native libobs audio input (docs/05). One ReceiverEngine per source instance, no process-wide
audio state. Host callbacks never block on IPC: they only copy settings into the engine's atomic
control word. The engine worker owns the lease, the view and every obs_source_output_audio call.
*/
#include "patient-zero-source.hpp"

#include <util/platform.h>

#include <atomic>
#include <cstdint>
#include <exception>
#include <new>
#include <string>

#include <plugin-support.h>

#include "sb/src_converter.hpp"
#include "sb/win/receiver.hpp"

namespace {

// Host-backed sink. Arrays are copied synchronously by libobs 31.1.1
// (obs_source_output_audio -> process_audio -> copy_audio_data), so stack/member buffers are fine.
class ObsSink final : public sb::win::ReceiverSink {
public:
    explicit ObsSink(obs_source_t* source) : source_(source) {}
    std::uint64_t now_ns() noexcept override { return os_gettime_ns(); }
    bool host_format(std::uint32_t& rate, std::uint32_t& channels) noexcept override {
        obs_audio_info oai{};
        if (!obs_get_audio_info(&oai)) {
            rate = 0;
            channels = 0;
            return false;
        }
        rate = oai.samples_per_sec;
        channels = oai.speakers == SPEAKERS_STEREO ? 2u : static_cast<std::uint32_t>(oai.speakers);
        return true;
    }
    void submit(const float* left, const float* right, std::uint32_t frames, std::uint64_t ts) noexcept override {
        obs_source_audio packet{};
        packet.data[0] = reinterpret_cast<const uint8_t*>(left);
        packet.data[1] = reinterpret_cast<const uint8_t*>(right);
        packet.frames = frames;
        packet.samples_per_sec = 48000;
        packet.format = AUDIO_FORMAT_FLOAT_PLANAR;
        packet.speakers = SPEAKERS_STEREO;
        packet.timestamp = ts;
        obs_source_output_audio(source_, &packet);
    }

private:
    obs_source_t* source_;  // borrowed for the object's lifetime (create -> destroy)
};

struct PatientZeroSource {
    obs_source_t* source;
    ObsSink sink;
    // One persistent stereo converter per source (docs/06), created here off the audio path and
    // destroyed after the engine's worker has been joined (member order).
    sb::rx::SrcConverter converter;
    sb::win::ReceiverEngine engine;
    std::atomic<bool> follow{false};  // follow_transport setting (M8); read by the companion's proc call
    std::atomic<bool> split{false};   // follow_split setting (M8); read by the companion's proc call

    explicit PatientZeroSource(obs_source_t* s)
        : source(s), sink(s), engine(sink, sb::win::ReceiverEngine::Config{{}, &converter}) {}
};

std::uint32_t valid_route(long long v) noexcept { return v >= 0 && v <= 8 ? static_cast<std::uint32_t>(v) : 0u; }

const char* sb_get_name(void*) { return obs_module_text("PatientZero"); }

void sb_get_defaults(obs_data_t* settings) {
    obs_data_set_default_int(settings, SB_OBS_SETTING_ROUTE, 0);
    obs_data_set_default_bool(settings, SB_OBS_SETTING_FOLLOW, false);
    obs_data_set_default_bool(settings, SB_OBS_SETTING_FOLLOW_SPLIT, false);
}

// True when the optional companion module has registered its global proc (docs/12).
bool follow_companion_present() noexcept {
    calldata_t cd;
    calldata_init(&cd);
    const bool found = proc_handler_call(obs_get_proc_handler(), SB_OBS_FOLLOW_PRESENT_PROC, &cd);
    const bool present = found && calldata_bool(&cd, "present");
    calldata_free(&cd);
    return present;
}

void sb_update(void* data, obs_data_t* settings) {
    try {
        auto* self = static_cast<PatientZeroSource*>(data);
        if (!self) return;
        // Invalid values are treated as Off. Copy only; never map, block or join here.
        self->engine.set_route(valid_route(obs_data_get_int(settings, SB_OBS_SETTING_ROUTE)));
        self->follow.store(obs_data_get_bool(settings, SB_OBS_SETTING_FOLLOW), std::memory_order_relaxed);
        self->split.store(obs_data_get_bool(settings, SB_OBS_SETTING_FOLLOW_SPLIT), std::memory_order_relaxed);
    } catch (...) {
    }
}

void sb_status_proc(void* data, calldata_t* cd) {
    auto* self = static_cast<PatientZeroSource*>(data);
    if (!self) return;
    const sb::win::RxSnapshot s = self->engine.snapshot();
    calldata_set_string(cd, "status", sb::win::to_code(s.status));
    calldata_set_string(cd, "text", sb::win::describe(s).c_str());
    calldata_set_int(cd, "route", s.route);
    calldata_set_bool(cd, "active", s.active);
    calldata_set_int(cd, "buffered", s.buffered_frames);
    calldata_set_int(cd, "writer_pid", s.writer_pid);
    calldata_set_int(cd, "submissions", static_cast<long long>(s.submissions));
    calldata_set_int(cd, "audio_blocks", static_cast<long long>(s.audio_blocks));
    calldata_set_int(cd, "silent_blocks", static_cast<long long>(s.silent_blocks));
    calldata_set_int(cd, "gaps", static_cast<long long>(s.gaps));
    calldata_set_int(cd, "starvations", static_cast<long long>(s.starvations));
    calldata_set_int(cd, "overruns", static_cast<long long>(s.overruns));
    calldata_set_int(cd, "timing_discontinuities", static_cast<long long>(s.timing_discontinuities));
    calldata_set_int(cd, "attaches", static_cast<long long>(s.attaches));
    calldata_set_int(cd, "lease_busy", static_cast<long long>(s.lease_busy));
    calldata_set_int(cd, "late_p99_us", static_cast<long long>(s.late_p99_us));
    calldata_set_int(cd, "late_max_us", static_cast<long long>(s.late_max_us));
    calldata_set_int(cd, "submit_max_us", static_cast<long long>(s.submit_max_us));
    calldata_set_int(cd, "input_rate", s.input_rate);
    calldata_set_float(cd, "correction_ppm", s.correction_ppm);
    calldata_set_int(cd, "depth_min", s.depth_min);
    calldata_set_int(cd, "depth_max", s.depth_max);
    calldata_set_int(cd, "tail_pads", static_cast<long long>(s.tail_pads));
    calldata_set_int(cd, "suspected_starvations", static_cast<long long>(s.suspected_starvations));
    calldata_set_int(cd, "convert_faults", static_cast<long long>(s.convert_faults));
}

// M8 (docs/12): atomics only, safe from any thread. state: 0 unknown, 1 stopped, 2 playing.
void sb_transport_proc(void* data, calldata_t* cd) {
    auto* self = static_cast<PatientZeroSource*>(data);
    if (!self) return;
    const sb::win::RxSnapshot s = self->engine.snapshot();
    calldata_set_int(cd, "state", s.transport);
    calldata_set_int(cd, "count", static_cast<long long>(s.transport_count));
    calldata_set_int(cd, "age_ms", s.transport_age_ms);
    calldata_set_bool(cd, "follow", self->follow.load(std::memory_order_relaxed));
    calldata_set_bool(cd, "split", self->split.load(std::memory_order_relaxed));
}

void* sb_create(obs_data_t* settings, obs_source_t* source) {
    try {
        auto* self = new (std::nothrow) PatientZeroSource(source);
        if (!self) return nullptr;
        if (!self->converter.ok()) {
            obs_log(LOG_WARNING, "rate converter could not be created (error %d)", self->converter.last_error());
            delete self;
            return nullptr;
        }
        if (!self->engine.start()) {
            delete self;
            return nullptr;
        }
        proc_handler_t* ph = obs_source_get_proc_handler(source);
        proc_handler_add(ph,
                         "void patient_zero_status(out string status, out string text, out int route, out bool active,"
                         " out int buffered, out int writer_pid, out int submissions, out int audio_blocks,"
                         " out int silent_blocks, out int gaps, out int starvations, out int overruns,"
                         " out int timing_discontinuities, out int attaches, out int lease_busy,"
                         " out int late_p99_us, out int late_max_us, out int submit_max_us,"
                         " out int input_rate, out float correction_ppm, out int depth_min, out int depth_max,"
                         " out int tail_pads, out int suspected_starvations, out int convert_faults)",
                         sb_status_proc, self);
        proc_handler_add(ph, "void patient_zero_transport(out int state, out int count, out int age_ms, out bool follow, out bool split)",
                         sb_transport_proc, self);
        sb_update(self, settings);  // starts inactive until activate
        obs_log(LOG_INFO, "source created (output vector %d, converter %s)", static_cast<int>(self->engine.desired_route()),
                self->converter.name());
        return self;
    } catch (...) {
        return nullptr;
    }
}

void sb_destroy(void* data) {
    auto* self = static_cast<PatientZeroSource*>(data);
    if (!self) return;
    try {
        const std::uint64_t t0 = os_gettime_ns();
        self->engine.stop();  // signal and join; no application lock held here (libobs 31.1.1)
        const std::uint64_t us = (os_gettime_ns() - t0) / 1000;
        obs_log(LOG_INFO, "source destroyed (worker joined in %llu us)", static_cast<unsigned long long>(us));
    } catch (...) {
    }
    delete self;
}

void sb_activate(void* data) {
    if (auto* self = static_cast<PatientZeroSource*>(data)) self->engine.set_active(true);
}
void sb_deactivate(void* data) {
    if (auto* self = static_cast<PatientZeroSource*>(data)) self->engine.set_active(false);
}

bool sb_refresh(obs_properties_t* props, obs_property_t*, void* data) {
    auto* self = static_cast<PatientZeroSource*>(data);
    obs_property_t* status = obs_properties_get(props, "status");
    if (!self || !status) return false;
    const sb::win::RxSnapshot snap = self->engine.snapshot();
    const std::string text = sb::win::describe(snap) + "\nTransport: " + sb::win::transport_text(snap);
    obs_property_set_description(status, text.c_str());  // plain text, never a format string
    if (obs_property_t* details = obs_properties_get(props, "details")) {
        obs_property_set_description(details, sb::win::describe_details(snap).c_str());
    }
    return true;
}

// Graphics thread, once per frame: writes the engine's queued, throttled transition lines
// (M6). Keeps all logging I/O off the receiver worker, whose timing it would disturb.
void sb_video_tick(void* data, float) {
    auto* self = static_cast<PatientZeroSource*>(data);
    if (!self) return;
    for (char line[192]; self->engine.pop_log_line(line, sizeof line);) {
        obs_log(LOG_INFO, "[%s] %s", obs_source_get_name(self->source), line);  // name: the user's own label
    }
}

obs_properties_t* sb_get_properties(void* data) {
    try {
        obs_properties_t* props = obs_properties_create();
        obs_property_t* list = obs_properties_add_list(props, SB_OBS_SETTING_ROUTE, obs_module_text("OutputVector"),
                                                       OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT);
        obs_property_list_add_int(list, obs_module_text("Off"), 0);
        static const char* letters[] = {"A", "B", "C", "D", "E", "F", "G", "H"};
        for (int i = 0; i < 8; ++i) obs_property_list_add_int(list, letters[i], i + 1);
        std::string text = obs_module_text("StatusUnavailable");
        std::string details;
        if (auto* self = static_cast<PatientZeroSource*>(data)) {
            const sb::win::RxSnapshot snap = self->engine.snapshot();
            text = sb::win::describe(snap) + "\nTransport: " + sb::win::transport_text(snap);
            details = sb::win::describe_details(snap);
        }
        // M8: opt-in per source; usable only with the separately installed companion module.
        obs_property_t* follow = obs_properties_add_bool(props, SB_OBS_SETTING_FOLLOW, obs_module_text("FollowTransport"));
        obs_property_t* split = obs_properties_add_bool(props, SB_OBS_SETTING_FOLLOW_SPLIT, obs_module_text("FollowSplit"));
        obs_property_set_long_description(split, obs_module_text("FollowSplitHint"));
        if (!follow_companion_present()) {
            obs_property_set_enabled(follow, false);
            obs_property_set_enabled(split, false);
            obs_property_t* hint = obs_properties_add_text(props, "follow_hint", obs_module_text("FollowMissing"), OBS_TEXT_INFO);
            obs_property_text_set_info_type(hint, OBS_TEXT_INFO_NORMAL);
        }
        obs_property_t* status = obs_properties_add_text(props, "status", text.c_str(), OBS_TEXT_INFO);
        obs_property_text_set_info_type(status, OBS_TEXT_INFO_NORMAL);
        if (!details.empty()) {
            obs_property_t* d = obs_properties_add_text(props, "details", details.c_str(), OBS_TEXT_INFO);
            obs_property_text_set_info_type(d, OBS_TEXT_INFO_NORMAL);
        }
        obs_properties_add_button(props, "refresh", obs_module_text("Refresh"), sb_refresh);
        return props;
    } catch (...) {
        return nullptr;
    }
}

}  // namespace

extern "C" void sb_obs_register_source(void) {
    static obs_source_info info{};  // zero-initialized, alive for the module lifetime
    info.id = SB_OBS_SOURCE_ID;
    info.type = OBS_SOURCE_TYPE_INPUT;
    info.output_flags = OBS_SOURCE_AUDIO | OBS_SOURCE_DO_NOT_DUPLICATE;
    info.video_tick = sb_video_tick;
    info.get_name = sb_get_name;
    info.create = sb_create;
    info.destroy = sb_destroy;
    info.get_defaults = sb_get_defaults;
    info.get_properties = sb_get_properties;
    info.update = sb_update;
    info.activate = sb_activate;
    info.deactivate = sb_deactivate;
    info.icon_type = OBS_ICON_TYPE_AUDIO_INPUT;
    obs_register_source(&info);
}
