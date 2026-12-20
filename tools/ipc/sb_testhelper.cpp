// SPDX-License-Identifier: MIT
// sb-testhelper: fault fixtures for T06/T07. Test namespace only (--test-tag required).
//   squat-mapping --route A --test-tag T --seconds S [--deny]   hold the Audio name (pre-existing mapping)
//   deny-lease    --route A --test-tag T --seconds S --role writer|reader   hold a lease name nobody may open
//   hold-lease-name --route A --test-tag T --seconds S --role writer|reader  keep the mutex object alive
//                 without owning it, so a killed owner leaves it abandoned (WAIT_ABANDONED is observable)
// M6:
//   suspend-pid --pid N --ms M      suspend every thread of a test process for M ms, then resume (T18)
//   corrupt --route A --test-tag T --field F [--delay-ms D] [--hold-ms H]
//                 injected mapping errors in a live test-namespace mapping; F is one of
//                 run-mode (unknown mode byte), run-zero (run id 0), write-ahead (W += 5000),
//                 read-back (R -= 300, re-asserted for H ms), version (major 99); run/version
//                 restored after H ms (0 = never)
#include <string>
#include <vector>

#include "common.hpp"
// after <windows.h> (via common.hpp)
#include <tlhelp32.h>
#include "sb/protocol.hpp"

using namespace sb;
using sbtool::JsonLine;

namespace {

int suspend_pid(sbtool::Args& a) {
    std::uint64_t pid = 0, ms = 0;
    std::string s;
    a.value("--test-tag", s);  // accepted for uniformity; suspension does not touch any named object
    if (!a.u64("--pid", pid) || pid == 0 || !a.u64("--ms", ms) || a.leftovers(s)) return 2;
    std::vector<HANDLE> threads;
    win::UniqueHandle snap(::CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0));
    if (!snap || snap.get() == INVALID_HANDLE_VALUE) return 4;
    THREADENTRY32 te{};
    te.dwSize = sizeof te;
    for (BOOL ok = ::Thread32First(snap.get(), &te); ok; ok = ::Thread32Next(snap.get(), &te)) {
        if (te.th32OwnerProcessID != pid) continue;
        if (HANDLE t = ::OpenThread(THREAD_SUSPEND_RESUME, FALSE, te.th32ThreadID)) {
            if (::SuspendThread(t) != static_cast<DWORD>(-1)) threads.push_back(t);
            else ::CloseHandle(t);
        }
    }
    JsonLine("suspended").u("pid", pid).u("threads", threads.size()).u("ms", ms).emit();
    ::Sleep(static_cast<DWORD>(ms));
    for (HANDLE t : threads) {
        ::ResumeThread(t);
        ::CloseHandle(t);
    }
    JsonLine("resumed").u("pid", pid).emit();
    return threads.empty() ? 5 : 0;
}

