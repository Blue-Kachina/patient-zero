/*
Patient Zero Follow for OBS (Otitis Media)
SPDX-License-Identifier: GPL-2.0-or-later

This program is free software; you can redistribute it and/or modify it under the terms of the
GNU General Public License as published by the Free Software Foundation; either version 2 of the
License, or (at your option) any later version. See LICENSE.

Optional companion module (docs/12, decision R6). Starts and stops the local OBS recording with
the Cubase transport reported by the Patient Zero sources in Program. R9 (docs/15): "follow" and
"split" are OBS-wide settings owned here, stored in OBS's user config, and one controlling source
is chosen by sb::follow::ControllerChooser.
Installed separately from patient-zero-obs; never streams, never touches the replay buffer or
the virtual camera, never stops a recording the user started.

Threads: source_create signals (any thread) and frontend events (UI thread) only record facts
under a mutex; the tick callback (graphics thread) runs sb::follow::TransportFollow and queues
obs_frontend_recording_start/stop/split_file onto the UI thread. Nothing here runs on an audio
thread.
*/
#include <obs-frontend-api.h>
#include <obs-module.h>
#include <util/config-file.h>
#include <util/platform.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <new>
#include <string>
#include <vector>

#include "patient-zero-source.hpp"
#include "sb/transport_follow.hpp"

OBS_DECLARE_MODULE()

