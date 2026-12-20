// SPDX-License-Identifier: MIT
// In-process Win32 tests of sb-win (docs/03 names, DACL, leases, writer/reader lifetime).
// Uses a per-process test namespace (Local\StreamBridgeTest.<tag>...), never product names.
// Two-process behaviour (T05-T07) is covered by tests/integration.
#include <string>
#include <thread>

#include "sb/receiver_policy.hpp"
#include "sb/win/ipc.hpp"  // windows.h first

#include <sddl.h>

#include "sb/wire_ring.hpp"
#include "sbtest.hpp"

using namespace sb;
using namespace sb::win;

namespace {
std::wstring tag(const wchar_t* name) {
    return std::wstring(L"ut") + std::to_wstring(::GetCurrentProcessId()) + L"-" + name;
}
std::wstring sid() {
    std::wstring s;
    DWORD e = 0;
    (void)logon_sid_string(s, e);
    return s;
}
}  // namespace

SB_TEST(logon_sid_is_canonical_and_names_follow_contract) {
    std::wstring s;
    DWORD e = 0;
    SB_CHECK(logon_sid_string(s, e) == Status::ok);
    SB_CHECK(s.rfind(L"S-1-5-5-", 0) == 0);
    PSID p = nullptr;
    SB_CHECK(::ConvertStringSidToSidW(s.c_str(), &p));
    if (p) ::LocalFree(p);

    const RouteNames n = make_route_names(L"S-1-5-5-0-123", 1);
    SB_CHECK(n.writer == L"Local\\StreamBridge.v1.S-1-5-5-0-123.1.Writer");
    SB_CHECK(n.reader == L"Local\\StreamBridge.v1.S-1-5-5-0-123.1.Reader");
    SB_CHECK(n.audio == L"Local\\StreamBridge.v1.S-1-5-5-0-123.1.Audio");
    SB_CHECK(make_route_names(L"S-1-5-5-0-123", 8).audio == L"Local\\StreamBridge.v1.S-1-5-5-0-123.8.Audio");
    SB_CHECK(make_route_names(L"S-1-5-5-0-123", 3, L"t1").audio ==
             L"Local\\StreamBridgeTest.t1.v1.S-1-5-5-0-123.3.Audio");
    std::uint32_t r = 0;
    SB_CHECK(parse_route_letter("A", r) && r == 1);
    SB_CHECK(parse_route_letter("h", r) && r == 8);
    SB_CHECK(parse_route_letter("8", r) && r == 8);
    SB_CHECK(!parse_route_letter("0", r) && !parse_route_letter("I", r) && !parse_route_letter("AB", r));
}

SB_TEST(security_descriptor_fails_closed_on_bad_sid_text) {
    SecurityAttributes sa;
    DWORD e = 0;
    SB_CHECK(sa.init_for_sid(L"", e) != Status::ok);
    SB_CHECK(sa.get() == nullptr);
    SB_CHECK(sa.init_for_sid(L"S-1-5-5-0-1)(A;;GA;;;WD", e) != Status::ok);  // injection attempt
    SB_CHECK(sa.get() == nullptr);
    SB_CHECK(sa.init_for_sid(L"not-a-sid", e) != Status::ok);
    SB_CHECK(sa.init_for_sid(sid(), e) == Status::ok);
    SB_CHECK(sa.get() != nullptr && sa.get()->bInheritHandle == FALSE);
}

SB_TEST(dacl_for_another_logon_sid_denies_this_session) {
    // Partial evidence for logon isolation: an object restricted to a different logon SID
    // cannot be opened from this token, and the failure is access_denied, not absence.
    SecurityAttributes sa;
    DWORD e = 0;
    SB_CHECK(sa.init_for_sid(L"S-1-5-5-0-1", e) == Status::ok);
    const RouteNames n = make_route_names(sid(), 2, tag(L"deny"));
    UniqueHandle m(::CreateFileMappingW(INVALID_HANDLE_VALUE, sa.get(), PAGE_READWRITE, 0,
                                        static_cast<DWORD>(wire::kMapBytes), n.audio.c_str()));
    SB_CHECK(static_cast<bool>(m));
    ReaderEndpoint rd({2, tag(L"deny")});
    SB_CHECK(rd.init(e) == Status::ok);
    SB_CHECK(rd.claim_lease(e) == Status::ok);
    SB_CHECK(rd.open_view(qpc_frequency(), e) == Status::access_denied);
    SB_CHECK(!rd.live());
    WriterEndpoint wr({2, tag(L"deny")});
    SB_CHECK(wr.init(e) == Status::ok);
    SB_CHECK(wr.claim_lease(e) == Status::ok);
    SB_CHECK(wr.create_generation(48000, wire::make_run_word(1, wire::RunMode::eligible), e) == Status::access_denied);
}

