// SPDX-License-Identifier: MIT
// sb-consume: standalone SBIPC 1.0 test reader (docs/08 M2). Verifies pre-SRC frames,
// sequence, frame index and routing.
//   sb-consume --route A --seconds 20 --json [--signal counter|stereo-id|silence|none]
// Test-only options:
//   --stall-at-ms T --stall-ms D        stop consuming for D ms while holding the view (suspended reader)
//   --die-after-records N --die-point before-release|after-release   TerminateProcess at a cursor boundary
//   --exit-on-closing                   stop after the writer retires (accelerated runs)
//   --test-tag T                        isolated test namespace
#include <array>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <set>
#include <string>
#include <vector>

#include "common.hpp"
#include "sb/protocol.hpp"
#include "sb/receiver_policy.hpp"
#include "sb/signals.hpp"
#include "sb/wire_ring.hpp"

using namespace sb;
using sbtool::JsonLine;

namespace {

enum class DiePoint { none, before_release, after_release };
std::uint64_t g_released = 0;

struct DieHooks {
    std::uint64_t after_records = 0;
    DiePoint point = DiePoint::none;
    void before_commit(std::uint64_t) noexcept {}
    void after_commit(std::uint64_t) noexcept {}
    void before_release(std::uint64_t) noexcept {
        if (point == DiePoint::before_release && g_released + 1 == after_records) sbtool::die_now(95);
    }
    void after_release(std::uint64_t) noexcept {
        ++g_released;
        if (point == DiePoint::after_release && g_released == after_records) sbtool::die_now(96);
    }
};

struct Options {
    std::uint32_t route = 0;
    double seconds = 20.0;
    bool verify = true;
    signals::Kind signal = signals::Kind::counter;
    std::uint64_t stall_at_ms = 0, stall_ms = 0;
    std::uint64_t die_after = 0;
    DiePoint die_point = DiePoint::none;
    bool json = false;
    bool exit_on_closing = false;
    bool counter_offset = false;  // counter with a per-run offset (sender host counts from its own start)
    bool levels = false;          // emit per-second peak levels
    std::wstring tag;
};

struct Totals {
    std::uint64_t attaches = 0, detach_heartbeat = 0, detach_closing = 0, detach_fault = 0, detach_future = 0;
    std::uint64_t lease_busy_polls = 0, open_waits = 0, open_stale = 0, incompatible = 0, access_denied = 0;
    std::uint64_t records = 0, frames_verified = 0, mismatched_frames = 0, lr_swaps = 0;
    std::uint64_t gaps = 0, gap_frames = 0, stale_records = 0, stale_frames = 0, ipc_drop_baseline = 0, pre_attach = 0, old_run = 0, suppressed = 0;
    std::uint64_t run_changes = 0, faults = 0, decode_faults = 0;
    std::uint64_t ipc_drop_delta = 0, stale_drop_delta = 0, rt_drop_delta = 0;
    double first_accept_ms = -1, max_reattach_ms = 0;
    std::string first_mismatch;
    std::uint64_t offset_runs = 0, cur_run = 0;
    std::int64_t offset = 0;
    bool have_offset = false;
    std::uint64_t lvl_frames = 0;
    float lvl_l = 0, lvl_r = 0, peak_l = 0, peak_r = 0;
    std::set<std::uint32_t> writer_pids;
    std::set<std::string> generations;
};

int usage(const char* why) {
    std::fprintf(stderr, "sb-consume: %s\n", why);
    return 2;
}

double dbfs(float peak) { return peak > 0 ? 20.0 * std::log10(static_cast<double>(peak)) : -200.0; }

void verify_record(const Options& o, std::uint32_t rate, ConstBytes rec, const wire::RecordHeader& h, Totals& t) {
    if (o.levels) {
        for (std::uint32_t i = 0; i < h.frames; ++i) {
            float l = 0, r = 0;
            if (!wire::record_frame(rec, i, l, r)) continue;
            t.lvl_l = std::max(t.lvl_l, std::fabs(l));
            t.lvl_r = std::max(t.lvl_r, std::fabs(r));
            if (++t.lvl_frames == rate) {
                JsonLine("level").f("peak_l_dbfs", dbfs(t.lvl_l)).f("peak_r_dbfs", dbfs(t.lvl_r)).u("frames", rate).emit();
                t.peak_l = std::max(t.peak_l, t.lvl_l);
                t.peak_r = std::max(t.peak_r, t.lvl_r);
                t.lvl_frames = 0;
                t.lvl_l = t.lvl_r = 0;
            }
        }
    }
    if (!o.verify) return;
    if (o.counter_offset && h.run != t.cur_run) {
        t.cur_run = h.run;
        t.have_offset = false;
    }
    for (std::uint32_t i = 0; i < h.frames; ++i) {
        float l = 0, r = 0, el = 0, er = 0;
        if (!wire::record_frame(rec, i, l, r)) { ++t.mismatched_frames; continue; }
        std::uint64_t n = h.first_frame + i;
        if (o.counter_offset) {
            if (!t.have_offset) {
                t.offset = static_cast<std::int64_t>(l) - static_cast<std::int64_t>(n);
                t.have_offset = true;
                ++t.offset_runs;
            }
            n = static_cast<std::uint64_t>(static_cast<std::int64_t>(n) + t.offset) & 0xFFFFFF;
        }
        signals::frame(o.signal, n, rate, el, er);
        const bool ok = std::memcmp(&l, &el, 4) == 0 && std::memcmp(&r, &er, 4) == 0;
        if (ok) { ++t.frames_verified; continue; }
        ++t.mismatched_frames;
        if (std::memcmp(&l, &er, 4) == 0 && std::memcmp(&r, &el, 4) == 0) ++t.lr_swaps;
        if (t.first_mismatch.empty()) {
            char b[160];
            std::snprintf(b, sizeof b, "frame=%llu got=(%.9g,%.9g) want=(%.9g,%.9g)",
                          static_cast<unsigned long long>(h.first_frame + i), l, r, el, er);
            t.first_mismatch = b;
        }
    }
}

}  // namespace

