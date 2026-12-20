// SPDX-License-Identifier: MIT
// sb-receive: runs the receiver engine (the same code the OBS source uses) against a verifying
// sink instead of libobs (docs/08 M3a). Checks the output grid and the counter content.
//   sb-receive --route A --seconds 10 --json --test-tag T
// Scripted control (ms after start, -1 = never):
//   --deactivate-at-ms X --reactivate-at-ms Y   --route-change-at-ms X --route-to B
//   --host-rate HZ (reported host mix rate; 44100 exercises FORMAT)  --stall-at-ms X --stall-ms D
// M5: --src runs the product converter (libsamplerate) with drift correction. Content is then
// measured, not compared bit-for-bit: the stereo-id tones (L 997 Hz, R 1499 Hz, -20 dBFS) are
// analysed per second of output ("tone" events) and the converter/controller state is reported.
// M8: every change of the derived transport (docs/12) prints a "transport" line with the local QPC
// at observation; compare with sb-publish's "transport" line for edge-to-observation latency.
#include <cmath>
#include <cstring>
#include <string>

#include "common.hpp"
#include "sb/playout.hpp"
#include "sb/signals.hpp"
#include "sb/src_converter.hpp"
#include "sb/win/receiver.hpp"

#include <algorithm>
#include <vector>

using namespace sb;
using sbtool::JsonLine;

namespace {

class VerifySink final : public win::ReceiverSink {
public:
    explicit VerifySink(std::uint32_t host_rate) : host_rate_(host_rate) {}
    // --src: record output (preallocated; the worker thread never allocates) instead of checking
    // the exact counter.
    void record_mode(std::size_t frames) {
        rec_l.reserve(frames);
        rec_r.reserve(frames);
        record_ = true;
    }
    std::vector<float> rec_l, rec_r;
    std::uint64_t now_ns() noexcept override { return ticks_to_ns(win::qpc_now(), freq_); }
    bool host_format(std::uint32_t& rate, std::uint32_t& ch) noexcept override {
        rate = host_rate_;
        ch = 2;
        return true;
    }
    // --trace-submits: (call time, stamp, stalled) per submission, preallocated, dumped at exit.
    struct TraceItem { std::uint64_t at_ns, ts; bool stalled; };
    std::vector<TraceItem> trace;
    void submit(const float* l, const float* r, std::uint32_t frames, std::uint64_t ts) noexcept override {
        const bool stalling = stall_ns_ != 0;
        if (trace.size() < trace.capacity()) trace.push_back({now_ns(), ts, stalling});
        if (stall_ns_) {  // simulated host stall inside the submission call
            // High-resolution waitable timer: the stall lasts what was asked for, independent of
            // the system timer resolution (a Sleep(1) loop overshot by up to 15.6 ms).
            const std::uint64_t until = now_ns() + stall_ns_;
            stall_ns_ = 0;
            HANDLE t = ::CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
            while (t && now_ns() < until) {
                LARGE_INTEGER due;
                due.QuadPart = -static_cast<LONGLONG>((until - now_ns() + 99) / 100);
                if (!::SetWaitableTimer(t, &due, 0, nullptr, nullptr, FALSE)) break;
                ::WaitForSingleObject(t, 1000);
            }
            if (t) ::CloseHandle(t);
            while (now_ns() < until) ::Sleep(0);
        }
        ++blocks;
        if (frames != rx::kQuantum) ++bad_size;
        if (have_prev_) {
            if (ts <= prev_ts_) ++nonmonotonic;
            else if (ts != prev_ts_ + rx::kTickNs) ++grid_jumps;
        }
        prev_ts_ = ts;
        have_prev_ = true;
        if (record_) {
            for (std::uint32_t i = 0; i < frames && rec_l.size() < rec_l.capacity(); ++i) {
                rec_l.push_back(l[i]);
                rec_r.push_back(r[i]);
                if (l[i] != 0.0f || r[i] != 0.0f) {
                    ++audio_frames;
                    if (first_audio_ns == 0) first_audio_ns = now_ns();
                } else {
                    ++silent_frames;
                }
            }
            return;
        }
        for (std::uint32_t i = 0; i < frames; ++i) {
            const bool silent = l[i] == 0.0f && r[i] == 0.0f && !std::signbit(r[i]);
            if (silent) {
                ++silent_frames;
                if (in_audio_) { in_audio_ = false; ++dropouts; }
                continue;
            }
            ++audio_frames;
            const float lv = l[i];
            const bool shape_ok = lv >= 0.0f && lv < 16777216.0f && std::floor(lv) == lv && r[i] == -lv;
            if (!shape_ok) {
                if (std::fabs(r[i]) == std::fabs(lv) && lv != 0.0f) ++lr_swaps;
                ++mismatches;
                in_audio_ = false;
                continue;
            }
            const auto v = static_cast<std::uint32_t>(lv);
            if (in_audio_ && v != next_) {
                ++mismatches;  // repeat, skip or reorder inside one span
            } else if (!in_audio_) {
                ++span_starts;
                if (span_first_n < span_first.size()) {
                    span_first[span_first_n] = v;
                    span_last_before[span_first_n] = (next_ - 1) & 0xFFFFFF;
                    ++span_first_n;
                }
                if (first_audio_ns == 0) first_audio_ns = now_ns();
            }
            in_audio_ = true;
            next_ = (v + 1) & 0xFFFFFF;
        }
    }
    void arm_stall(std::uint64_t ns) { stall_ns_ = ns; }