SB_TEST(lease_is_exclusive_across_threads_and_never_recursive) {
    const RouteNames n = make_route_names(sid(), 1, tag(L"lease"));
    SecurityAttributes sa;
    DWORD e = 0;
    SB_CHECK(sa.init_for_sid(sid(), e) == Status::ok);
    Lease a;
    SB_CHECK(a.acquire(n.writer, sa.get(), e) == Status::ok);
    SB_CHECK(a.held() && !a.was_abandoned());
    SB_CHECK(a.acquire(n.writer, sa.get(), e) == Status::ok);  // no second WaitForSingleObject
    Status other = Status::ok;
    std::thread t([&] {
        Lease b;
        DWORD e2 = 0;
        other = b.acquire(n.writer, sa.get(), e2);
    });
    t.join();
    SB_CHECK(other == Status::busy);
    // Release from the wrong thread is refused.
    bool wrong_thread_release = true;
    std::thread t2([&] { wrong_thread_release = a.release(); });
    t2.join();
    SB_CHECK(!wrong_thread_release);
    SB_CHECK(a.held());
    SB_CHECK(a.release());
    SB_CHECK(!a.held());
    std::thread t3([&] {
        Lease b;
        DWORD e2 = 0;
        other = b.acquire(n.writer, sa.get(), e2);
    });
    t3.join();
    SB_CHECK(other == Status::ok);
}

SB_TEST(abandoned_lease_is_acquired_and_flagged) {
    const RouteNames n = make_route_names(sid(), 1, tag(L"abandon"));
    SecurityAttributes sa;
    DWORD e = 0;
    SB_CHECK(sa.init_for_sid(sid(), e) == Status::ok);
    // Keep the named object alive from this thread so the name survives the dying owner.
    UniqueHandle keep(::CreateMutexW(sa.get(), FALSE, n.reader.c_str()));
    std::thread t([&] {
        HANDLE h = ::CreateMutexW(sa.get(), FALSE, n.reader.c_str());
        ::WaitForSingleObject(h, 0);
        ::CloseHandle(h);  // thread exits while owning: mutex becomes abandoned
    });
    t.join();
    Lease l;
    SB_CHECK(l.acquire(n.reader, sa.get(), e) == Status::ok);
    SB_CHECK(l.was_abandoned());
}