int main(int argc, char** argv) {
    Options o;
    sbtool::Args a(argc, argv);
    std::string s;
    if (!a.value("--route", s) || !win::parse_route_letter(s, o.route)) return usage("--route A..H required");
    if (!a.dbl("--seconds", o.seconds) || !(o.seconds > 0)) return usage("bad --seconds");
    if (a.value("--signal", s)) {
        if (s == "none") o.verify = false;
        else if (!signals::parse_kind(s, o.signal)) return usage("bad --signal");
    }
    if (!a.u64("--stall-at-ms", o.stall_at_ms) || !a.u64("--stall-ms", o.stall_ms)) return usage("bad stall");
    if (!a.u64("--die-after-records", o.die_after)) return usage("bad --die-after-records");
    if (a.value("--die-point", s)) {
        if (s == "before-release") o.die_point = DiePoint::before_release;
        else if (s == "after-release") o.die_point = DiePoint::after_release;
        else return usage("bad --die-point");
    }
    if (a.value("--test-tag", s)) o.tag = sbtool::widen(s);
    o.json = a.flag("--json");
    o.exit_on_closing = a.flag("--exit-on-closing");
    o.counter_offset = a.flag("--counter-offset");
    o.levels = a.flag("--levels");
    if (o.counter_offset && o.signal != signals::Kind::counter) return usage("--counter-offset needs --signal counter");
    if (a.leftovers(s)) return usage(("unknown argument " + s).c_str());

    win::Waiter waiter;
    if (!waiter.valid()) return usage("waiter init failed");
    sbtool::install_ctrl_handler(waiter);
    const std::uint64_t freq = win::qpc_frequency();
    const std::uint64_t t0 = win::qpc_now();
    const std::uint64_t deadline = t0 + static_cast<std::uint64_t>(o.seconds * static_cast<double>(freq));
    auto expired = [&] { return waiter.stop_requested() || win::qpc_now() >= deadline; };

    win::ReaderEndpoint ep({o.route, o.tag});
    DWORD err = 0;
    if (win::Status st = ep.init(err); st != win::Status::ok) {
        JsonLine("error").str("stage", "init").str("status", win::to_string(st)).u("win32", err).emit();
        return 4;
    }
    JsonLine("starting").u("pid", ::GetCurrentProcessId()).u("route", o.route)
        .str("signal", o.verify ? signals::to_string(o.signal) : "none")
        .str("namespace", o.tag.empty() ? "product" : "test").emit();

    Totals t;
    alignas(64) static std::array<std::byte, wire::kRecordStride> scratch;
    std::uint64_t detached_at = 0;  // QPC of the last detach (0 = none pending)
    bool stalled_once = false;
    bool busy_reported = false;

    while (!expired()) {
        // Reader lease before touching R. Busy = "In use": retry, never take over.
        if (win::Status st = ep.claim_lease(err); st != win::Status::ok) {
            if (st == win::Status::busy) {
                ++t.lease_busy_polls;
                if (!busy_reported) { JsonLine("reader_busy").u("route", o.route).emit(); busy_reported = true; }
            } else {
                JsonLine("lease_error").str("status", win::to_string(st)).u("win32", err).emit();
            }
            waiter.wait_ns(rx::kWaitingRetryMs * 1'000'000);
            continue;
        }
        if (busy_reported) { JsonLine("reader_lease_acquired").emit(); busy_reported = false; }
        if (ep.lease_was_abandoned()) JsonLine("lease_abandoned").str("role", "reader").emit();

        win::Status st = ep.open_view(freq, err);
        if (st != win::Status::ok) {
            if (st == win::Status::incompatible) ++t.incompatible;
            else if (st == win::Status::access_denied) ++t.access_denied;
            else if (st == win::Status::stale) ++t.open_stale;
            else ++t.open_waits;
            if (st == win::Status::incompatible || st == win::Status::access_denied || st == win::Status::too_small ||
                st == win::Status::os_error) {
                if (t.incompatible + t.access_denied <= 1)
                    JsonLine("open_rejected").str("status", win::to_string(st)).u("win32", err).emit();
            }
            const bool fault_like = st == win::Status::incompatible || st == win::Status::access_denied ||
                                    st == win::Status::too_small || st == win::Status::os_error;
            waiter.wait_ns((fault_like ? rx::kFaultRetryMs : rx::kWaitingRetryMs) * 1'000'000);
            continue;  // keeps the lease; holds no view while backing off
        }
        const wire::HeaderMetadata md = ep.metadata();
        wire::WireReader<win::InterlockedWords, DieHooks> reader(ep.map(), DieHooks{o.die_after, o.die_point});
        if (!reader.valid() || !reader.attach_at_head()) {
            ++t.detach_fault;
            JsonLine("detached").str("reason", "attach_fault").emit();
            ep.close_view();
            waiter.wait_ns(rx::kFaultRetryMs * 1'000'000);
            continue;
        }
        const std::uint64_t cutoff = win::qpc_now();
        rx::RecordFilter filter(freq, cutoff);
        const std::uint64_t base_ipc = ep.load(wire::off::ipc_drops);
        const std::uint64_t base_stale = ep.load(wire::off::stale_drops);
        const std::uint64_t base_rt = ep.load(wire::off::rt_drops);
        if (t.attaches == 0) t.ipc_drop_baseline = base_ipc;
        ++t.attaches;
        t.writer_pids.insert(md.pid);
        t.generations.insert(sbtool::hex(md.generation.data(), 16));
        JsonLine("attached").u("writer_pid", md.pid).u("route", md.route).u("rate", md.rate_hz)
            .str("generation", sbtool::hex(md.generation.data(), 16)).u("read_cursor", reader.local_read_cursor())
            .u("ipc_drops_baseline", base_ipc).emit();

        const char* reason = "timeout";
        bool first_in_attach = true;
        std::uint64_t idle_checks = 0;
        while (!expired()) {
            // Suspended-reader simulation: hold view and lease, consume nothing.
            if (o.stall_ms && !stalled_once && win::qpc_now() - t0 >= sb::ms_to_ticks(o.stall_at_ms, freq)) {
                stalled_once = true;
                JsonLine("stall").u("ms", o.stall_ms).emit();
                waiter.wait_ns(o.stall_ms * 1'000'000);
            }
            const std::uint64_t lc = ep.load(wire::off::lifecycle);
            if (lc != static_cast<std::uint64_t>(wire::Lifecycle::ready)) { reason = "closing"; ++t.detach_closing; break; }
            const std::uint64_t hb = ep.load(wire::off::heartbeat);
            const rx::Liveness live = rx::check_heartbeat(hb, win::qpc_now(), freq);
            if (live == rx::Liveness::expired) { reason = "heartbeat"; ++t.detach_heartbeat; break; }
            if (live == rx::Liveness::future) { reason = "future_heartbeat"; ++t.detach_future; break; }

            const std::uint64_t run_before = ep.load(wire::off::run);
            std::uint64_t seq = 0;
            const wire::ConsumeResult cr = reader.consume_one(scratch, seq);
            if (cr == wire::ConsumeResult::empty) {
                ++idle_checks;
                waiter.wait_ns(1'000'000);
                continue;
            }
            if (cr == wire::ConsumeResult::fault) { reason = "cursor_fault"; ++t.faults; break; }
            const std::uint64_t run_after = ep.load(wire::off::run);
            (void)run_before;  // a change is handled by classifying against the reloaded run
            const std::uint64_t now = win::qpc_now();

            wire::RecordHeader h{};
            if (!wire::peek_record_header(scratch, h) ||
                wire::decode_record(scratch, seq, h.run, h) != wire::RecordStatus::ok) {
                reason = "record_fault";
                ++t.decode_faults;
                break;
            }
            ++t.records;
            const rx::Verdict v = filter.classify(h, run_after, now);
            if (v == rx::Verdict::fault) { reason = "record_policy_fault"; ++t.faults; break; }
            if (v == rx::Verdict::accept || v == rx::Verdict::accept_after_gap) {
                if (first_in_attach) {
                    first_in_attach = false;
                    const double ms = sbtool::ticks_to_ms(now - (detached_at ? detached_at : t0), freq);
                    if (t.first_accept_ms < 0) t.first_accept_ms = ms;
                    else if (ms > t.max_reattach_ms) t.max_reattach_ms = ms;
                    detached_at = 0;
                    JsonLine("first_record").u("first_frame", h.first_frame).f("ms", ms).emit();
                }
                verify_record(o, md.rate_hz, scratch, h, t);
            }
        }
        (void)idle_checks;
        const rx::FilterStats& fs = filter.stats();
        t.gaps += fs.gaps;
        t.gap_frames += fs.gap_frames;
        t.stale_records += fs.stale_records;
        t.stale_frames += fs.stale_frames;
        t.pre_attach += fs.pre_attach_records;
        t.old_run += fs.old_run_records;
        t.suppressed += fs.suppressed_records;
        t.run_changes += fs.run_changes;
        t.ipc_drop_delta += ep.load(wire::off::ipc_drops) - base_ipc;
        t.stale_drop_delta += ep.load(wire::off::stale_drops) - base_stale;
        t.rt_drop_delta += ep.load(wire::off::rt_drops) - base_rt;
        ep.close_view();
        if (std::strcmp(reason, "timeout") != 0) {
            detached_at = win::qpc_now();
            JsonLine("detached").str("reason", reason).u("records", fs.accepted_records).u("gaps", fs.gaps).emit();
            if (o.exit_on_closing && std::strcmp(reason, "closing") == 0) break;
            const bool fault = std::strstr(reason, "fault") != nullptr || std::strstr(reason, "future") != nullptr;
            const bool dead = std::strcmp(reason, "heartbeat") == 0;
            waiter.wait_ns((fault ? rx::kFaultRetryMs : dead ? rx::kWaitingRetryMs : 0) * 1'000'000);
        }
    }
    ep.release_lease();

    std::string pids = "[", gens = "[";
    for (auto p : t.writer_pids) { if (pids.size() > 1) pids += ','; pids += std::to_string(p); }
    for (auto& g : t.generations) { if (gens.size() > 1) gens += ','; gens += '"' + g + '"'; }
    pids += ']';
    gens += ']';
    const bool clean = t.mismatched_frames == 0 && t.faults == 0 && t.decode_faults == 0;
    JsonLine("summary").u("route", o.route).u("attaches", t.attaches).u("records", t.records)
        .u("frames_verified", t.frames_verified).u("mismatched_frames", t.mismatched_frames).u("lr_swaps", t.lr_swaps)
        .str("first_mismatch", t.first_mismatch).u("gaps", t.gaps).u("gap_frames", t.gap_frames)
        .u("stale_records", t.stale_records).u("stale_frames", t.stale_frames).u("pre_attach_records", t.pre_attach).u("old_run_records", t.old_run)
        .u("suppressed_records", t.suppressed).u("run_changes", t.run_changes).u("offset_runs", t.offset_runs)
        .f("peak_l_dbfs", dbfs(std::max(t.peak_l, t.lvl_l))).f("peak_r_dbfs", dbfs(std::max(t.peak_r, t.lvl_r))).u("faults", t.faults)
        .u("decode_faults", t.decode_faults).u("detach_heartbeat", t.detach_heartbeat)
        .u("detach_closing", t.detach_closing).u("detach_future", t.detach_future)
        .u("lease_busy_polls", t.lease_busy_polls).u("open_waits", t.open_waits).u("open_stale", t.open_stale).u("incompatible", t.incompatible)
        .u("access_denied", t.access_denied).u("ipc_drop_baseline", t.ipc_drop_baseline).u("ipc_drop_delta", t.ipc_drop_delta)
        .u("stale_drop_delta", t.stale_drop_delta).u("rt_drop_delta", t.rt_drop_delta)
        .f("first_accept_ms", t.first_accept_ms).f("max_reattach_ms", t.max_reattach_ms)
        .raw("writer_pids", pids).raw("generations", gens).b("clean", clean).emit();
    return clean ? 0 : 1;
}
