// SPDX-License-Identifier: MIT
// sb-inspect: metadata-only observer (docs/08 M2, docs/03). Never takes a lease, never
// stores a cursor, never reads a sample slot.
//   sb-inspect [--json] [--route A] [--test-tag T]
#include <string>

#include "common.hpp"
#include "sb/protocol.hpp"
#include "sb/receiver_policy.hpp"

using namespace sb;
using sbtool::JsonLine;

namespace {
const char* state_of(const win::RouteSnapshot& s, std::uint64_t freq) {
    switch (s.open) {
        case win::Status::ok: break;
        case win::Status::not_found: return "absent";
        case win::Status::access_denied: return "access_denied";
        case win::Status::too_small: return "too_small";
        default: return "error";
    }
    if (s.lifecycle == static_cast<std::uint64_t>(wire::Lifecycle::initializing)) return "initializing";
    if (s.lifecycle == static_cast<std::uint64_t>(wire::Lifecycle::closing)) return "closing";
    if (s.lifecycle != static_cast<std::uint64_t>(wire::Lifecycle::ready)) return "unknown_lifecycle";
    if (s.header != wire::HeaderStatus::ok) return "incompatible";
    switch (rx::check_heartbeat(s.heartbeat, s.now, freq)) {
        case rx::Liveness::alive: return "ready";
        case rx::Liveness::expired: return "stale";
        case rx::Liveness::future: return "future_heartbeat";
    }
    return "?";
}
const char* mode_name(std::uint8_t m) {
    switch (m) {
        case 0: return "eligible";
        case 1: return "waiting";
        case 2: return "bypass";
        case 3: return "prefetch";
        case 4: return "offline";
    }
    return "invalid";
}
}  // namespace

int main(int argc, char** argv) {
    sbtool::Args a(argc, argv);
    std::string s;
    std::uint32_t only = 0;
    if (a.value("--route", s) && !win::parse_route_letter(s, only)) {
        std::fprintf(stderr, "sb-inspect: bad --route\n");
        return 2;
    }
    std::wstring tag;
    if (a.value("--test-tag", s)) tag = sbtool::widen(s);
    const bool json = a.flag("--json");
    if (a.leftovers(s)) {
        std::fprintf(stderr, "sb-inspect: unknown argument %s\n", s.c_str());
        return 2;
    }
    std::wstring sid;
    DWORD err = 0;
    if (win::logon_sid_string(sid, err) != win::Status::ok) {
        std::fprintf(stderr, "sb-inspect: logon SID unavailable (win32 %lu)\n", err);
        return 4;
    }
    const std::uint64_t freq = win::qpc_frequency();
    for (std::uint32_t route = 1; route <= wire::kMaxRoute; ++route) {
        if (only && route != only) continue;
        const win::RouteSnapshot r = win::observe_route(sid, route, tag, freq);
        const char* state = state_of(r, freq);
        const double hb_age = r.now >= r.heartbeat && r.heartbeat ? sbtool::ticks_to_ms(r.now - r.heartbeat, freq) : -1.0;
        if (json) {
            JsonLine l("route");
            l.u("route", route).str("letter", std::string(1, static_cast<char>('A' + route - 1))).str("state", state)
                .b("writer_lease_object", r.writer_lease_object).b("reader_lease_object", r.reader_lease_object);
            if (r.open == win::Status::ok) {
                l.u("lifecycle", r.lifecycle).u("writer_pid", r.md.pid).u("rate", r.md.rate_hz)
                    .str("generation", sbtool::hex(r.md.generation.data(), 16))
                    .u("run_id", wire::run_id_of(r.run)).str("mode", mode_name(wire::run_mode_of(r.run)))
                    .f("heartbeat_age_ms", hb_age).b("cursor_transient", r.transient)
                    .u("write_cursor", r.w).u("read_cursor", r.r).u("fill", r.w - r.r)
                    .u("rt_drops", r.rt_drops).u("ipc_drops", r.ipc_drops).u("stale_drops", r.stale_drops);
            }
            l.emit();
        } else {
            std::printf("%c  %-14s", static_cast<char>('A' + route - 1), state);
            if (r.open == win::Status::ok) {
                std::printf(" pid=%u rate=%u mode=%s hb=%.1fms W=%llu R=%llu fill=%llu drops(rt/ipc/stale)=%llu/%llu/%llu",
                            r.md.pid, r.md.rate_hz, mode_name(wire::run_mode_of(r.run)), hb_age,
                            static_cast<unsigned long long>(r.w), static_cast<unsigned long long>(r.r),
                            static_cast<unsigned long long>(r.w - r.r), static_cast<unsigned long long>(r.rt_drops),
                            static_cast<unsigned long long>(r.ipc_drops), static_cast<unsigned long long>(r.stale_drops));
            }
            std::printf("\n");
        }
    }
    return 0;
}
