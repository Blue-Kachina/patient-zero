// SPDX-License-Identifier: MIT
// M6 regression: the receiver's operator log never runs on, or blocks, the worker.
// Reproducer of the defect: an earlier M6 build formatted and wrote transition lines from the
// worker thread through the sink (stdout / obs_log), and `ipc_m3a-host-stall` then saw an extra
// timing discontinuity in 6 of 6 runs. Now the worker only fills a lock-free queue slot.
#include <atomic>
#include <chrono>
#include <cstring>
#include <string>
#include <thread>

#include "sb/win/ipc.hpp"  // windows.h first
#include "sb/clock.hpp"
#include "sb/win/receiver.hpp"
#include "sbtest.hpp"

using namespace sb;
using namespace sb::win;

namespace {

std::wstring tag(const wchar_t* name) {
    return std::wstring(L"utr") + std::to_wstring(::GetCurrentProcessId()) + L"-" + name;
}

template <typename F>
bool eventually(F f, int ms = 3000) {
    for (int t = 0; t < ms; t += 2) {
        if (f()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return f();
}

// Counts submissions and the worst gap between consecutive submission calls.
class CountingSink final : public ReceiverSink {
public:
    std::uint64_t now_ns() noexcept override { return ticks_to_ns(qpc_now(), freq_); }
    bool host_format(std::uint32_t& rate, std::uint32_t& ch) noexcept override {
        rate = 48000;
        ch = 2;
        return true;
    }
    void submit(const float*, const float*, std::uint32_t, std::uint64_t) noexcept override {
        const std::uint64_t t = now_ns();
        const std::uint64_t p = last_.exchange(t);
        if (p != 0 && t - p > worst_gap_ns.load()) worst_gap_ns.store(t - p);
        submissions.fetch_add(1);
    }
    std::atomic<std::uint64_t> submissions{0}, worst_gap_ns{0};

private:
    std::uint64_t freq_ = qpc_frequency();
    std::atomic<std::uint64_t> last_{0};
};

}  // namespace

SB_TEST(m6_transition_log_is_queued_throttled_and_never_written_by_the_worker) {
    CountingSink sink;
    ReceiverEngine engine(sink, {tag(L"log"), nullptr});
    SB_REQUIRE(engine.start());
    engine.set_active(true);
    // No publisher on G: route flips produce OFF <-> WAIT transitions. Nobody consumes the log.
    // Wait until the worker has seen each flip. A fixed sleep made this depend on the system timer
    // resolution: at 15.6 ms every flip was seen, but with 1 ms resolution (raised by another
    // process) flips outran the 10 ms tick and too few transitions happened.
    for (int i = 0; i < 200; ++i) {
        const bool off = i % 2 != 0;
        engine.set_route(off ? 0u : 7u);
        SB_REQUIRE(eventually([&] { return engine.snapshot().status == (off ? RxStatus::off : RxStatus::wait); }));
    }
    engine.set_route(7);
    SB_CHECK(eventually([&] { return engine.snapshot().status == RxStatus::wait; }));
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    const RxSnapshot s = engine.snapshot();
    // Throttled per reason (new status) to one line per 10 s: INACTIVE->OFF/WAIT, then at most one
    // each for WAIT and OFF. Everything else is counted, not queued.
    SB_CHECK(s.logged_transitions >= 2 && s.logged_transitions <= 4);
    SB_CHECK(s.suppressed_logs >= 100);
    // The grid kept running while nobody drained the queue: the worker never waited on the log.
    SB_CHECK(sink.submissions.load() >= 60);
    SB_CHECK(sink.worst_gap_ns.load() < 100'000'000ull);
    // A single consumer gets the queued lines in order, plain text, then an empty queue.
    char line[192];
    std::size_t n = 0;
    std::string first;
    while (engine.pop_log_line(line, sizeof line)) {
        if (n == 0) first = line;
        SB_CHECK(std::strncmp(line, "vector ", 7) == 0);  // R3 user-facing name
        SB_CHECK(std::strstr(line, " -> ") != nullptr);
        ++n;
    }
    SB_CHECK_EQ(n, static_cast<std::size_t>(s.logged_transitions));
    SB_CHECK(first.find("INACTIVE -> ") != std::string::npos);
    SB_CHECK(!engine.pop_log_line(line, sizeof line));
    // A tiny buffer truncates safely.
    char tiny[4] = {'x', 'x', 'x', 'x'};
    SB_CHECK(!engine.pop_log_line(tiny, sizeof tiny));  // still empty
    engine.stop();
}

SB_TEST(receiver_engine_can_be_stopped_and_started_again) {
    // Reproducer: stop() set `stopping` and start() never cleared it, so a restarted worker exited
    // at once while start() still returned true (no submissions after the restart).
    CountingSink sink;
    ReceiverEngine engine(sink, {tag(L"restart"), nullptr});
    SB_REQUIRE(engine.start());
    engine.set_active(true);
    SB_CHECK(eventually([&] { return sink.submissions.load() >= 5; }));
    engine.stop();
    SB_CHECK(engine.snapshot().status == RxStatus::inactive);
    const std::uint64_t before = sink.submissions.load();
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    SB_CHECK_EQ(sink.submissions.load(), before);  // stopped means stopped

    SB_REQUIRE(engine.start());
    SB_CHECK(eventually([&] { return sink.submissions.load() >= before + 5; }));
    SB_CHECK(engine.snapshot().active);
    engine.stop();
    engine.stop();  // idempotent
}

SB_TEST(wait_timer_is_created) {
    UniqueHandle t(create_wait_timer());
    SB_CHECK(t.get() != nullptr);
}