SB_TEST(writer_publishes_ready_last_and_reader_validates_and_attaches) {
    DWORD e = 0;
    const std::wstring t = tag(L"life");
    WriterEndpoint w({3, t});
    SB_CHECK(w.init(e) == Status::ok);
    ReaderEndpoint r({3, t});
    SB_CHECK(r.init(e) == Status::ok);
    SB_CHECK(r.claim_lease(e) == Status::ok);
    SB_CHECK(r.open_view(qpc_frequency(), e) == Status::not_found);
    SB_CHECK(!r.live());

    SB_CHECK(w.create_generation(48000, wire::make_run_word(1, wire::RunMode::eligible), e) != Status::ok);  // no lease
    SB_CHECK(w.claim_lease(e) == Status::ok);
    const std::uint64_t run = wire::make_run_word(77, wire::RunMode::eligible);
    SB_CHECK(w.create_generation(48000, run, e) == Status::ok);
    SB_CHECK(w.metadata().pid == ::GetCurrentProcessId());
    bool nonzero = false;
    for (auto b : w.metadata().generation) nonzero |= b != std::byte{0};
    SB_CHECK(nonzero);

    SB_CHECK(r.open_view(qpc_frequency(), e) == Status::ok);
    SB_CHECK(r.metadata().route == 3 && r.metadata().rate_hz == 48000);
    SB_CHECK(r.metadata().generation == w.metadata().generation);
    SB_CHECK(r.load(wire::off::run) == run);
    SB_CHECK(r.load(wire::off::lifecycle) == static_cast<std::uint64_t>(wire::Lifecycle::ready));

    // Data path through two independent views of the same section.
    wire::WireWriter<InterlockedWords> ww(w.map());
    wire::WireReader<InterlockedWords> rr(r.map());
    SB_CHECK(rr.attach_at_head());
    float pcm[4] = {1.0f, -1.0f, 2.0f, -2.0f};
    wire::RecordHeader h{};
    h.run = run;
    h.first_frame = 10;
    h.frames = 2;
    h.qpc = qpc_now();
    SB_CHECK(ww.publish(h, pcm) == wire::PublishResult::committed);
    alignas(64) static std::array<std::byte, wire::kRecordStride> scratch;
    std::uint64_t seq = 0;
    SB_CHECK(rr.consume_one(scratch, seq) == wire::ConsumeResult::copied);
    wire::RecordHeader got{};
    SB_CHECK(wire::decode_record(scratch, seq, run, got) == wire::RecordStatus::ok);
    SB_CHECK(got.first_frame == 10 && got.frames == 2);

    // Second writer endpoint while the first holds the lease: busy, no takeover.
    WriterEndpoint w2({3, t});
    SB_CHECK(w2.init(e) == Status::ok);
    std::thread th([&] {
        DWORD e2 = 0;
        SB_CHECK(w2.claim_lease(e2) == Status::busy);
    });
    th.join();

    const auto old_generation = w.metadata().generation;
    // Retirement publishes closing; the name persists while the reader's view lives.
    w.retire();
    SB_CHECK(r.load(wire::off::lifecycle) == static_cast<std::uint64_t>(wire::Lifecycle::closing));
    SB_CHECK(w.create_generation(48000, run, e) == Status::stale_name);  // never reuses the old view
    ReaderEndpoint r2({4, t});  // other route: unaffected
    SB_CHECK(r2.init(e) == Status::ok && r2.claim_lease(e) == Status::ok);
    SB_CHECK(r2.open_view(qpc_frequency(), e) == Status::not_found);
    r.close_view();
    SB_CHECK(w.create_generation(48000, run, e) == Status::ok);  // fresh generation once released
    SB_CHECK(r.open_view(qpc_frequency(), e) == Status::ok);
    SB_CHECK(r.metadata().generation != old_generation);
    SB_CHECK(r.load(wire::off::write_cursor) == 0);  // fresh ring, nothing replayed
}

SB_TEST(reader_rejects_initializing_short_and_incompatible_mappings) {
    DWORD e = 0;
    const std::wstring t = tag(L"reject");
    const RouteNames n = make_route_names(sid(), 5, t);
    SecurityAttributes sa;
    SB_CHECK(sa.init_for_sid(sid(), e) == Status::ok);
    ReaderEndpoint r({5, t});
    SB_CHECK(r.init(e) == Status::ok && r.claim_lease(e) == Status::ok);
    {
        // Lifecycle 0 (all-zero fresh mapping): initializing, no view held.
        UniqueHandle m(::CreateFileMappingW(INVALID_HANDLE_VALUE, sa.get(), PAGE_READWRITE, 0,
                                            static_cast<DWORD>(wire::kMapBytes), n.audio.c_str()));
        SB_CHECK(r.open_view(qpc_frequency(), e) == Status::initializing);
        SB_CHECK(!r.live());
        // Ready but garbage metadata: incompatible.
        void* p = ::MapViewOfFile(m.get(), FILE_MAP_ALL_ACCESS, 0, 0, wire::kMapBytes);
        InterlockedWords::store(static_cast<std::byte*>(p) + wire::off::lifecycle, 1);
        SB_CHECK(r.open_view(qpc_frequency(), e) == Status::incompatible);
        SB_CHECK(!r.live());
        // Unknown lifecycle value.
        InterlockedWords::store(static_cast<std::byte*>(p) + wire::off::lifecycle, 7);
        SB_CHECK(r.open_view(qpc_frequency(), e) == Status::incompatible);
        ::UnmapViewOfFile(p);
    }
    {
        // Shorter mapping than the protocol extent: rejected, extent never taken from peer fields.
        UniqueHandle m(::CreateFileMappingW(INVALID_HANDLE_VALUE, sa.get(), PAGE_READWRITE, 0, 4096, n.audio.c_str()));
        SB_CHECK(static_cast<bool>(m));
        const Status s = r.open_view(qpc_frequency(), e);
        SB_CHECK_MSG(s == Status::too_small, to_string(s));
        SB_CHECK(!r.live());
    }
}