    std::uint64_t blocks = 0, bad_size = 0, nonmonotonic = 0, grid_jumps = 0;
    std::uint64_t audio_frames = 0, silent_frames = 0, mismatches = 0, lr_swaps = 0, dropouts = 0, span_starts = 0;
    std::uint64_t first_audio_ns = 0;
    // Counter value at the start of each span, and the value last played before it (M6 T18).
    std::array<std::uint32_t, 8> span_first{}, span_last_before{};
    std::size_t span_first_n = 0;

private:
    std::uint64_t freq_ = win::qpc_frequency();
    std::uint32_t host_rate_;
    std::uint64_t prev_ts_ = 0;
    bool have_prev_ = false, in_audio_ = false, record_ = false;
    std::uint32_t next_ = 0;
    volatile std::uint64_t stall_ns_ = 0;
};

// Flat-top-windowed amplitude of one frequency at 48 kHz over x[from, from + n). Flat-top keeps
// the level exact (< 0.01 dB) when the tone sits a fraction of a bin off, as it does while the
// drift controller is correcting (500 ppm moves 1499 Hz by 0.75 Hz); sidelobes are below -90 dB.
double amplitude(const std::vector<float>& x, std::size_t from, std::size_t n, double hz) {
    double re = 0, im = 0, ws = 0;
    for (std::size_t i = 0; i < n; ++i) {
        const double t = 2 * 3.141592653589793 * static_cast<double>(i) / static_cast<double>(n - 1);
        const double w = 0.21557895 - 0.41663158 * std::cos(t) + 0.277263158 * std::cos(2 * t) -
                         0.083578947 * std::cos(3 * t) + 0.006947368 * std::cos(4 * t);
        const double ph = 2 * 3.141592653589793 * hz * static_cast<double>(from + i) / 48000.0;
        re += w * x[from + i] * std::cos(ph);
        im += w * x[from + i] * std::sin(ph);
        ws += w;
    }
    return 2.0 * std::sqrt(re * re + im * im) / ws;
}
double to_db(double a) { return 20.0 * std::log10(std::max(a, 1e-12)); }

void emit_snapshot(const char* event, const win::RxSnapshot& s, std::uint64_t t_ms = 0) {
    JsonLine(event).u("t_ms", t_ms).str("status", win::to_code(s.status)).u("route", s.route).b("active", s.active)
        .u("buffered", s.buffered_frames).u("writer_pid", s.writer_pid).u("faults", s.faults).u("gaps", s.gaps).str("text", win::describe(s)).emit();
}

}  // namespace

