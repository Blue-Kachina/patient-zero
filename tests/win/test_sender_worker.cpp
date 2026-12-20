// SPDX-License-Identifier: MIT
// In-process M3b tests: SenderCallback + SenderWorker against a real Win32 mapping read through
// ReaderEndpoint/WireReader (test namespace only). Two-process and plug-in tests are in
// tests/integration and the VST3 harness.
#include <chrono>
#include <cstdio>
#include <string>
#include <thread>
#include <vector>

#include "sb/win/ipc.hpp"  // windows.h first
#include "sb/win/sender_worker.hpp"
#include "sb/sender.hpp"
#include "sb/wire_ring.hpp"
#include "sbtest.hpp"

using namespace sb;
using namespace sb::win;

namespace {
std::wstring tag(const wchar_t* name) {
    return std::wstring(L"uts") + std::to_wstring(::GetCurrentProcessId()) + L"-" + name;
}
std::atomic<std::int64_t> g_qpc_offset{0};
std::uint64_t test_now() noexcept {
    return static_cast<std::uint64_t>(static_cast<std::int64_t>(qpc_now()) + g_qpc_offset.load());
}
template <typename F>
bool eventually(F f, int ms = 3000) {
    for (int t = 0; t < ms; t += 2) {
        if (f()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return f();
}

struct Sender {
    send::SenderShared shared;
    SpscRecordQueue queue{256};
    send::SenderCallback cb{shared, queue, 8192, &test_now};
    std::unique_ptr<SenderWorker> worker;
    std::vector<float> l = std::vector<float>(8192), r = std::vector<float>(8192);
    std::uint64_t n = 0;

    Sender(const std::wstring& t, double rate = 48000.0, std::uint64_t token = 0, std::wstring report = {}) {
        cb.setup(rate);
        SenderWorker::Config c;
        c.test_tag = t;
        c.sample_rate = rate;
        c.instance_token = token;
        c.report_path = std::move(report);
        worker = std::make_unique<SenderWorker>(shared, queue, cb.capture(), c);
    }
    send::TransportIn tr{};
    send::BlockOutcome block(std::int32_t frames, send::HostMode m = send::HostMode::realtime) {
        for (std::int32_t i = 0; i < frames; ++i) {
            const auto v = static_cast<float>((n + static_cast<std::uint64_t>(i)) & 0xFFFFFF);
            l[static_cast<std::size_t>(i)] = v;
            r[static_cast<std::size_t>(i)] = -v;
        }
        n += static_cast<std::uint64_t>(frames);
        float* ch[2] = {l.data(), r.data()};
        send::BlockIO<float> io;
        io.frames = frames;
        io.in = BusView<const float>{ch, 2, 0, true};
        io.out = BusView<float>{ch, 2, 0, true};  // in-place
        return cb.process(io, {}, m, tr);
    }
};

struct Reader {
    ReaderEndpoint ep;
    std::optional<wire::WireReader<InterlockedWords>> rd;
    std::array<std::byte, wire::kRecordStride> scratch{};
    explicit Reader(std::uint32_t route, const std::wstring& t) : ep({route, t}) {}
    Status open() {
        DWORD e = 0;
        if (ep.init(e) != Status::ok) return Status::os_error;
        const Status ls = ep.claim_lease(e);
        if (ls != Status::ok) return ls;
        const Status s = ep.open_view(qpc_frequency(), e);
        if (s == Status::ok) {
            rd.emplace(ep.map());
            (void)rd->attach_at_head();
        }
        return s;
    }
    // Reads all available records; checks they decode under the header's current run.
    int read(std::vector<wire::RecordHeader>& out, std::vector<float>* samples = nullptr) {
        int got = 0;
        for (;;) {
            std::uint64_t seq = 0;
            if (rd->consume_one(scratch, seq) != wire::ConsumeResult::copied) break;
            wire::RecordHeader h{};
            const std::uint64_t run = ep.load(wire::off::run);
            if (wire::decode_record(scratch, seq, run, h) != wire::RecordStatus::ok) continue;
            out.push_back(h);
            if (samples) {
                const auto* p = reinterpret_cast<const float*>(scratch.data() + wire::kRecordHeaderBytes);
                samples->insert(samples->end(), p, p + 2 * h.frames);
            }
            ++got;
        }
        return got;
    }
};
}  // namespace

SB_TEST(off_route_creates_no_mapping_and_unsupported_rate_stays_transparent) {
    const auto t = tag(L"off");
    Sender s(t);
    SB_REQUIRE(s.worker->start());
    s.cb.set_processing(true);
    SB_CHECK(eventually([&] { return s.worker->snapshot().status == TxStatus::off; }));
    Reader rd(1, t);
    SB_CHECK(rd.open() == Status::not_found);
    s.worker->stop();

    Sender u(t, 88200.0);  // 44.1/48/96 kHz capture since M5; 88.2 kHz stays transparent
    u.shared.restore(1, false);
    SB_REQUIRE(u.worker->start());
    SB_CHECK(eventually([&] { return u.worker->snapshot().status == TxStatus::unsupported_rate; }));
    Reader rd2(1, t);
    SB_CHECK(rd2.open() == Status::not_found);
}

SB_TEST(worker_prepares_route_while_idle_then_publishes_exact_counter) {
    const auto t = tag(L"pub");
    Sender s(t);
    s.shared.restore(1, false);  // e.g. state restored before processing starts
    SB_REQUIRE(s.worker->start());
    // Prepared in waiting mode before any callback, so a receiver can attach first.
    SB_CHECK(eventually([&] { return s.worker->snapshot().status == TxStatus::connected_waiting; }));
    Reader rd(1, t);
    SB_REQUIRE(rd.open() == Status::ok);
    SB_CHECK_EQ(wire::run_mode_of(rd.ep.load(wire::off::run)), static_cast<std::uint8_t>(wire::RunMode::waiting));

    s.cb.set_processing(true);
    std::vector<wire::RecordHeader> hs;
    std::vector<float> pcm;
    for (int i = 0; i < 400; ++i) {
        (void)s.block(i % 3 == 0 ? 700 : 128);  // includes 2-piece callbacks
        if (i % 8 == 0) std::this_thread::sleep_for(std::chrono::milliseconds(1));
        (void)rd.read(hs, &pcm);
    }
    SB_CHECK(eventually([&] { (void)rd.read(hs, &pcm); return s.worker->snapshot().published_frames == s.n; }));
    (void)rd.read(hs, &pcm);
    SB_CHECK_EQ(wire::run_mode_of(rd.ep.load(wire::off::run)), static_cast<std::uint8_t>(wire::RunMode::eligible));
    std::uint64_t expect_first = 0, mismatches = 0, frames = 0;
    for (const auto& h : hs) {
        if (h.first_frame != expect_first) ++mismatches;
        expect_first = h.first_frame + h.frames;
        frames += h.frames;
    }
    for (std::size_t i = 0; i < pcm.size() / 2; ++i) {
        const auto v = static_cast<float>(i & 0xFFFFFF);
        if (pcm[2 * i] != v || pcm[2 * i + 1] != -v) ++mismatches;
    }
    std::printf("  records=%zu frames=%llu mismatches=%llu\n", hs.size(), static_cast<unsigned long long>(frames),
                static_cast<unsigned long long>(mismatches));
    SB_CHECK_EQ(frames, s.n);
    SB_CHECK_EQ(mismatches, 0ull);
    SB_CHECK_EQ(rd.ep.load(wire::off::rt_drops), 0ull);
}

SB_TEST(bypass_prefetch_and_offline_switch_run_mode_without_records) {
    const auto t = tag(L"mode");
    Sender s(t);
    s.shared.restore(1, false);
    SB_REQUIRE(s.worker->start());
    s.cb.set_processing(true);
    Reader rd(1, t);
    SB_REQUIRE(eventually([&] { return rd.open() == Status::ok; }));
    std::vector<wire::RecordHeader> hs;
    auto mode_is = [&](wire::RunMode m) {
        return eventually([&] { return wire::run_mode_of(rd.ep.load(wire::off::run)) == static_cast<std::uint8_t>(m); });
    };
    (void)s.block(128);
    SB_CHECK(mode_is(wire::RunMode::eligible));
    SB_CHECK(eventually([&] { return rd.read(hs) > 0; }));
    const std::pair<send::HostMode, wire::RunMode> cases[] = {{send::HostMode::prefetch, wire::RunMode::prefetch},
                                                              {send::HostMode::offline, wire::RunMode::offline}};
    for (const auto& [hm, wm] : cases) {
        hs.clear();
        for (int i = 0; i < 20; ++i) (void)s.block(256, hm);
        SB_CHECK(mode_is(wm));
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        SB_CHECK_EQ(rd.read(hs), 0);
    }
    s.shared.restore(1, true);  // bypass
    for (int i = 0; i < 5; ++i) (void)s.block(128);
    SB_CHECK(mode_is(wire::RunMode::bypass));
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    hs.clear();
    SB_CHECK_EQ(rd.read(hs), 0);
    s.shared.restore(1, false);
    (void)s.block(128);
    SB_CHECK(mode_is(wire::RunMode::eligible));
    SB_CHECK(eventually([&] { return rd.read(hs) > 0; }));
    SB_CHECK_EQ(hs.front().first_frame, 0u);  // new run starts at frame 0
}

SB_TEST(route_change_retires_old_mapping_and_creates_new_route) {
    const auto t = tag(L"route");
    Sender s(t);
    s.shared.restore(1, false);
    SB_REQUIRE(s.worker->start());
    s.cb.set_processing(true);
    Reader a(1, t);
    SB_REQUIRE(eventually([&] { return a.open() == Status::ok; }));
    s.shared.restore(2, false);
    (void)s.block(64);
    SB_CHECK(eventually([&] {
        return a.ep.load(wire::off::lifecycle) == static_cast<std::uint64_t>(wire::Lifecycle::closing);
    }));
    Reader b(2, t);
    SB_CHECK(eventually([&] { return b.open() == Status::ok; }));
    SB_CHECK_EQ(s.worker->snapshot().generations, 2u);
    s.shared.restore(0, false);
    SB_CHECK(eventually([&] {
        return b.ep.load(wire::off::lifecycle) == static_cast<std::uint64_t>(wire::Lifecycle::closing) &&
               s.worker->snapshot().status == TxStatus::off;
    }));
}

SB_TEST(second_sender_on_same_route_is_latched_conflict_without_takeover) {
    const auto t = tag(L"dup");
    Sender one(t), two(t);
    one.shared.restore(3, false);
    SB_REQUIRE(one.worker->start());
    SB_REQUIRE(eventually([&] { return one.worker->snapshot().status == TxStatus::connected_waiting; }));
    two.shared.restore(3, false);
    SB_REQUIRE(two.worker->start());
    SB_CHECK(eventually([&] { return two.worker->snapshot().status == TxStatus::conflict; }));
    // The first writer is unaffected and stays the only publisher.
    one.cb.set_processing(true);
    two.cb.set_processing(true);
    Reader rd(3, t);
    SB_REQUIRE(rd.open() == Status::ok);
    for (int i = 0; i < 50; ++i) {
        (void)one.block(128);
        (void)two.block(128);
    }
    std::vector<wire::RecordHeader> hs;
    SB_CHECK(eventually([&] { (void)rd.read(hs); return one.worker->snapshot().published_frames == one.n; }));
    SB_CHECK_EQ(rd.ep.metadata().pid, static_cast<std::uint32_t>(::GetCurrentProcessId()));
    SB_CHECK_EQ(two.worker->snapshot().published_frames, 0u);
    SB_CHECK_EQ(two.worker->snapshot().conflicts, 1u);  // latched: no repeated claims
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    SB_CHECK_EQ(two.worker->snapshot().conflicts, 1u);
    // When the first closes, the latched second does not silently adopt the route...
    one.worker->stop();
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    SB_CHECK(two.worker->snapshot().status == TxStatus::conflict);
    // ...until the user selects Off and then the route again.
    two.shared.restore(0, false);
    SB_CHECK(eventually([&] { return two.worker->snapshot().status == TxStatus::off; }));
    two.shared.restore(3, false);
    // The test reader still maps the retired generation, so its name persists: the second sender
    // retries creation and never reuses the old bytes (docs/03 "Writer lifetime" 2).
    SB_CHECK(eventually([&] { return two.worker->snapshot().stale_name_polls >= 3; }));
    SB_CHECK(two.worker->snapshot().status == TxStatus::claiming);
    rd.ep.close_view();
    SB_CHECK(eventually([&] { return two.worker->snapshot().status == TxStatus::connected_waiting ||
                                     two.worker->snapshot().status == TxStatus::publishing; }));
    SB_CHECK_EQ(two.worker->snapshot().generations, 1u);
}

// M6: the loser's own indication. The status reaches the processor through the lock-free
// SenderShared::tx_status word (forwarded to the read-only Status parameter by process()), and a
// conflict writes one transition line carrying only the non-sensitive instance token.
SB_TEST(m6_conflict_is_published_to_tx_status_and_logged_once_with_instance_token) {
    const auto t = tag(L"m6vis");
    wchar_t dir[MAX_PATH]{};
    SB_REQUIRE(::GetTempPathW(MAX_PATH, dir) > 0);
    const std::wstring report = std::wstring(dir) + L"sb-m6-transition-" + std::to_wstring(::GetCurrentProcessId()) + L".jsonl";
    (void)::DeleteFileW(report.c_str());
    Sender one(t, 48000.0, 0x1111222233334444ull), two(t, 48000.0, 0xabcdef0123456789ull, report);
    one.shared.restore(4, false);
    SB_REQUIRE(one.worker->start());
    SB_REQUIRE(eventually([&] { return one.worker->snapshot().status == TxStatus::connected_waiting; }));
    SB_CHECK_EQ(one.shared.tx_status.load(), static_cast<std::uint64_t>(TxStatus::connected_waiting));
    two.shared.restore(4, false);
    SB_REQUIRE(two.worker->start());
    SB_CHECK(eventually([&] { return two.shared.tx_status.load() == static_cast<std::uint64_t>(TxStatus::conflict); }));
    SB_CHECK_EQ(one.shared.tx_status.load(), static_cast<std::uint64_t>(TxStatus::connected_waiting));
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    two.worker->stop();
    one.worker->stop();
    FILE* f = nullptr;
    SB_REQUIRE(_wfopen_s(&f, report.c_str(), L"rb") == 0 && f);
    std::string text(4096, '\0');
    text.resize(std::fread(text.data(), 1, text.size(), f));
    std::fclose(f);
    (void)::DeleteFileW(report.c_str());
    std::size_t lines = 0, pos = 0;
    while ((pos = text.find("\"sender_transition\"", pos)) != std::string::npos) { ++lines; ++pos; }
    SB_CHECK_EQ(lines, 1u);  // transition-based: one conflict line, not one per retry
    SB_CHECK(text.find("\"status\":\"CONFLICT\"") != std::string::npos);
    SB_CHECK(text.find("\"instance\":\"abcdef0123456789\"") != std::string::npos);
    SB_CHECK(text.find("\"route\":4") != std::string::npos);
}

SB_TEST(records_older_than_100ms_are_dropped_as_stale_and_counted) {
    const auto t = tag(L"stale");
    Sender s(t);
    s.shared.restore(1, false);
    SB_REQUIRE(s.worker->start());
    s.cb.set_processing(true);
    Reader rd(1, t);
    SB_REQUIRE(eventually([&] { return rd.open() == Status::ok; }));
    g_qpc_offset = -static_cast<std::int64_t>(qpc_frequency() / 5);  // callback stamps 200 ms old
    for (int i = 0; i < 10; ++i) (void)s.block(256);
    SB_CHECK(eventually([&] { return s.worker->snapshot().stale_frames == 2560; }));
    g_qpc_offset = 0;
    SB_CHECK_EQ(rd.ep.load(wire::off::stale_drops), 2560u);
    std::vector<wire::RecordHeader> hs;
    SB_CHECK_EQ(rd.read(hs), 0);
    (void)s.block(256);
    SB_CHECK(eventually([&] { return rd.read(hs) > 0; }));
    SB_CHECK_EQ(hs.front().first_frame, 2560u);  // forward break reveals the stale span as a gap
}

SB_TEST(stop_retires_mapping_releases_lease_and_writes_optional_report) {
    const auto t = tag(L"stop");
    wchar_t dir[MAX_PATH]{};
    SB_REQUIRE(::GetTempPathW(MAX_PATH, dir) > 0);
    const std::wstring report = std::wstring(dir) + L"sb-sender-report-" + t + L".jsonl";
    ::DeleteFileW(report.c_str());
    {
        send::SenderShared shared;
        SpscRecordQueue queue{256};
        send::SenderCallback cb{shared, queue, 8192, &test_now};
        cb.setup(48000.0);
        SenderWorker::Config c;
        c.test_tag = t;
        c.sample_rate = 48000.0;
        c.report_path = report;
        SenderWorker w(shared, queue, cb.capture(), c);
        shared.restore(5, false);
        SB_REQUIRE(w.start());
        Reader rd(5, t);
        SB_REQUIRE(eventually([&] { return rd.open() == Status::ok; }));
        const auto t0 = std::chrono::steady_clock::now();
        w.stop();
        const auto us = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count();
        std::printf("  stop took %lld us\n", static_cast<long long>(us));
        SB_CHECK(us < 2'000'000);
        SB_CHECK_EQ(rd.ep.load(wire::off::lifecycle), static_cast<std::uint64_t>(wire::Lifecycle::closing));
        SB_CHECK(w.snapshot().status == TxStatus::stopped);
        WriterEndpoint other({5, t});
        DWORD e = 0;
        SB_CHECK(other.init(e) == Status::ok);
        SB_CHECK(other.claim_lease(e) == Status::ok);  // lease was released by the worker thread
        w.stop();                                       // idempotent
    }
    FILE* f = nullptr;
    SB_REQUIRE(_wfopen_s(&f, report.c_str(), L"rb") == 0 && f);
    char buf[2048]{};
    const std::size_t n = std::fread(buf, 1, sizeof(buf) - 1, f);
    std::fclose(f);
    ::DeleteFileW(report.c_str());
    SB_CHECK(n > 0 && std::string(buf).find("\"event\":\"sender_report\"") != std::string::npos);
}

// M8 (docs/12): the worker copies the callback's transport into header 88/96 as protocol 1.1,
// with the transition count starting at 0 for each generation.
SB_TEST(worker_publishes_transport_words_per_generation) {
    const auto t = tag(L"transport");
    Sender s(t);
    s.shared.restore(1, false);
    SB_REQUIRE(s.worker->start());
    s.cb.set_processing(true);
    SB_CHECK(eventually([&] { return s.worker->snapshot().status == TxStatus::connected_waiting; }));
    Reader rd(1, t);
    SB_REQUIRE(rd.open() == Status::ok);
    SB_CHECK_EQ(rd.ep.metadata().minor, wire::kMinor);
    SB_CHECK_EQ(rd.ep.load(wire::off::transport), 0ull);  // nothing realtime yet: unknown

    s.tr = {true, false};
    (void)s.block(128);
    SB_CHECK(eventually([&] { return rd.ep.load(wire::off::transport) == wire::make_transport_word(true, false, 1); }));
    s.tr = {true, true};
    (void)s.block(128);
    SB_CHECK(eventually([&] { return rd.ep.load(wire::off::transport) == wire::make_transport_word(true, true, 2); }));
    SB_CHECK(eventually([&] { return rd.ep.load(wire::off::transport_qpc) == s.shared.transport_qpc.load(); }));
    // Offline calls leave the words alone; the run mode says offline.
    s.tr = {true, false};
    (void)s.block(128, send::HostMode::offline);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    SB_CHECK_EQ(rd.ep.load(wire::off::transport), wire::make_transport_word(true, true, 2));

    // A new generation (route change) restarts the count at 0 with the current state.
    rd.ep.close_view();
    rd.ep.release_lease();
    s.shared.restore(2, false);
    (void)s.block(128);  // realtime, stopped: count 3 at the callback
    Reader rd2(2, t);
    SB_CHECK(eventually([&] { return rd2.open() == Status::ok; }));
    (void)s.block(128);
    SB_CHECK(eventually([&] {
        const std::uint64_t w = rd2.ep.load(wire::off::transport);
        return wire::classify_transport_word(w) == wire::TransportWord::stopped && wire::transport_count_of(w) <= 1;
    }));
    s.worker->stop();
}
