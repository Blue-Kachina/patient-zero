// SPDX-License-Identifier: MIT
// Fake-clock receiver harness (docs/08 M5, docs/09 T13/T14). Mirrors verification/clock_model.py:
// one tick per 10 ms, input visible in whole producer blocks with -2.5..+1.5 ms observation jitter
// (fixed seed; the C++ sequence differs from Python's, as verification/README allows), injected
// producer drift in ppm, controller gain/bounds/slew from sb/drift.hpp. Drives the real Playout
// (and therefore the real converter) instead of counting ideal frames. Adds fault injection for
// T14: marked record loss, scheduler pauses with the engine's catch-up rule, producer clock steps,
// and a route replacement.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <random>
#include <string>
#include <vector>

#include "sb/playout.hpp"

namespace sbsim {

struct Pause {
    std::uint64_t at_tick;  // the scheduler misses `ticks` deadlines starting here
    std::uint32_t ticks;
};

struct Config {
    std::uint32_t fs = 48000, block = 128;
    double ppm = 0.0;
    std::uint32_t seconds = 120;
    bool feedback = true;
    double loss = 0.0;                    // probability a producer block is lost (marked gap)
    std::vector<Pause> pauses;            // scheduler pauses
    std::uint64_t step_at_tick = 0;       // producer clock step (0 = none)
    std::int64_t step_frames = 0;         // + = burst of extra frames, - = frames withheld
    std::uint64_t route_switch_tick = 0;  // 0 = none; replaces the source (DC +0.25 -> DC -0.25)
    bool dc_signal = false;               // DC signal instead of the 1/64 sine (route test)
    std::uint32_t series_every = 0;       // record a time-series sample every N ticks (0 = none)
    std::uint64_t seed = 731;
};

struct Sample {
    std::uint64_t tick;
    std::uint32_t depth;
    double u, e;
};

struct Result {
    Config cfg;
    bool reached_streaming = false;
    std::uint32_t depth_min = 0xFFFFFFFFu, depth_max = 0;  // pre-pop depth while streaming
    std::uint64_t faults = 0;  // starvations + suspected starvations + overruns + convert faults
    double mean_last30_ppm = 0.0, u_min = 0.0, u_max = 0.0;
    bool any_nonfinite = false;
    std::uint64_t gaps_injected = 0, catch_up_renders = 0, timing_discontinuities = 0, input_overruns = 0;
    float max_after_switch = -1e30f;  // route test: largest output sample after the replacement
    sb::rx::PlayoutStats stats;
    std::vector<Sample> series;
};

inline void fill(std::vector<float>& buf, std::uint64_t first, std::uint32_t n, const Config& c, bool second_route) {
    buf.resize(std::size_t{n} * 2);
    for (std::uint32_t i = 0; i < n; ++i) {
        float v;
        if (c.dc_signal) v = second_route ? -0.25f : 0.25f;
        else v = 0.1f * static_cast<float>(std::sin(2.0 * 3.141592653589793 * static_cast<double>(first + i) / 64.0));
        buf[std::size_t{i} * 2] = v;
        buf[std::size_t{i} * 2 + 1] = c.dc_signal ? v : 0.0f;
    }
}

inline Result run(const Config& c, sb::rx::Converter* conv) {
    using namespace sb::rx;
    Result res;
    res.cfg = c;
    Playout p;
    if (!p.configure(conv, c.fs)) return res;
    p.set_feedback(c.feedback);
    std::mt19937_64 rng(c.seed);
    std::uniform_real_distribution<double> jitter(-0.0025, 0.0015);
    std::uniform_real_distribution<double> unit(0.0, 1.0);
    std::vector<float> in, l(kQuantum), r(kQuantum);
    std::uint64_t sent = 0;          // producer frames made visible so far
    std::uint64_t produced_mark = 0; // absolute producer frame index (signal phase)
    bool active = false, switched = false;
    std::vector<double> last30;
    const std::uint64_t ticks = std::uint64_t{c.seconds} * 100;
    std::uint64_t skip_until = 0;    // scheduler paused: no turn until this tick
    std::uint32_t pending_catch_up = 0;
    const std::uint32_t max_in = max_input_frames_per_tick(c.fs);
    for (std::uint64_t tick = 1; tick <= ticks; ++tick) {
        const double visible = static_cast<double>(tick) / 100.0 + jitter(rng);
        double ideal = visible * c.fs * (1.0 + c.ppm / 1e6);
        if (c.step_at_tick && tick >= c.step_at_tick) ideal += static_cast<double>(c.step_frames);
        if (ideal < 0) ideal = 0;
        const auto total = static_cast<std::uint64_t>(std::floor(ideal / c.block)) * c.block;
        // Scheduler pause: the receiver does not run; the producer keeps going.
        bool paused_now = false;
        for (const Pause& pz : c.pauses) {
            if (tick == pz.at_tick) {
                skip_until = tick + pz.ticks;
                pending_catch_up = pz.ticks;
            }
        }
        if (tick < skip_until) paused_now = true;
        if (paused_now) continue;
        const std::uint64_t now = tick * kTickNs;
        if (pending_catch_up > kMaxSubmissionsPerTurn - 1) {
            // Beyond the catch-up bound: discard backlog, skip to live, re-anchor (timing break).
            p.discontinuity(BreakReason::timing);
            ++res.timing_discontinuities;
            sent = std::max(sent, total);
            produced_mark = sent;
            pending_catch_up = 0;
            continue;
        }
        if (c.route_switch_tick && tick == c.route_switch_tick) {
            p.discontinuity(BreakReason::route_change);
            switched = true;
        }
        // Read available input once.
        bool any = false;
        if (total > sent) {
            std::uint64_t n = total - sent;
            if (n > max_in) {
                // Live backlog beyond 100 ms: overrun, skip to live and re-prime.
                p.discontinuity(BreakReason::overrun);
                ++res.input_overruns;
                sent = total;
                produced_mark = total;
                n = 0;
            }
            // Producer blocks; a lost block is a marked gap: end the span before the next one.
            std::uint64_t at = sent;
            std::uint64_t run_start = at, run_len = 0;
            auto flush = [&] {
                if (!run_len) return;
                fill(in, run_start, static_cast<std::uint32_t>(run_len), c, switched);
                if (p.push(in.data(), static_cast<std::uint32_t>(run_len), now)) any = true;
                run_len = 0;
            };
            while (n > 0) {
                const std::uint64_t b = std::min<std::uint64_t>(c.block, n);
                if (c.loss > 0 && unit(rng) < c.loss) {
                    flush();
                    p.discontinuity(BreakReason::gap);
                    ++res.gaps_injected;
                    at += b;
                    run_start = at;
                } else {
                    if (!run_len) run_start = at;
                    run_len += b;
                    at += b;
                }
                n -= b;
            }
            flush();
            sent = std::max(sent, total);
            produced_mark = sent;
        }
        const std::uint32_t renders = 1 + pending_catch_up;
        pending_catch_up = 0;
        for (std::uint32_t k = 0; k < renders; ++k) {
            p.render(l.data(), r.data(), any && k == 0, now, k == 0);
            if (k > 0) ++res.catch_up_renders;
            const TickSample& ts = p.last_tick();
            if (ts.mode == PlayMode::streaming || p.stats().audio_blocks > 0) active = true;
            for (std::uint32_t i = 0; i < kQuantum; ++i) {
                if (!std::isfinite(l[i]) || !std::isfinite(r[i])) res.any_nonfinite = true;
                if (switched) res.max_after_switch = std::max({res.max_after_switch, l[i], r[i]});
            }
            if (k == 0 && active && tick > ticks - 3000) last30.push_back(ts.correction_ppm);
            if (k == 0 && c.series_every && tick % c.series_every == 0) {
                res.series.push_back({tick, ts.depth_before_pop, ts.correction_ppm, ts.filtered_error});
            }
            res.u_min = std::min(res.u_min, ts.correction_ppm);
            res.u_max = std::max(res.u_max, ts.correction_ppm);
        }
    }
    (void)produced_mark;
    res.stats = p.stats();
    res.reached_streaming = active;
    res.depth_min = res.stats.depth_min;
    res.depth_max = res.stats.depth_max;
    res.faults = res.stats.starvations + res.stats.suspected_starvations + res.stats.convert_faults + res.input_overruns +
                 (res.stats.overruns);
    if (!last30.empty()) {
        double s = 0;
        for (double v : last30) s += v;
        res.mean_last30_ppm = s / static_cast<double>(last30.size());
    }
    return res;
}

inline std::string to_json(const Result& r, const char* engine) {
    char b[768];
    std::snprintf(b, sizeof b,
                  "{\"engine\":\"%s\",\"hz\":%u,\"block\":%u,\"ppm\":%.0f,\"sec\":%u,\"feedback\":%s,\"streaming\":%s,"
                  "\"min_pre\":%u,\"max_pre\":%u,\"faults\":%llu,\"starvations\":%llu,\"suspected\":%llu,\"overruns\":%llu,"
                  "\"mean_last_30s_ppm\":%.2f,\"u_min\":%.2f,\"u_max\":%.2f,\"clamp_ticks\":0,\"tail_pads\":%llu,"
                  "\"convert_calls\":%llu,\"gaps_injected\":%llu,\"catch_up\":%llu,\"timing_disc\":%llu,\"input_overruns\":%llu}",
                  engine, r.cfg.fs, r.cfg.block, r.cfg.ppm, r.cfg.seconds, r.cfg.feedback ? "true" : "false",
                  r.reached_streaming ? "true" : "false", r.depth_min == 0xFFFFFFFFu ? 0u : r.depth_min, r.depth_max,
                  static_cast<unsigned long long>(r.faults), static_cast<unsigned long long>(r.stats.starvations),
                  static_cast<unsigned long long>(r.stats.suspected_starvations),
                  static_cast<unsigned long long>(r.stats.overruns + r.input_overruns), r.mean_last30_ppm, r.u_min, r.u_max,
                  static_cast<unsigned long long>(r.stats.tail_pads), static_cast<unsigned long long>(r.stats.convert_calls),
                  static_cast<unsigned long long>(r.gaps_injected), static_cast<unsigned long long>(r.catch_up_renders),
                  static_cast<unsigned long long>(r.timing_discontinuities),
                  static_cast<unsigned long long>(r.input_overruns));
    return b;
}

}  // namespace sbsim