// Injected mapping errors (M6). Test namespace only: the names come from a mandatory test tag.
int corrupt(const win::RouteNames& n, const std::string& field, std::uint64_t delay_ms, std::uint64_t hold_ms) {
    ::Sleep(static_cast<DWORD>(delay_ms));
    win::UniqueHandle h(::OpenFileMappingW(FILE_MAP_READ | FILE_MAP_WRITE, FALSE, n.audio.c_str()));
    if (!h) {
        JsonLine("error").str("mode", "corrupt").u("win32", ::GetLastError()).emit();
        return 5;
    }
    auto* base = static_cast<std::uint8_t*>(
        ::MapViewOfFile(h.get(), FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, wire::kHeaderBytes));
    if (!base) return 5;
    auto word = [&](std::size_t off) { return reinterpret_cast<volatile LONG64*>(base + off); };
    auto load = [&](std::size_t off) {
        return static_cast<std::uint64_t>(::InterlockedCompareExchange64(word(off), 0, 0));
    };
    auto store = [&](std::size_t off, std::uint64_t v) { ::InterlockedExchange64(word(off), static_cast<LONG64>(v)); };
    std::uint64_t before = 0, after = 0;
    std::size_t off = 0;
    if (field == "run-mode" || field == "run-zero") {
        off = wire::off::run;
        before = load(off);
        after = field == "run-mode" ? ((before & wire::kRunIdMask) | (std::uint64_t{9} << 56))
                                    : (before & ~wire::kRunIdMask);
        store(off, after);
    } else if (field == "write-ahead") {
        off = wire::off::write_cursor;
        before = load(off);
        after = before + 5000;
        store(off, after);
    } else if (field == "read-back") {
        // Held for --hold-ms: the live reader rewrites R on every release, so a single store can
        // heal before the writer looks. Re-assert "300 behind the current R" until the hold ends.
        off = wire::off::read_cursor;
        before = load(off);
        after = before >= 300 ? before - 300 : 0;
        store(off, after);
        const std::uint64_t until = ::GetTickCount64() + hold_ms;
        while (::GetTickCount64() < until) {
            const std::uint64_t cur = load(off);
            if (cur > after + 256) store(off, cur - 300);
            ::Sleep(0);
        }
        hold_ms = 0;  // nothing to restore
    } else if (field == "version") {
        off = wire::off::major;
        auto* v = reinterpret_cast<volatile std::uint16_t*>(base + off);
        before = *v;
        after = 99;
        *v = static_cast<std::uint16_t>(after);
    } else {
        ::UnmapViewOfFile(base);
        std::fprintf(stderr, "sb-testhelper: unknown --field\n");
        return 2;
    }
    JsonLine("corrupted").str("field", field).u("before", before).u("after", after).emit();
    if (hold_ms > 0) {
        ::Sleep(static_cast<DWORD>(hold_ms));
        // Restore only what the writer does not rewrite itself (cursors self-heal on its next commit).
        if (field == "run-mode" || field == "run-zero") {
            if (load(off) == after) store(off, before);
        } else if (field == "version") {
            *reinterpret_cast<volatile std::uint16_t*>(base + off) = static_cast<std::uint16_t>(before);
        }
        JsonLine("restored").str("field", field).emit();
    }
    ::UnmapViewOfFile(base);
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "sb-testhelper: mode required\n");
        return 2;
    }
    const std::string mode = argv[1];
    sbtool::Args a(argc - 1, argv + 1);
    std::string s;
    if (mode == "suspend-pid") return suspend_pid(a);
    std::uint32_t route = 0;
    if (!a.value("--route", s) || !win::parse_route_letter(s, route)) return 2;
    if (!a.value("--test-tag", s) || s.empty()) {
        std::fprintf(stderr, "sb-testhelper: --test-tag is mandatory (never touches the product namespace)\n");
        return 2;
    }
    const std::wstring tag = sbtool::widen(s);
    double seconds = 5;
    if (!a.dbl("--seconds", seconds)) return 2;
    const bool deny = a.flag("--deny");
    std::string role = "writer";
    a.value("--role", role);
    std::string field;
    a.value("--field", field);
    std::uint64_t delay_ms = 0, hold_ms = 300;
    if (!a.u64("--delay-ms", delay_ms) || !a.u64("--hold-ms", hold_ms)) return 2;
    if (a.leftovers(s)) return 2;

    std::wstring sid;
    DWORD err = 0;
    if (win::logon_sid_string(sid, err) != win::Status::ok) return 4;
    const win::RouteNames n = win::make_route_names(sid, route, tag);
    win::SecurityAttributes sa;
    // "D:P" = protected, empty DACL: nobody (including us) may open the object afterwards.
    const win::Status st = deny || mode == "deny-lease" ? sa.init_from_sddl(L"D:P", err) : sa.init_for_sid(sid, err);
    if (st != win::Status::ok) return 4;

    if (mode == "corrupt") return corrupt(n, field, delay_ms, hold_ms);
    win::UniqueHandle h;
    if (mode == "squat-mapping") {
        h.reset(::CreateFileMappingW(INVALID_HANDLE_VALUE, sa.get(), PAGE_READWRITE, 0,
                                     static_cast<DWORD>(wire::kMapBytes), n.audio.c_str()));
    } else if (mode == "deny-lease" || mode == "hold-lease-name") {
        h.reset(::CreateMutexW(sa.get(), FALSE, (role == "reader" ? n.reader : n.writer).c_str()));
    } else {
        std::fprintf(stderr, "sb-testhelper: unknown mode\n");
        return 2;
    }
    const DWORD last = ::GetLastError();
    if (!h || last == ERROR_ALREADY_EXISTS) {
        JsonLine("error").str("mode", mode).u("win32", last).emit();
        return 5;
    }
    JsonLine("ready").str("mode", mode).b("deny", deny || mode == "deny-lease").u("route", route).emit();
    win::Waiter w;
    sbtool::install_ctrl_handler(w);
    w.wait_ns(static_cast<std::uint64_t>(seconds * 1e9));
    JsonLine("released").str("mode", mode).emit();
    return 0;
}