int main(int argc, char** argv) {
    sbtool::Args a(argc, argv);
    std::string s;
    std::uint32_t route = 0, route_to = 0;
    if (!a.value("--route", s) || !win::parse_route_letter(s, route)) {
        std::fprintf(stderr, "sb-receive: --route A..H required\n");
        return 2;
    }
    double seconds = 10;
    std::uint64_t host_rate = 48000, stall_at = ~0ull, stall_ms = 0;
    std::uint64_t deact = ~0ull, react = ~0ull, rchange = ~0ull;
    std::wstring tag;
    if (!a.dbl("--seconds", seconds) || !a.u64("--host-rate", host_rate) || !a.u64("--deactivate-at-ms", deact) ||
        !a.u64("--reactivate-at-ms", react) || !a.u64("--route-change-at-ms", rchange) ||
        !a.u64("--stall-at-ms", stall_at) || !a.u64("--stall-ms", stall_ms)) {
        std::fprintf(stderr, "sb-receive: bad numeric option\n");
        return 2;
    }
    if (a.value("--route-to", s) && !win::parse_route_letter(s, route_to)) return 2;
    // M6: --route-script "ms:L,ms:L,..." (L = A..H or Off), applied in order.
    std::vector<std::pair<std::uint64_t, std::uint32_t>> script;
    if (a.value("--route-script", s)) {
        std::size_t p = 0;
        while (p < s.size()) {
            const std::size_t q = s.find(',', p);
            const std::string item = s.substr(p, q == std::string::npos ? std::string::npos : q - p);
            const std::size_t c = item.find(':');
            if (c == std::string::npos) return 2;
            std::uint32_t r = 0;
            const std::string l = item.substr(c + 1);
            if (l != "Off" && !win::parse_route_letter(l, r)) return 2;
            script.emplace_back(std::strtoull(item.substr(0, c).c_str(), nullptr, 10), r);
            if (q == std::string::npos) break;
            p = q + 1;
        }
    }
    std::size_t script_next = 0;
    const bool trace_submits = a.flag("--trace-submits");
    // M6: --cpu-every-ms N emits {"event":"cpu"} with this process's cycle count every N ms
    // (QueryProcessCycleTime: cycle-accurate, unlike the 15.6 ms tick of process times).
    std::uint64_t cpu_every = 0, cpu_next = 0;
    if (!a.u64("--cpu-every-ms", cpu_every)) return 2;
    if (a.value("--test-tag", s)) tag = sbtool::widen(s);
    const bool use_src = a.flag("--src");
    // M6: expected tone pair (L = F, R = F + 502) and other routes' tones to check for cross-talk.
    double tone_hz = 997.0;
    if (!a.dbl("--tone-hz", tone_hz) || tone_hz <= 0 || tone_hz > 15000) return 2;
    std::vector<double> others;
    if (a.value("--other-hz", s)) {
        std::size_t p = 0;
        while (p < s.size()) {
            const std::size_t q = s.find(',', p);
            others.push_back(std::atof(s.substr(p, q == std::string::npos ? std::string::npos : q - p).c_str()));
            if (q == std::string::npos) break;
            p = q + 1;
        }
    }
    (void)a.flag("--json");
    if (a.leftovers(s)) {
        std::fprintf(stderr, "sb-receive: unknown argument %s\n", s.c_str());
        return 2;
    }

    win::Waiter waiter;
    sbtool::install_ctrl_handler(waiter);
    VerifySink sink(static_cast<std::uint32_t>(host_rate));
    if (trace_submits) sink.trace.reserve(4096);
    rx::SrcConverter converter;
    if (use_src) {
        if (!converter.ok()) return 4;
        sink.record_mode(static_cast<std::size_t>((seconds + 1.0) * 48000.0));
    }
    win::ReceiverEngine engine(sink, {tag, use_src ? &converter : nullptr});
    if (!engine.start()) return 4;
    const std::uint64_t t0 = sink.now_ns();
    engine.set_route(route);
    engine.set_active(true);
    JsonLine("starting").u("pid", ::GetCurrentProcessId()).u("route", route).u("host_rate", host_rate).emit();

    win::RxStatus last = win::RxStatus::inactive;
    std::uint8_t last_transport = 0;
    std::uint64_t last_transport_count = 0, transport_changes = 0;
    std::vector<std::pair<double, double>> live_ppm;  // (s since start, correction) while LIVE
    live_ppm.reserve(static_cast<std::size_t>(seconds * 200.0) + 16);
    bool did_deact = false, did_react = false, did_change = false, did_stall = false;
    std::uint64_t stop_ns = 0, max_stop_us = 0;
    while (!waiter.stop_requested()) {
        const std::uint64_t ms = (sink.now_ns() - t0) / 1'000'000;
        if (static_cast<double>(ms) >= seconds * 1000.0) break;
        if (!did_deact && ms >= deact) { engine.set_active(false); did_deact = true; JsonLine("deactivate").emit(); }
        if (!did_react && ms >= react) { engine.set_active(true); did_react = true; JsonLine("reactivate").emit(); }
        if (!did_change && ms >= rchange) { engine.set_route(route_to); did_change = true; JsonLine("route_change").u("to", route_to).emit(); }
        while (script_next < script.size() && ms >= script[script_next].first) {
            engine.set_route(script[script_next].second);
            JsonLine("route_change").u("to", script[script_next].second).u("at_ms", ms).emit();
            ++script_next;
        }
        if (cpu_every && ms >= cpu_next) {
            ULONG64 cycles = 0;
            ::QueryProcessCycleTime(::GetCurrentProcess(), &cycles);
            JsonLine("cpu").u("t_ms", ms).u("cycles", cycles).emit();
            cpu_next = ms + cpu_every;
        }
        if (!did_stall && ms >= stall_at) { sink.arm_stall(stall_ms * 1'000'000); did_stall = true; JsonLine("host_stall").u("ms", stall_ms).emit(); }
        for (char line[192]; engine.pop_log_line(line, sizeof line);) JsonLine("log").u("t_ms", ms).str("line", line).emit();
        const win::RxSnapshot snap = engine.snapshot();
        if (snap.status == win::RxStatus::live && snap.converting && live_ppm.size() < live_ppm.capacity()) {
            live_ppm.emplace_back(static_cast<double>(ms) / 1000.0, snap.correction_ppm);
        }
        if (snap.status != last) {
            emit_snapshot("status", snap, ms);
            last = snap.status;
        }
        if (snap.transport != last_transport || snap.transport_count != last_transport_count) {
            JsonLine("transport").u("t_ms", ms).str("state", win::transport_text(snap))
                .u("count", snap.transport_count).u("age_ms", snap.transport_age_ms)
                .u("qpc", win::qpc_now()).u("malformed", snap.transport_malformed).emit();
            last_transport = snap.transport;
            last_transport_count = snap.transport_count;
            ++transport_changes;
        }
        waiter.wait_ns(5'000'000);
    }
    const win::RxSnapshot fin = engine.snapshot();
    stop_ns = sink.now_ns();
    engine.stop();
    max_stop_us = (sink.now_ns() - stop_ns) / 1000;
    const win::RxSnapshot s2 = engine.snapshot();

    JsonLine("summary").u("route", route).str("final_status", win::to_code(fin.status))
        .u("transport_changes", transport_changes).u("transport_malformed", fin.transport_malformed)
        .u("blocks", sink.blocks).u("bad_size", sink.bad_size).u("nonmonotonic", sink.nonmonotonic)
        .u("grid_jumps", sink.grid_jumps).u("audio_frames", sink.audio_frames).u("silent_frames", sink.silent_frames)
        .u("mismatches", sink.mismatches).u("lr_swaps", sink.lr_swaps).u("dropouts", sink.dropouts)
        .u("span_starts", sink.span_starts)
        .f("first_audio_ms", sink.first_audio_ns ? static_cast<double>(sink.first_audio_ns - t0) / 1e6 : -1.0)
        .u("submissions", fin.submissions).u("audio_blocks", fin.audio_blocks).u("silent_blocks", fin.silent_blocks)
        .u("partial_blocks", fin.partial_blocks).u("gaps", fin.gaps).u("gap_frames", fin.gap_frames)
        .u("stale_records", fin.stale_records).u("starvations", fin.starvations).u("quiet_drains", fin.quiet_drains)
        .u("overruns", fin.overruns).u("attaches", fin.attaches).u("detaches", fin.detaches)
        .u("lease_busy", fin.lease_busy).u("faults", fin.faults).u("timing_discontinuities", fin.timing_discontinuities)
        .u("catch_up_blocks", fin.catch_up_blocks).u("ipc_drop_delta", fin.ipc_drop_delta)
        .u("buffered", fin.buffered_frames).u("late_p50_us", fin.late_p50_us).u("late_p95_us", fin.late_p95_us)
        .u("late_p99_us", fin.late_p99_us).u("late_max_us", fin.late_max_us).u("submit_max_us", fin.submit_max_us)
        .u("stop_us", max_stop_us).str("status_after_stop", win::to_code(s2.status))
        .u("input_rate", fin.input_rate).b("converting", fin.converting).f("correction_ppm", fin.correction_ppm)
        .u("depth_min", fin.depth_min).u("depth_max", fin.depth_max).u("tail_pads", fin.tail_pads)
        .u("suspected_starvations", fin.suspected_starvations).u("suspected_in_catch_up", fin.suspected_in_catch_up).u("convert_faults", fin.convert_faults)
        .u("fade_outs", fin.fade_outs).u("fade_ins", fin.fade_ins).str("last_error", win::to_code(fin.last_error))
        .u("logged_transitions", fin.logged_transitions).u("suppressed_logs", fin.suppressed_logs)
        .str("details", win::describe_details(fin)).emit();
    for (std::size_t i = 0; i + 1 < sink.trace.size(); ++i) {
        // Only the interesting neighbourhood: a stall, or a gap between calls of >= 15 ms.
        const auto& c = sink.trace[i];
        const auto& n = sink.trace[i + 1];
        if (c.stalled || n.at_ns - c.at_ns >= 15'000'000 || (i > 0 && sink.trace[i - 1].stalled) ||
            (i > 1 && sink.trace[i - 2].stalled)) {
            JsonLine("submit_trace").u("i", i).f("at_ms", (c.at_ns - sink.trace[0].at_ns) / 1e6)
                .f("ts_ms", (static_cast<double>(c.ts) - static_cast<double>(sink.trace[0].ts)) / 1e6)
                .b("stalled", c.stalled).f("next_gap_ms", (n.at_ns - c.at_ns) / 1e6).emit();
        }
    }
    for (std::size_t i = 0; i < sink.span_first_n; ++i) {
        JsonLine("span").u("index", i).u("first_value", sink.span_first[i])
            .u("last_value_before", sink.span_last_before[i]).emit();
    }
    if (use_src) {
        // Correction while LIVE: mean over the last 30 s of LIVE samples, and the extremes.
        double sum = 0, umin = 0, umax = 0;
        std::size_t n = 0;
        const double t_end = live_ppm.empty() ? 0.0 : live_ppm.back().first;
        for (const auto& [t, u] : live_ppm) {
            umin = std::min(umin, u);
            umax = std::max(umax, u);
            if (t >= t_end - 30.0) { sum += u; ++n; }
        }
        JsonLine("correction").u("samples", live_ppm.size()).f("live_seconds", t_end)
            .f("mean_last30_ppm", n ? sum / static_cast<double>(n) : 0.0).f("min_ppm", umin).f("max_ppm", umax).emit();
        // Per-second stereo-id analysis of the recorded output, whole seconds strictly inside the
        // audio (the first second and the second before the sender stopped are excluded).
        std::size_t start = 0;
        while (start < sink.rec_l.size() && sink.rec_l[start] == 0.0f && sink.rec_r[start] == 0.0f) ++start;
        std::size_t end = sink.rec_l.size();
        while (end > start && sink.rec_l[end - 1] == 0.0f && sink.rec_r[end - 1] == 0.0f) --end;
        double lmin = 1e9, lmax = -1e9, rmin = 1e9, rmax = -1e9, leak = -400, foreign = -400, zero_runs = 0;
        const double lf = tone_hz, rf = tone_hz + 502.0;
        std::uint64_t windows = 0;
        for (std::size_t w = start + 48000; w + 2 * 48000 <= end; w += 48000) {
            const double l997 = to_db(amplitude(sink.rec_l, w, 12000, lf) / 0.1);  // 0.25 s per second
            const double r1499 = to_db(amplitude(sink.rec_r, w, 12000, rf) / 0.1);
            const double lx = to_db(amplitude(sink.rec_l, w, 12000, rf) / 0.1) - l997;  // dBc
            const double rx_ = to_db(amplitude(sink.rec_r, w, 12000, lf) / 0.1) - r1499;
            double win_foreign = -400.0, dom_hz = lf, dom_db = l997;
            for (double f : others) {  // other routes' tones (both channels), relative to our own
                const double fl = to_db(amplitude(sink.rec_l, w, 12000, f) / 0.1);
                const double fr = to_db(amplitude(sink.rec_r, w, 12000, f) / 0.1);
                win_foreign = std::max({win_foreign, fl - l997, fr - r1499});
                if (fl > dom_db) { dom_db = fl; dom_hz = f; }
            }
            foreign = std::max(foreign, win_foreign);
            std::size_t run = 0, worst_run = 0;
            for (std::size_t i = w; i < w + 48000; ++i) {
                run = (sink.rec_l[i] == 0.0f && sink.rec_r[i] == 0.0f) ? run + 1 : 0;
                worst_run = std::max(worst_run, run);
            }
            if (worst_run >= 48) ++zero_runs;  // a >= 1 ms digital-silence hole inside a tone = dropout
            JsonLine("tone").u("window", windows).f("t_s", static_cast<double>(w - start) / 48000.0)
                .f("left_db", l997).f("right_db", r1499).f("dominant_hz", dom_hz).f("dominant_db", dom_db)
                .f("foreign_dbc", win_foreign)
                .f("left_leak_db", lx).f("right_leak_db", rx_).u("longest_zero_run", worst_run).emit();
            lmin = std::min(lmin, l997); lmax = std::max(lmax, l997);
            rmin = std::min(rmin, r1499); rmax = std::max(rmax, r1499);
            leak = std::max({leak, lx, rx_});
            ++windows;
        }
        JsonLine("tone_summary").u("windows", windows).f("left_min_db", lmin).f("left_max_db", lmax)
            .f("right_min_db", rmin).f("right_max_db", rmax).f("worst_other_tone_dbc", leak)
            .f("worst_foreign_dbc", others.empty() ? -400.0 : foreign).f("tone_hz", tone_hz)
            .u("windows_with_dropout", static_cast<std::uint64_t>(zero_runs)).emit();
    }
    return 0;
}