namespace {

constexpr const char* kTag = "[patient-zero-follow]";

struct State {
    std::mutex mu;                             // guards sources and events
    std::vector<obs_weak_source_t*> sources;   // weak refs to patient_zero_audio_v1 sources
    std::vector<int> events;                   // kEv* below
    sb::follow::TransportFollow machine;       // graphics thread only
    sb::follow::ControllerChooser chooser;     // graphics thread only
    bool initial_checked = false;              // graphics thread only
    std::uint64_t published_key = 0;           // graphics thread only
};

// Facts queued for the tick: frontend events and split results from the UI thread.
enum : int { kEvStopped = 0, kEvStarted = 1, kEvSplitOk = 2, kEvSplitRefused = 3 };

State* g = nullptr;
std::atomic<bool> g_exiting{false};
std::atomic<int> g_tasks{0};  // queued UI tasks not yet run

// M9 (docs/13): the machine's state as one word, written by the tick and read by the
// patient_zero_follow_state proc from any thread (the OBS panel's UI timer). Bits 0-6 are flags,
// bits 32-63 the stop hold left in ms. 0 = nothing known yet.
enum : std::uint64_t {
    kViewRecording = 1u << 0, kViewOwned = 1u << 1, kViewStartPending = 1u << 2, kViewStopPending = 1u << 3,
    kViewBlocked = 1u << 4, kViewConflict = 1u << 5, kViewUnknownHold = 1u << 6,
};
std::atomic<std::uint64_t> g_view{0};

// R9: OBS-wide settings. The atomics are read by the tick; the config is written under g_cfg_mu.
std::atomic<bool> g_follow{false};
std::atomic<bool> g_split{false};
std::mutex g_cfg_mu;
// UUID of the controlling source, for the state proc (the dock marks that row). Guarded.
std::mutex g_ctl_mu;
char g_ctl[64] = {};

void present_proc(void*, calldata_t* cd) { calldata_set_bool(cd, "present", true); }

void settings_get_proc(void*, calldata_t* cd) {
    calldata_set_bool(cd, "follow", g_follow.load());
    calldata_set_bool(cd, "split", g_split.load());
    calldata_set_int(cd, "version", SB_OBS_FOLLOW_SETTINGS_VERSION);
}

// Any thread; the dock calls it from the UI thread. Stores the values and saves the user config.
void settings_set_proc(void*, calldata_t* cd) {
    if (!g || g_exiting.load()) return;
    const bool follow = calldata_bool(cd, "follow");
    const bool split = calldata_bool(cd, "split");
    std::lock_guard<std::mutex> lock(g_cfg_mu);
    const bool changed = follow != g_follow.load() || split != g_split.load();
    g_follow.store(follow);
    g_split.store(split);
    if (!changed) return;
    if (config_t* cfg = obs_frontend_get_user_config()) {
        config_set_bool(cfg, SB_OBS_FOLLOW_CONFIG_SECTION, SB_OBS_FOLLOW_CONFIG_FOLLOW, follow);
        config_set_bool(cfg, SB_OBS_FOLLOW_CONFIG_SECTION, SB_OBS_FOLLOW_CONFIG_SPLIT, split);
        config_save_safe(cfg, "tmp", nullptr);
    }
    blog(LOG_INFO, "%s follow settings: follow=%s split=%s", kTag, follow ? "on" : "off", split ? "on" : "off");
}

void load_settings() {
    config_t* cfg = obs_frontend_get_user_config();
    if (!cfg) return;
    config_set_default_bool(cfg, SB_OBS_FOLLOW_CONFIG_SECTION, SB_OBS_FOLLOW_CONFIG_FOLLOW, false);
    config_set_default_bool(cfg, SB_OBS_FOLLOW_CONFIG_SECTION, SB_OBS_FOLLOW_CONFIG_SPLIT, false);
    g_follow.store(config_get_bool(cfg, SB_OBS_FOLLOW_CONFIG_SECTION, SB_OBS_FOLLOW_CONFIG_FOLLOW));
    g_split.store(config_get_bool(cfg, SB_OBS_FOLLOW_CONFIG_SECTION, SB_OBS_FOLLOW_CONFIG_SPLIT));
}

void state_proc(void*, calldata_t* cd) {
    const std::uint64_t v = g_view.load(std::memory_order_acquire);
    calldata_set_bool(cd, "recording", (v & kViewRecording) != 0);
    calldata_set_bool(cd, "owned", (v & kViewOwned) != 0);
    calldata_set_bool(cd, "start_pending", (v & kViewStartPending) != 0);
    calldata_set_bool(cd, "stop_pending", (v & kViewStopPending) != 0);
    calldata_set_bool(cd, "blocked", (v & kViewBlocked) != 0);
    calldata_set_bool(cd, "conflict", (v & kViewConflict) != 0);
    calldata_set_bool(cd, "holding_unknown", (v & kViewUnknownHold) != 0);
    calldata_set_int(cd, "stop_hold_left_ms", static_cast<long long>(v >> 32));
    char ctl[sizeof(g_ctl)];
    {
        std::lock_guard<std::mutex> lock(g_ctl_mu);
        std::memcpy(ctl, g_ctl, sizeof(ctl));
    }
    calldata_set_string(cd, "controller", ctl);
}

void publish_controller(const char* uuid) {
    std::lock_guard<std::mutex> lock(g_ctl_mu);
    std::memset(g_ctl, 0, sizeof(g_ctl));
    for (std::size_t i = 0; uuid && uuid[i] && i + 1 < sizeof(g_ctl); ++i) g_ctl[i] = uuid[i];
}

// FNV-1a 64 of the source UUID: a stable nonzero key per source for the chooser.
std::uint64_t key_of(const char* uuid) {
    std::uint64_t h = 1469598103934665603ull;
    for (const char* p = uuid ? uuid : ""; *p; ++p) {
        h ^= static_cast<unsigned char>(*p);
        h *= 1099511628211ull;
    }
    return h ? h : 1;
}

void publish_view(const sb::follow::TransportFollow& m, sb::follow::Control control, std::uint64_t now) {
    const std::uint64_t left_ms = m.stop_hold_left_ns(now) / 1'000'000;
    std::uint64_t v = (left_ms > 0xFFFFFFFFull ? 0xFFFFFFFFull : left_ms) << 32;
    if (m.recording()) v |= kViewRecording;
    if (m.owned()) v |= kViewOwned;
    if (m.start_pending()) v |= kViewStartPending;
    if (m.stop_pending()) v |= kViewStopPending;
    if (m.blocked()) v |= kViewBlocked;
    if (control == sb::follow::Control::conflict) v |= kViewConflict;
    if (m.in_unknown_hold()) v |= kViewUnknownHold;
    g_view.store(v, std::memory_order_release);
}

bool is_patient_zero(obs_source_t* s) {
    const char* id = s ? obs_source_get_id(s) : nullptr;
    return id && std::strcmp(id, SB_OBS_SOURCE_ID) == 0;
}

void track(obs_source_t* s) {
    if (!g || !is_patient_zero(s)) return;
    obs_weak_source_t* w = obs_source_get_weak_source(s);
    std::lock_guard<std::mutex> lock(g->mu);
    for (obs_weak_source_t* x : g->sources) {
        if (obs_weak_source_references_source(x, s)) {
            obs_weak_source_release(w);
            return;
        }
    }
    g->sources.push_back(w);
}

void on_source_create(void*, calldata_t* cd) { track(static_cast<obs_source_t*>(calldata_ptr(cd, "source"))); }

bool enum_existing(void*, obs_source_t* s) {
    track(s);
    return true;
}

void on_frontend_event(enum obs_frontend_event ev, void*) {
    if (!g) return;
    switch (ev) {
        case OBS_FRONTEND_EVENT_RECORDING_STARTED:
        case OBS_FRONTEND_EVENT_RECORDING_STOPPED: {
            std::lock_guard<std::mutex> lock(g->mu);
            g->events.push_back(ev == OBS_FRONTEND_EVENT_RECORDING_STARTED ? kEvStarted : kEvStopped);
            break;
        }
        case OBS_FRONTEND_EVENT_EXIT:
        case OBS_FRONTEND_EVENT_SCRIPTING_SHUTDOWN: g_exiting.store(true); break;
        default: break;
    }
}

// UI thread. Re-checks the recording state so a request that crossed a user action is a no-op.
void ui_start(void*) {
    if (!g_exiting.load() && !obs_frontend_recording_active()) obs_frontend_recording_start();
    g_tasks.fetch_sub(1);
}
void ui_stop(void*) {
    if (!g_exiting.load() && obs_frontend_recording_active()) obs_frontend_recording_stop();
    g_tasks.fetch_sub(1);
}
// Splits only a running recording. OBS refuses when manual file splitting is off in
// Settings > Output > Recording; the result goes back to the tick, which logs a refusal once.
void ui_split(void*) {
    if (!g_exiting.load() && obs_frontend_recording_active()) {
        const bool ok = obs_frontend_recording_split_file();
        if (g) {
            std::lock_guard<std::mutex> lock(g->mu);
            g->events.push_back(ok ? kEvSplitOk : kEvSplitRefused);
        }
    }
    g_tasks.fetch_sub(1);
}
void ui_noop(void*) {}

struct Seen {
    std::string name;
    std::string uuid;
    sb::follow::Candidate c;
};

// Reads the transport of every tracked source in Program; prunes destroyed ones. The candidates
// are sorted by source name so the chooser's "first" is stable.
sb::follow::FollowInput gather(std::uint64_t now) {
    sb::follow::FollowInput in;
    in.now_ns = now;
    std::vector<Seen> seen;
    {
        std::lock_guard<std::mutex> lock(g->mu);
        for (std::size_t i = 0; i < g->sources.size();) {
            obs_source_t* s = obs_weak_source_get_source(g->sources[i]);
            if (!s) {
                obs_weak_source_release(g->sources[i]);
                g->sources.erase(g->sources.begin() + static_cast<std::ptrdiff_t>(i));
                continue;
            }
            if (obs_source_active(s)) {
                calldata_t cd;
                calldata_init(&cd);
                if (proc_handler_call(obs_source_get_proc_handler(s), "patient_zero_transport", &cd)) {
                    Seen x;
                    const char* nm = obs_source_get_name(s);
                    const char* id = obs_source_get_uuid(s);
                    x.name = nm ? nm : "";
                    x.uuid = id ? id : "";
                    x.c.key = key_of(id);
                    const long long st = calldata_int(&cd, "state");
                    x.c.snapshot.state = st == 2   ? sb::follow::Transport::playing
                                         : st == 1 ? sb::follow::Transport::stopped
                                                   : sb::follow::Transport::unknown;
                    x.c.snapshot.count = static_cast<std::uint64_t>(calldata_int(&cd, "count"));
                    x.c.snapshot.age_ms = static_cast<std::uint32_t>(calldata_int(&cd, "age_ms"));
                    seen.push_back(std::move(x));
                }
                calldata_free(&cd);
            }
            obs_source_release(s);
            ++i;
        }
    }
    std::sort(seen.begin(), seen.end(), [](const Seen& l, const Seen& r) {
        return l.name != r.name ? l.name < r.name : l.uuid < r.uuid;
    });
    std::vector<sb::follow::Candidate> list;
    list.reserve(seen.size());
    for (const Seen& x : seen) list.push_back(x.c);
    const sb::follow::Choice c = g->chooser.choose(g_follow.load(), list.data(), list.size(), now);
    in.control = c.control;
    in.snapshot = c.snapshot;
    in.split_on_replay = g_split.load();
    in.controller_epoch = c.epoch;
    if (c.key != g->published_key) {
        g->published_key = c.key;
        const char* uuid = nullptr;
        for (const Seen& x : seen)
            if (x.c.key == c.key) uuid = x.uuid.c_str();
        publish_controller(uuid);
    }
    return in;
}

void on_tick(void*, float) {
    if (!g || g_exiting.load()) return;
    if (!g->initial_checked) {
        g->initial_checked = true;
        g->machine.assume_recording(obs_frontend_recording_active());  // a running take is the user's
    }
    std::vector<int> events;
    {
        std::lock_guard<std::mutex> lock(g->mu);
        events.swap(g->events);
    }
    for (int e : events) {
        switch (e) {
            case kEvStarted: g->machine.on_recording_started(); break;
            case kEvStopped: g->machine.on_recording_stopped(); break;
            case kEvSplitOk: g->machine.on_split_result(true); break;
            case kEvSplitRefused: g->machine.on_split_result(false); break;
            default: break;
        }
    }
    const std::uint64_t now = os_gettime_ns();
    const sb::follow::FollowInput in = gather(now);
    const sb::follow::Decision d = g->machine.tick(in);
    publish_view(g->machine, in.control, now);
    if (d.reason != sb::follow::Reason::none) blog(LOG_INFO, "%s follow: %s", kTag, sb::follow::to_string(d.reason));
    if (d.action == sb::follow::Action::start) {
        g_tasks.fetch_add(1);
        obs_queue_task(OBS_TASK_UI, ui_start, nullptr, false);
    } else if (d.action == sb::follow::Action::stop) {
        g_tasks.fetch_add(1);
        obs_queue_task(OBS_TASK_UI, ui_stop, nullptr, false);
    } else if (d.action == sb::follow::Action::split) {
        g_tasks.fetch_add(1);
        obs_queue_task(OBS_TASK_UI, ui_split, nullptr, false);
    }
}

}  // namespace