SB_TEST(reader_rejects_ready_mapping_with_expired_heartbeat_and_holds_no_view) {
    // Regression: a hung writer's mapping stays "ready"; the reader used to attach, see the
    // expired heartbeat, detach and immediately reattach (973 cycles in 1.5 s, t07-writer-hang).
    DWORD e = 0;
    const std::wstring t = tag(L"stalehb");
    WriterEndpoint w({4, t});
    SB_CHECK(w.init(e) == Status::ok && w.claim_lease(e) == Status::ok);
    SB_CHECK(w.create_generation(48000, wire::make_run_word(3, wire::RunMode::eligible), e) == Status::ok);
    ReaderEndpoint r({4, t});
    SB_CHECK(r.init(e) == Status::ok && r.claim_lease(e) == Status::ok);
    const std::uint64_t f = qpc_frequency();
    w.heartbeat(qpc_now() - ms_to_ticks(rx::kHeartbeatExpiryMs + 50, f));
    SB_CHECK(r.open_view(f, e) == Status::stale);
    SB_CHECK(!r.live());
    w.heartbeat(qpc_now() + ms_to_ticks(rx::kFutureSkewMs + 500, f));  // persistent future stamp
    SB_CHECK(r.open_view(f, e) == Status::stale);
    SB_CHECK(!r.live());
    w.heartbeat(qpc_now());
    SB_CHECK(r.open_view(f, e) == Status::ok);
    SB_CHECK(r.live());
}

SB_TEST(observer_reads_metadata_without_moving_cursors) {
    DWORD e = 0;
    const std::wstring t = tag(L"observe");
    WriterEndpoint w({6, t});
    SB_CHECK(w.init(e) == Status::ok && w.claim_lease(e) == Status::ok);
    SB_CHECK(w.create_generation(44100, wire::make_run_word(5, wire::RunMode::eligible), e) == Status::ok);
    wire::WireWriter<InterlockedWords> ww(w.map());
    float pcm[2] = {0.5f, -0.5f};
    wire::RecordHeader h{};
    h.run = wire::make_run_word(5, wire::RunMode::eligible);
    h.frames = 1;
    h.qpc = qpc_now();
    for (int i = 0; i < 300; ++i) {  // more than capacity with no reader: 256 committed, 44 dropped
        h.first_frame = static_cast<std::uint64_t>(i);
        (void)ww.publish(h, pcm);
    }
    const RouteSnapshot s1 = observe_route(sid(), 6, t, qpc_frequency());
    const RouteSnapshot s2 = observe_route(sid(), 6, t, qpc_frequency());
    SB_CHECK(s1.open == Status::ok && s1.header == wire::HeaderStatus::ok && !s1.transient);
    SB_CHECK_EQ(s1.w, 256ull);
    SB_CHECK_EQ(s1.r, 0ull);
    SB_CHECK_EQ(s2.r, 0ull);  // observing twice never consumed
    SB_CHECK_EQ(s1.ipc_drops, 44ull);
    SB_CHECK_EQ(s1.md.rate_hz, 44100u);
    SB_CHECK(s1.writer_lease_object && !s1.reader_lease_object);
    SB_CHECK(observe_route(sid(), 7, t, qpc_frequency()).open == Status::not_found);
}

SB_TEST(waiter_is_interruptible_and_bounded) {
    Waiter w;
    SB_CHECK(w.valid());
    const std::uint64_t f = qpc_frequency();
    std::uint64_t t0 = qpc_now();
    SB_CHECK(w.wait_ns(5'000'000));
    const double ms = static_cast<double>(qpc_now() - t0) * 1000.0 / static_cast<double>(f);
    SB_CHECK_MSG(ms >= 4.5 && ms < 200.0, std::to_string(ms));
    std::thread th([&] { ::Sleep(20); w.request_stop(); });
    t0 = qpc_now();
    SB_CHECK(!w.wait_ns(10'000'000'000ull));  // 10 s wait cut short
    th.join();
    SB_CHECK(static_cast<double>(qpc_now() - t0) / static_cast<double>(f) < 2.0);
    SB_CHECK(w.stop_requested());
}