extern "C" const char* obs_module_name(void) { return "Patient Zero Follow"; }
extern "C" const char* obs_module_description(void) {
    return "Starts and stops the OBS recording with the Cubase transport reported by Patient Zero.";
}

extern "C" bool obs_module_load(void) {
    g = new (std::nothrow) State();
    if (!g) return false;
    proc_handler_add(obs_get_proc_handler(), "void " SB_OBS_FOLLOW_PRESENT_PROC "(out bool present)", present_proc,
                     nullptr);
    proc_handler_add(obs_get_proc_handler(),
                     "void " SB_OBS_FOLLOW_STATE_PROC "(out bool recording, out bool owned, out bool start_pending,"
                     " out bool stop_pending, out bool blocked, out bool conflict, out bool holding_unknown,"
                     " out int stop_hold_left_ms, out string controller)",
                     state_proc, nullptr);
    load_settings();
    proc_handler_add(obs_get_proc_handler(),
                     "void " SB_OBS_FOLLOW_SETTINGS_GET_PROC "(out bool follow, out bool split, out int version)",
                     settings_get_proc, nullptr);
    proc_handler_add(obs_get_proc_handler(),
                     "void " SB_OBS_FOLLOW_SETTINGS_SET_PROC "(in bool follow, in bool split)", settings_set_proc,
                     nullptr);
    signal_handler_connect(obs_get_signal_handler(), "source_create", on_source_create, nullptr);
    obs_enum_sources(enum_existing, nullptr);
    obs_frontend_add_event_callback(on_frontend_event, nullptr);
    obs_add_tick_callback(on_tick, nullptr);
    blog(LOG_INFO, "%s loaded (built against libobs API %d.%d.%d, runtime %s); follow=%s split=%s", kTag,
         LIBOBS_API_MAJOR_VER, LIBOBS_API_MINOR_VER, LIBOBS_API_PATCH_VER, obs_get_version_string(),
         g_follow.load() ? "on" : "off", g_split.load() ? "on" : "off");
    return true;
}

extern "C" void obs_module_unload(void) {
    g_exiting.store(true);
    obs_remove_tick_callback(on_tick, nullptr);
    obs_frontend_remove_event_callback(on_frontend_event, nullptr);
    signal_handler_disconnect(obs_get_signal_handler(), "source_create", on_source_create, nullptr);
    // No queued task may run after this DLL is gone: flush the UI queue if one is outstanding.
    // A waiting UI task runs inline when unload is already on the UI thread (docs/12 open
    // question 4: verified only by reading; the isolated OBS trial checks it).
    if (g_tasks.load() > 0) obs_queue_task(OBS_TASK_UI, ui_noop, nullptr, true);
    if (g) {
        std::lock_guard<std::mutex> lock(g->mu);
        for (obs_weak_source_t* w : g->sources) obs_weak_source_release(w);
        g->sources.clear();
    }
    delete g;
    g = nullptr;
    g_view.store(0, std::memory_order_release);
    publish_controller(nullptr);
    // The global procs cannot be removed in libobs 31.1.1 (no proc_handler_remove). They only set
    // out parameters (the set proc returns at once when g is gone) and are reachable through the global handler, which libobs destroys after
    // modules unload; no source exists by then to ask for it.
    blog(LOG_INFO, "%s unloaded", kTag);
}
