// SPDX-License-Identifier: MIT
#include "sb/win/receiver.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <optional>

#include "sb/protocol.hpp"
#include "sb/receiver_policy.hpp"
#include "sb/transport_follow.hpp"
#include "sb/wire_ring.hpp"

namespace sb::win {

const char* to_code(RxStatus s) noexcept {
    switch (s) {
        case RxStatus::inactive: return "INACTIVE";
        case RxStatus::off: return "OFF";
        case RxStatus::wait: return "WAIT";
        case RxStatus::busy: return "BUSY";
        case RxStatus::prime: return "PRIME";
        case RxStatus::live: return "LIVE";
        case RxStatus::quiet: return "QUIET";
        case RxStatus::mode: return "MODE";
        case RxStatus::format: return "FORMAT";
        case RxStatus::version: return "VERSION";
        case RxStatus::access: return "ACCESS";
        case RxStatus::stale: return "STALE";
        case RxStatus::rate: return "RATE";
    }
    return "?";
}

namespace {

constexpr std::uint64_t kRouteMask = 0xF, kActiveBit = 0x10, kRevUnit = 0x20;

// Control word: route (4 bits) | active (1 bit) | revision (59 bits).
std::uint64_t with_route(std::uint64_t w, std::uint32_t route) noexcept {
    return ((w & ~kRouteMask) | (route & kRouteMask)) + kRevUnit;
}
std::uint64_t with_active(std::uint64_t w, bool a) noexcept {
    return ((w & ~kActiveBit) | (a ? kActiveBit : 0)) + kRevUnit;
}

// Lateness histogram: 0.1 ms buckets up to 50 ms, plus overflow.
class LateHist {
public:
    void add(std::uint64_t us) noexcept {
        const std::size_t b = std::min<std::size_t>(us / 100, kBuckets - 1);
        ++h_[b];
        ++n_;
        max_ = std::max(max_, us);
    }
    [[nodiscard]] std::uint64_t pct(double p) const noexcept {
        if (!n_) return 0;
        const auto want = static_cast<std::uint64_t>(p * static_cast<double>(n_));
        std::uint64_t acc = 0;
        for (std::size_t i = 0; i < kBuckets; ++i) {
            acc += h_[i];
            if (acc > want) return (i + 1) * 100;  // upper bucket edge
        }
        return max_;
    }
    [[nodiscard]] std::uint64_t max() const noexcept { return max_; }

private:
    static constexpr std::size_t kBuckets = 501;
    std::array<std::uint64_t, kBuckets> h_{};
    std::uint64_t n_ = 0, max_ = 0;
};

}  // namespace

struct ReceiverEngine::Impl {
    ReceiverSink& sink;
    Config cfg;
    std::thread worker;
    UniqueHandle stop_ev, wake_ev, timer;
    std::atomic<std::uint64_t> desired{0};
    std::atomic<bool> stopping{false};
    bool started = false;

    // Published snapshot fields (worker writes, any thread reads).
    struct Pub {
        std::atomic<std::uint8_t> status{0}, sender_mode{0};
        std::atomic<std::uint32_t> route{0}, buffered{0}, writer_pid{0}, host_rate{0}, host_channels{0};
        std::atomic<bool> active{false};
        std::atomic<std::uint64_t> submissions{0}, audio_blocks{0}, silent_blocks{0}, partial_blocks{0};
        std::atomic<std::uint64_t> gaps{0}, gap_frames{0}, stale_records{0}, starvations{0}, quiet_drains{0},
            overruns{0};
        std::atomic<std::uint64_t> attaches{0}, detaches{0}, lease_busy{0}, faults{0};
        std::atomic<std::uint64_t> timing_discontinuities{0}, catch_up_blocks{0}, ipc_drop_delta{0};
        std::atomic<std::uint64_t> late_p50{0}, late_p95{0}, late_p99{0}, late_max{0}, submit_max{0};
        std::atomic<std::uint32_t> input_rate{0}, depth_min{0}, depth_max{0};
        std::atomic<bool> converting{false};
        std::atomic<double> correction_ppm{0.0};
        std::atomic<std::uint64_t> tail_pads{0}, tail_rejoins{0}, suspected{0}, convert_faults{0};
        std::atomic<std::uint64_t> suspected_catch_up{0};
        std::atomic<std::uint8_t> last_error{0};
        std::atomic<std::uint64_t> fade_outs{0}, fade_ins{0}, logged_transitions{0}, suppressed_logs{0};
        std::atomic<std::uint64_t> run_splices{0};
        std::atomic<std::uint8_t> transport{0};
        std::atomic<std::uint32_t> transport_age_ms{0};
        std::atomic<std::uint64_t> transport_count{0}, transport_malformed{0};
    } pub;

    // ---- worker-owned state ----
    std::uint64_t qpc_freq = qpc_frequency();
    std::optional<ReaderEndpoint> reader;
    std::optional<wire::WireReader<InterlockedWords>> ring;
    std::optional<rx::RecordFilter> filter;
    rx::Playout playout;
    rx::OutputGrid grid;
    rx::FilterStats filter_acc{};  // totals from closed attachments
    std::uint64_t ipc_base = 0, ipc_acc = 0;
    std::uint32_t route = 0;
    bool active = false;
    bool suppressed = false;
    RxStatus disconnected_status = RxStatus::wait;
    std::uint64_t reconnect_due_ns = 0;
    std::uint64_t next_format_check_ns = 0;
    bool format_ok = false;
    LateHist late;
    std::uint64_t submit_max_us = 0;
    std::uint64_t last_record_ns = 0;
    std::array<std::byte, wire::kRecordStride> scratch{};  // private record copy
    std::array<float, std::size_t{wire::kMaxFrames} * 2> frames{};
    std::array<float, std::size_t{rx::kMaxStageFrames} * 2> stage{};  // one tick's accepted input
    std::uint32_t input_rate = 0;
    std::uint64_t suspected_regular = 0, suspected_catch_up = 0;  // where early drains began
    std::array<float, rx::kQuantum> left{}, right{};
    follow::TransportReader transport;  // reset on every attachment (count is per generation)

    Impl(ReceiverSink& s, Config c) : sink(s), cfg(std::move(c)) {}

    void set_status(RxStatus s) noexcept {
        const auto old = static_cast<RxStatus>(pub.status.exchange(static_cast<std::uint8_t>(s), std::memory_order_relaxed));
        if (old == s) return;
        if (is_error_status(s)) pub.last_error.store(static_cast<std::uint8_t>(s), std::memory_order_relaxed);
        // Transition log, throttled per reason (the new status) to one line per 10 s. The worker
        // only fills a preallocated slot (no formatting, no I/O): a non-timing thread writes it.
        const std::uint64_t now = sink.now_ns();
        std::uint64_t& last = log_ns[static_cast<std::size_t>(s) % log_ns.size()];
        const std::uint64_t head = log_head.load(std::memory_order_relaxed);
        if ((last != 0 && now - last < 10'000'000'000ull) ||
            head - log_tail.load(std::memory_order_acquire) >= log_q.size()) {
            pub.suppressed_logs.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        last = now == 0 ? 1 : now;
        const std::uint64_t attaches = pub.attaches.load(std::memory_order_relaxed);
        LogItem& it = log_q[head % log_q.size()];
        it.from = old;
        it.to = s;
        it.route = route;
        it.gaps = pub.gaps.load(std::memory_order_relaxed);
        it.starvations = pub.starvations.load(std::memory_order_relaxed);
        it.reconnects = attaches ? attaches - 1 : 0;
        log_head.store(head + 1, std::memory_order_release);
        pub.logged_transitions.fetch_add(1, std::memory_order_relaxed);
    }
    std::array<std::uint64_t, 16> log_ns{};  // last log time per status (worker thread)
    struct LogItem {
        RxStatus from = RxStatus::inactive, to = RxStatus::inactive;
        std::uint32_t route = 0;
        std::uint64_t gaps = 0, starvations = 0, reconnects = 0;
    };
    std::array<LogItem, 16> log_q{};  // SPSC: worker produces, one non-timing thread consumes
    std::atomic<std::uint64_t> log_head{0}, log_tail{0};

    // Waits until `deadline_ns` on the sink clock or a control event. Returns false on stop.
    bool wait_until(std::uint64_t deadline_ns, bool infinite) noexcept {
        HANDLE hs[3] = {stop_ev.get(), wake_ev.get(), timer.get()};
        DWORD n = 2;
        if (!infinite) {
            const std::uint64_t now = sink.now_ns();
            if (deadline_ns <= now) return !stopping.load();
            const std::uint64_t ns = deadline_ns - now;
            LARGE_INTEGER due;
            due.QuadPart = -static_cast<LONGLONG>((ns + 99) / 100);  // ceiling, relative 100 ns
            if (::SetWaitableTimer(timer.get(), &due, 0, nullptr, nullptr, FALSE)) {
                n = 3;
            } else {
                // No timer: fall back to a millisecond timeout rounded up, never a fixed 1 s wait
                // that would turn every tick into a timing discontinuity.
                const std::uint64_t ms = (ns + 999'999) / 1'000'000;
                const DWORD w = ::WaitForMultipleObjects(2, hs, FALSE, ms > 1000 ? 1000 : static_cast<DWORD>(ms));
                return w != WAIT_OBJECT_0 && !stopping.load();
            }
        }
        const DWORD w = ::WaitForMultipleObjects(n, hs, FALSE, infinite ? INFINITE : 1000);
        return w != WAIT_OBJECT_0 && !stopping.load();
    }

    void disconnect(RxStatus next, std::uint64_t retry_ms) noexcept {
        if (reader && reader->live()) {
            const std::uint64_t drops = reader->load(wire::off::ipc_drops);
            ipc_acc += drops >= ipc_base ? drops - ipc_base : 0;
            pub.detaches.fetch_add(1, std::memory_order_relaxed);
        }
        if (filter) accumulate(filter->stats());
        filter.reset();
        ring.reset();
        if (reader) {
            reader->close_view();
            reader->release_lease();  // released on deactivation, route change, destruction
        }
        reader.reset();
        playout.discontinuity(rx::BreakReason::stale);
        pub.writer_pid.store(0, std::memory_order_relaxed);
        disconnected_status = next;
        reconnect_due_ns = sink.now_ns() + retry_ms * 1'000'000;
    }

    void accumulate(const rx::FilterStats& s) noexcept {
        filter_acc.gaps += s.gaps;
        filter_acc.gap_frames += s.gap_frames;
        filter_acc.stale_records += s.stale_records;
    }

    void try_connect() noexcept {
        if (sink.now_ns() < reconnect_due_ns) return;
        DWORD err = 0;
        if (!reader) {
            reader.emplace(EndpointConfig{route, cfg.test_tag});
            if (reader->init(err) != Status::ok) {
                reader.reset();
                disconnected_status = RxStatus::access;  // SID/ACL init failed: fail closed
                reconnect_due_ns = sink.now_ns() + rx::kFaultRetryMs * 1'000'000;
                return;
            }
        }
        Status st = reader->claim_lease(err);
        if (st == Status::busy) {
            pub.lease_busy.fetch_add(1, std::memory_order_relaxed);
            disconnected_status = RxStatus::busy;
            reconnect_due_ns = sink.now_ns() + rx::kWaitingRetryMs * 1'000'000;
            return;
        }
        if (st != Status::ok) {
            disconnected_status = st == Status::access_denied ? RxStatus::access : RxStatus::wait;
            reconnect_due_ns = sink.now_ns() + rx::kFaultRetryMs * 1'000'000;
            return;
        }
        st = reader->open_view(qpc_freq, err);
        if (st != Status::ok) {
            std::uint64_t retry = rx::kWaitingRetryMs;
            switch (st) {
                case Status::stale: disconnected_status = RxStatus::stale; break;
                case Status::incompatible:
                case Status::too_small: disconnected_status = RxStatus::version; retry = rx::kFaultRetryMs; break;
                case Status::access_denied: disconnected_status = RxStatus::access; retry = rx::kFaultRetryMs; break;
                default: disconnected_status = RxStatus::wait; break;
            }
            reconnect_due_ns = sink.now_ns() + retry * 1'000'000;
            return;  // lease kept; no view held while backing off
        }
        const std::uint32_t rate = reader->metadata().rate_hz;
        if (!playout.configure(cfg.converter, rate)) {
            // Unsupported rate (or not 48 kHz without a converter): refuse rather than play at
            // the wrong speed.
            reader->close_view();
            disconnected_status = RxStatus::rate;
            reconnect_due_ns = sink.now_ns() + rx::kFaultRetryMs * 1'000'000;
            return;
        }
        input_rate = rate;
        pub.input_rate.store(rate, std::memory_order_relaxed);
        ring.emplace(reader->map());
        if (!ring->valid() || !ring->attach_at_head()) {
            ring.reset();
            reader->close_view();
            pub.faults.fetch_add(1, std::memory_order_relaxed);
            disconnected_status = RxStatus::version;
            reconnect_due_ns = sink.now_ns() + rx::kFaultRetryMs * 1'000'000;
            return;
        }
        filter.emplace(qpc_freq, qpc_now());
        ipc_base = reader->load(wire::off::ipc_drops);
        playout.discontinuity(rx::BreakReason::stale);
        suppressed = false;
        last_record_ns = sink.now_ns();
        pub.writer_pid.store(reader->metadata().pid, std::memory_order_relaxed);
        transport.reset();
        pub.attaches.fetch_add(1, std::memory_order_relaxed);
    }

    // Re-attach at the live cursor after a timing discontinuity or overrun (R = W).
    void skip_to_live() noexcept {
        if (!ring) return;
        if (filter) accumulate(filter->stats());
        if (!ring->attach_at_head()) {
            disconnect(RxStatus::version, rx::kFaultRetryMs);
            return;
        }
        filter.emplace(qpc_freq, qpc_now());
    }

    // Drains at most one bounded snapshot. Returns true if new input was accepted.
    bool drain() noexcept {
        if (!reader || !ring) return false;
        const std::uint64_t lc = reader->load(wire::off::lifecycle);
        if (lc != static_cast<std::uint64_t>(wire::Lifecycle::ready)) {
            disconnect(RxStatus::wait, 0);
            return false;
        }
        switch (rx::check_heartbeat(reader->load(wire::off::heartbeat), qpc_now(), qpc_freq)) {
            case rx::Liveness::alive: break;
            case rx::Liveness::expired: disconnect(RxStatus::stale, rx::kWaitingRetryMs); return false;
            case rx::Liveness::future:
                pub.faults.fetch_add(1, std::memory_order_relaxed);
                disconnect(RxStatus::stale, rx::kFaultRetryMs);
                return false;
        }
        const std::uint64_t run_now = reader->load(wire::off::run);
        pub.sender_mode.store(wire::run_mode_of(run_now), std::memory_order_relaxed);
        const bool now_suppressed = wire::run_mode_of(run_now) != 0;
        if (now_suppressed && !suppressed) playout.discontinuity(rx::BreakReason::suppressed);
        suppressed = now_suppressed;

        const std::uint64_t w_snapshot = reader->load(wire::off::write_cursor);
        const std::uint32_t max_in = rx::max_input_frames_per_tick(input_rate ? input_rate : rx::kOutHz);
        std::uint32_t accepted_frames = 0;
        std::uint32_t staged = 0;  // contiguous accepted frames, converted once at the end
        bool any = false;
        while (ring->local_read_cursor() < w_snapshot) {
            std::uint64_t seq = 0;
            const wire::ConsumeResult cr = ring->consume_one(scratch, seq);
            if (cr == wire::ConsumeResult::empty) break;
            if (cr == wire::ConsumeResult::fault) {
                pub.faults.fetch_add(1, std::memory_order_relaxed);
                disconnect(RxStatus::version, rx::kFaultRetryMs);
                return any;
            }
            wire::RecordHeader h{};
            if (!wire::peek_record_header(scratch, h) ||
                wire::decode_record(scratch, seq, h.run, h) != wire::RecordStatus::ok) {
                pub.faults.fetch_add(1, std::memory_order_relaxed);
                disconnect(RxStatus::version, rx::kFaultRetryMs);
                return any;
            }
            const std::uint64_t header_run = reader->load(wire::off::run);
            const std::uint64_t run_changes = filter->stats().run_changes;
            const rx::Verdict v = filter->classify(h, header_run, qpc_now());
            if (v == rx::Verdict::fault) {
                pub.faults.fetch_add(1, std::memory_order_relaxed);
                disconnect(RxStatus::version, rx::kFaultRetryMs);
                return any;
            }
            if (filter->stats().run_changes != run_changes && wire::run_mode_of(header_run) == 0) {
                // docs/03 "Run transition race": the old run's staged input is converted with its
                // own history, then that history is cleared before any new-run record.
                if (staged > 0 && !playout.push(stage.data(), staged, sink.now_ns())) {
                    skip_to_live();
                    return any;
                }
                staged = 0;
                playout.run_splice();
            }
            if (v != rx::Verdict::accept && v != rx::Verdict::accept_after_gap) continue;
            if (v == rx::Verdict::accept_after_gap) {
                staged = 0;  // the old span ends here; its queued audio is discarded with it
                playout.discontinuity(rx::BreakReason::gap);
            }
            if (accepted_frames + h.frames > max_in) {
                // Live backlog beyond 100 ms: overrun. Skip to live and re-prime.
                playout.discontinuity(rx::BreakReason::overrun);
                pub.overruns.fetch_add(1, std::memory_order_relaxed);
                skip_to_live();
                return any;
            }
            for (std::uint32_t i = 0; i < h.frames; ++i) {
                (void)wire::record_frame(scratch, i, stage[2 * (staged + i)], stage[2 * (staged + i) + 1]);
            }
            staged += h.frames;
            accepted_frames += h.frames;
            last_record_ns = sink.now_ns();
            any = true;
        }
        if (staged > 0 && !playout.push(stage.data(), staged, sink.now_ns())) {
            skip_to_live();  // overrun or converter fault: history dropped, re-prime from live data
        }
        return any;
    }

    // M8: two interlocked loads per tick. A missing, stale or malformed transport reads unknown and
    // never affects the audio path.
    void publish_transport() noexcept {
        follow::TransportSnapshot t{};
        if (active && reader && reader->live() && ring) {
            follow::TransportReader::Input in;
            in.attached = true;
            in.minor = reader->metadata().minor;
            in.run_word = reader->load(wire::off::run);
            in.word = reader->load(wire::off::transport);
            in.qpc = reader->load(wire::off::transport_qpc);
            in.now_qpc = qpc_now();  // after the loads
            in.qpc_freq = qpc_freq;
            t = transport.update(in);
        }
        pub.transport_count.store(t.count, std::memory_order_relaxed);
        pub.transport_age_ms.store(t.age_ms, std::memory_order_relaxed);
        pub.transport_malformed.store(transport.malformed(), std::memory_order_relaxed);
        pub.transport.store(static_cast<std::uint8_t>(t.state), std::memory_order_release);
    }

    void publish_stats() noexcept {
        publish_transport();
        const rx::PlayoutStats& ps = playout.stats();
        pub.buffered.store(playout.buffered(), std::memory_order_relaxed);
        pub.audio_blocks.store(ps.audio_blocks, std::memory_order_relaxed);
        pub.silent_blocks.store(ps.silent_blocks, std::memory_order_relaxed);
        pub.partial_blocks.store(ps.partial_blocks, std::memory_order_relaxed);
        pub.starvations.store(ps.starvations, std::memory_order_relaxed);
        pub.quiet_drains.store(ps.quiet_drains, std::memory_order_relaxed);
        std::uint64_t gaps = filter_acc.gaps, gap_frames = filter_acc.gap_frames, stale = filter_acc.stale_records;
        if (filter) {
            gaps += filter->stats().gaps;
            gap_frames += filter->stats().gap_frames;
            stale += filter->stats().stale_records;
        }
        pub.gaps.store(gaps, std::memory_order_relaxed);
        pub.gap_frames.store(gap_frames, std::memory_order_relaxed);
        pub.stale_records.store(stale, std::memory_order_relaxed);
        std::uint64_t drops = ipc_acc;
        if (reader && reader->live()) {
            const std::uint64_t d = reader->load(wire::off::ipc_drops);
            drops += d >= ipc_base ? d - ipc_base : 0;
        }
        pub.ipc_drop_delta.store(drops, std::memory_order_relaxed);
        pub.overruns.store(std::max(pub.overruns.load(std::memory_order_relaxed), ps.overruns),
                           std::memory_order_relaxed);
        pub.late_p50.store(late.pct(0.50), std::memory_order_relaxed);
        pub.late_p95.store(late.pct(0.95), std::memory_order_relaxed);
        pub.late_p99.store(late.pct(0.99), std::memory_order_relaxed);
        pub.late_max.store(late.max(), std::memory_order_relaxed);
        pub.submit_max.store(submit_max_us, std::memory_order_relaxed);
        pub.converting.store(playout.converting(), std::memory_order_relaxed);
        pub.correction_ppm.store(playout.controller().correction_ppm(), std::memory_order_relaxed);
        pub.depth_min.store(ps.depth_min == 0xFFFFFFFFu ? 0 : ps.depth_min, std::memory_order_relaxed);
        pub.depth_max.store(ps.depth_max, std::memory_order_relaxed);
        pub.tail_pads.store(ps.tail_pads, std::memory_order_relaxed);
        pub.tail_rejoins.store(ps.tail_rejoins, std::memory_order_relaxed);
        pub.suspected.store(ps.suspected_starvations, std::memory_order_relaxed);
        pub.suspected_catch_up.store(suspected_catch_up, std::memory_order_relaxed);
        pub.convert_faults.store(ps.convert_faults, std::memory_order_relaxed);
        pub.fade_outs.store(ps.fade_outs, std::memory_order_relaxed);
        pub.fade_ins.store(ps.fade_ins, std::memory_order_relaxed);
        pub.run_splices.store(ps.run_splices, std::memory_order_relaxed);

        RxStatus s;
        if (!active) s = RxStatus::inactive;
        else if (!format_ok) s = RxStatus::format;
        else if (route == 0) s = RxStatus::off;
        else if (!reader || !reader->live() || !ring) s = disconnected_status;
        else if (suppressed) s = RxStatus::mode;
        else if (playout.mode() == rx::PlayMode::streaming || playout.mode() == rx::PlayMode::draining) s = RxStatus::live;
        else if (sink.now_ns() - last_record_ns >= rx::kQuietNs) s = RxStatus::quiet;
        else s = RxStatus::prime;
        set_status(s);
    }

    void check_format(std::uint64_t now) noexcept {
        if (now < next_format_check_ns) return;
        next_format_check_ns = now + 1'000'000'000;  // periodically, off the audio callback
        std::uint32_t rate = 0, ch = 0;
        const bool ok = sink.host_format(rate, ch);
        pub.host_rate.store(rate, std::memory_order_relaxed);
        pub.host_channels.store(ch, std::memory_order_relaxed);
        const bool good = ok && rx::host_mix_supported(rate, ch);  // R5: 44.1 or 48 kHz stereo
        if (!good && format_ok) {
            disconnect(RxStatus::wait, 0);  // release ownership while unsupported
            grid.disarm();
        }
        format_ok = good;
    }

    void submit_due(std::uint64_t n_due, bool new_input, std::uint64_t applied_rev) noexcept {
        for (std::uint64_t i = 0; i < n_due; ++i) {
            if (route == 0 || suppressed || !reader || !ring) {
                std::fill(left.begin(), left.end(), 0.0f);
                std::fill(right.begin(), right.end(), 0.0f);  // Off, suppressed or disconnected: timed zeros
            } else {
                // docs/06 judges "new input" per tick. A catch-up submission is a tick of its own, so
                // it first takes whatever became visible since the previous one (bounded like any
                // drain). Catch-up submissions keep the controller frozen.
                const bool tick_input = i == 0 ? new_input : drain();
                const std::uint64_t sus = playout.stats().suspected_starvations;
                (void)playout.render(left.data(), right.data(), tick_input, sink.now_ns(), i == 0);
                if (playout.stats().suspected_starvations != sus) {
                    (i == 0 ? suspected_regular : suspected_catch_up) += 1;
                }
            }
            const std::uint64_t before = sink.now_ns();
            const std::uint64_t due = grid.due_ns();
            late.add(before > due ? (before - due) / 1000 : 0);
            // Final check immediately before calling the host.
            if (stopping.load(std::memory_order_acquire) || (desired.load(std::memory_order_acquire) >> 5) != applied_rev) {
                return;
            }
            sink.submit(left.data(), right.data(), rx::kQuantum, grid.stamp_ns());
            const std::uint64_t took = (sink.now_ns() - before) / 1000;
            submit_max_us = std::max(submit_max_us, took);
            grid.advance();
            pub.submissions.fetch_add(1, std::memory_order_relaxed);
            if (i > 0) pub.catch_up_blocks.fetch_add(1, std::memory_order_relaxed);
        }
    }

    void run() noexcept {
        std::uint64_t applied_rev = ~std::uint64_t{0};
        std::uint64_t last_stats_ns = 0;
        while (!stopping.load(std::memory_order_acquire)) {
            const std::uint64_t d = desired.load(std::memory_order_acquire);
            if ((d >> 5) != applied_rev) {
                applied_rev = d >> 5;
                const auto want_route = static_cast<std::uint32_t>(d & kRouteMask);
                const bool want_active = (d & kActiveBit) != 0;
                if (want_route != route || !want_active) {
                    if (reader || ring) disconnect(RxStatus::wait, 0);
                    playout.discontinuity(rx::BreakReason::route_change);
                    reconnect_due_ns = 0;
                }
                route = want_route;
                if (want_active && !active) {
                    next_format_check_ns = 0;
                    format_ok = false;
                }
                if (!want_active) grid.disarm();  // keeps the last stamp for rapid reactivation
                active = want_active;
                pub.route.store(route, std::memory_order_relaxed);
                pub.active.store(active, std::memory_order_relaxed);
            }
            if (!active) {
                publish_stats();
                if (!wait_until(0, true)) break;
                continue;
            }
            const std::uint64_t now = sink.now_ns();
            check_format(now);
            if (!format_ok) {
                publish_stats();
                if (!wait_until(next_format_check_ns, false)) break;
                continue;
            }
            if (!grid.anchored()) grid.anchor(now);
            if (route != 0 && (!reader || !ring)) try_connect();
            if (now - last_stats_ns >= 50'000'000) {
                publish_stats();
                last_stats_ns = now;
            }
            const std::uint64_t n = grid.deadlines_passed(sink.now_ns());
            if (n == 0) {
                if (!wait_until(grid.due_ns(), false)) break;
                continue;
            }
            if (n > rx::kMaxSubmissionsPerTurn) {
                // Beyond the catch-up bound: discard backlog, skip to live, re-anchor at now.
                pub.timing_discontinuities.fetch_add(1, std::memory_order_relaxed);
                playout.discontinuity(rx::BreakReason::timing);
                skip_to_live();
                grid.anchor(sink.now_ns());
                continue;
            }
            const bool new_input = drain();  // read available input once for this turn
            submit_due(n, new_input, applied_rev);
            publish_stats();
        }
        // Retire: release view and lease on the owning thread.
        disconnect(RxStatus::inactive, 0);
        set_status(RxStatus::inactive);
    }
};

ReceiverEngine::ReceiverEngine(ReceiverSink& sink, Config cfg) : impl_(std::make_unique<Impl>(sink, std::move(cfg))) {}

ReceiverEngine::~ReceiverEngine() { stop(); }

bool ReceiverEngine::start() {
    Impl& m = *impl_;
    if (m.started) return true;
    m.stop_ev.reset(::CreateEventW(nullptr, TRUE, FALSE, nullptr));
    m.wake_ev.reset(::CreateEventW(nullptr, FALSE, FALSE, nullptr));
    m.timer.reset(create_wait_timer());
    if (!m.stop_ev || !m.wake_ev || !m.timer) return false;
    m.stopping.store(false, std::memory_order_release);  // a stopped engine can be started again
    try {
        m.worker = std::thread([&m] { m.run(); });
    } catch (...) {
        return false;
    }
    m.started = true;
    return true;
}

void ReceiverEngine::stop() {
    if (!impl_) return;
    Impl& m = *impl_;
    if (!m.started) return;
    m.stopping.store(true, std::memory_order_release);
    ::SetEvent(m.stop_ev.get());
    if (m.worker.joinable()) m.worker.join();
    m.started = false;
}

void ReceiverEngine::set_route(std::uint32_t route) noexcept {
    if (route > wire::kMaxRoute) route = 0;
    std::uint64_t cur = impl_->desired.load(std::memory_order_acquire);
    // No effective change: do not bump the revision (must not re-prime).
    while ((cur & kRouteMask) != route &&
           !impl_->desired.compare_exchange_weak(cur, with_route(cur, route), std::memory_order_acq_rel)) {
    }
    if (impl_->wake_ev) ::SetEvent(impl_->wake_ev.get());
}

void ReceiverEngine::set_active(bool a) noexcept {
    std::uint64_t cur = impl_->desired.load(std::memory_order_acquire);
    while (((cur & kActiveBit) != 0) != a &&
           !impl_->desired.compare_exchange_weak(cur, with_active(cur, a), std::memory_order_acq_rel)) {
    }
    if (impl_->wake_ev) ::SetEvent(impl_->wake_ev.get());
}

std::uint32_t ReceiverEngine::desired_route() const noexcept {
    return static_cast<std::uint32_t>(impl_->desired.load(std::memory_order_acquire) & kRouteMask);
}

bool ReceiverEngine::pop_log_line(char* out, std::size_t size) noexcept {
    Impl& m = *impl_;
    const std::uint64_t tail = m.log_tail.load(std::memory_order_relaxed);
    if (tail == m.log_head.load(std::memory_order_acquire) || !out || size == 0) return false;
    const Impl::LogItem it = m.log_q[tail % m.log_q.size()];
    m.log_tail.store(tail + 1, std::memory_order_release);
    const char letter = it.route >= 1 && it.route <= 8 ? static_cast<char>('A' + it.route - 1) : '-';
    std::snprintf(out, size, "vector %c: %s -> %s (gaps %llu, starvations %llu, reconnects %llu)", letter,
                  to_code(it.from), to_code(it.to), static_cast<unsigned long long>(it.gaps),
                  static_cast<unsigned long long>(it.starvations), static_cast<unsigned long long>(it.reconnects));
    return true;
}

RxSnapshot ReceiverEngine::snapshot() const noexcept {
    const auto& p = impl_->pub;
    RxSnapshot s;
    s.status = static_cast<RxStatus>(p.status.load(std::memory_order_relaxed));
    s.route = p.route.load(std::memory_order_relaxed);
    s.active = p.active.load(std::memory_order_relaxed);
    s.buffered_frames = p.buffered.load(std::memory_order_relaxed);
    s.writer_pid = p.writer_pid.load(std::memory_order_relaxed);
    s.sender_mode = p.sender_mode.load(std::memory_order_relaxed);
    s.host_rate = p.host_rate.load(std::memory_order_relaxed);
    s.host_channels = p.host_channels.load(std::memory_order_relaxed);
    s.submissions = p.submissions.load(std::memory_order_relaxed);
    s.audio_blocks = p.audio_blocks.load(std::memory_order_relaxed);
    s.silent_blocks = p.silent_blocks.load(std::memory_order_relaxed);
    s.partial_blocks = p.partial_blocks.load(std::memory_order_relaxed);
    s.gaps = p.gaps.load(std::memory_order_relaxed);
    s.gap_frames = p.gap_frames.load(std::memory_order_relaxed);
    s.stale_records = p.stale_records.load(std::memory_order_relaxed);
    s.starvations = p.starvations.load(std::memory_order_relaxed);
    s.quiet_drains = p.quiet_drains.load(std::memory_order_relaxed);
    s.overruns = p.overruns.load(std::memory_order_relaxed);
    s.attaches = p.attaches.load(std::memory_order_relaxed);
    s.detaches = p.detaches.load(std::memory_order_relaxed);
    s.lease_busy = p.lease_busy.load(std::memory_order_relaxed);
    s.faults = p.faults.load(std::memory_order_relaxed);
    s.timing_discontinuities = p.timing_discontinuities.load(std::memory_order_relaxed);
    s.catch_up_blocks = p.catch_up_blocks.load(std::memory_order_relaxed);
    s.ipc_drop_delta = p.ipc_drop_delta.load(std::memory_order_relaxed);
    s.late_p50_us = p.late_p50.load(std::memory_order_relaxed);
    s.late_p95_us = p.late_p95.load(std::memory_order_relaxed);
    s.late_p99_us = p.late_p99.load(std::memory_order_relaxed);
    s.late_max_us = p.late_max.load(std::memory_order_relaxed);
    s.submit_max_us = p.submit_max.load(std::memory_order_relaxed);
    s.input_rate = p.input_rate.load(std::memory_order_relaxed);
    s.converting = p.converting.load(std::memory_order_relaxed);
    s.correction_ppm = p.correction_ppm.load(std::memory_order_relaxed);
    s.depth_min = p.depth_min.load(std::memory_order_relaxed);
    s.depth_max = p.depth_max.load(std::memory_order_relaxed);
    s.tail_pads = p.tail_pads.load(std::memory_order_relaxed);
    s.tail_rejoins = p.tail_rejoins.load(std::memory_order_relaxed);
    s.suspected_starvations = p.suspected.load(std::memory_order_relaxed);
    s.suspected_in_catch_up = p.suspected_catch_up.load(std::memory_order_relaxed);
    s.convert_faults = p.convert_faults.load(std::memory_order_relaxed);
    s.last_error = static_cast<RxStatus>(p.last_error.load(std::memory_order_relaxed));
    s.fade_outs = p.fade_outs.load(std::memory_order_relaxed);
    s.fade_ins = p.fade_ins.load(std::memory_order_relaxed);
    s.run_splices = p.run_splices.load(std::memory_order_relaxed);
    s.logged_transitions = p.logged_transitions.load(std::memory_order_relaxed);
    s.suppressed_logs = p.suppressed_logs.load(std::memory_order_relaxed);
    s.transport = p.transport.load(std::memory_order_acquire);
    s.transport_count = p.transport_count.load(std::memory_order_relaxed);
    s.transport_age_ms = p.transport_age_ms.load(std::memory_order_relaxed);
    s.transport_malformed = p.transport_malformed.load(std::memory_order_relaxed);
    return s;
}

std::string describe(const RxSnapshot& s) {
    const char letter = s.route >= 1 && s.route <= 8 ? static_cast<char>('A' + s.route - 1) : '-';
    char b[256];
    switch (s.status) {
        case RxStatus::inactive: std::snprintf(b, sizeof b, "Inactive (not shown in any active view)."); break;
        case RxStatus::off: std::snprintf(b, sizeof b, "Select output vector A-H to capture a sender."); break;
        case RxStatus::wait: std::snprintf(b, sizeof b, "Waiting for a sender on vector %c.", letter); break;
        case RxStatus::busy:
            std::snprintf(b, sizeof b, "Vector %c is in use. Add the existing source or select another output vector.", letter);
            break;
        case RxStatus::prime: std::snprintf(b, sizeof b, "Connected to vector %c. Filling receiver buffer.", letter); break;
        case RxStatus::live:
            std::snprintf(b, sizeof b, "Vector %c - %.1f kHz stereo - %u ms buffered - %+.0f ppm - %llu gaps", letter,
                          static_cast<double>(s.input_rate) / 1000.0, static_cast<unsigned>(s.buffered_frames / 48),
                          s.correction_ppm, static_cast<unsigned long long>(s.gaps));
            break;
        case RxStatus::quiet: std::snprintf(b, sizeof b, "Connected to vector %c. Waiting for real-time audio.", letter); break;
        case RxStatus::mode: {
            static const char* names[] = {"eligible", "waiting", "bypass", "prefetch", "offline"};
            std::snprintf(b, sizeof b, "Sender on vector %c reports %s.", letter, s.sender_mode <= 4 ? names[s.sender_mode] : "unknown mode");
            break;
        }
        case RxStatus::format:
            std::snprintf(b, sizeof b, "Set OBS to 44.1 or 48 kHz stereo (now %u Hz, %u channels).", s.host_rate, s.host_channels);
            break;
        case RxStatus::version: std::snprintf(b, sizeof b, "Sender and receiver formats differ on vector %c. Install the matching pair.", letter); break;
        case RxStatus::access: std::snprintf(b, sizeof b, "Access denied on vector %c. Check Windows logon and elevation.", letter); break;
        case RxStatus::stale: std::snprintf(b, sizeof b, "Publisher on vector %c stopped responding. Reconnecting.", letter); break;
        case RxStatus::rate:
            std::snprintf(b, sizeof b, "Sender on vector %c uses an unsupported rate. Use 44.1, 48 or 96 kHz.", letter);
            break;
        default: std::snprintf(b, sizeof b, "Unknown state."); break;
    }
    return b;
}

const char* transport_text(const RxSnapshot& s) noexcept {
    return follow::to_string(static_cast<follow::Transport>(s.transport <= 2 ? s.transport : 0));
}

std::string describe_details(const RxSnapshot& s) {
    const char letter = s.route >= 1 && s.route <= 8 ? static_cast<char>('A' + s.route - 1) : '-';
    char b[1024];
    const double depth_ms_min = s.depth_min / 48.0, depth_ms_max = s.depth_max / 48.0;
    std::snprintf(
        b, sizeof b,
        "Vector %c - %s - last error %s\n"
        "Sender %.1f kHz, OBS mix %.1f kHz, pre-pop depth %u..%u frames (%.1f..%.1f ms), correction %+.1f ppm\n"
        "Lateness p99 %.1f ms, max %.1f ms\n"
        "Gaps %llu (%llu frames dropped), IPC drops %llu, stale %llu, starvations %llu, overruns %llu\n"
        "Reconnects %llu, busy %llu, timing resets %llu, fades %llu/%llu\n"
        "Transport: %s",
        letter, to_code(s.status), s.last_error == RxStatus::inactive ? "none" : to_code(s.last_error),
        static_cast<double>(s.input_rate) / 1000.0, static_cast<double>(s.host_rate) / 1000.0, s.depth_min, s.depth_max, depth_ms_min, depth_ms_max,
        s.correction_ppm, static_cast<double>(s.late_p99_us) / 1000.0, static_cast<double>(s.late_max_us) / 1000.0,
        static_cast<unsigned long long>(s.gaps), static_cast<unsigned long long>(s.gap_frames),
        static_cast<unsigned long long>(s.ipc_drop_delta), static_cast<unsigned long long>(s.stale_records),
        static_cast<unsigned long long>(s.starvations), static_cast<unsigned long long>(s.overruns),
        static_cast<unsigned long long>(s.attaches ? s.attaches - 1 : 0), static_cast<unsigned long long>(s.lease_busy),
        static_cast<unsigned long long>(s.timing_discontinuities), static_cast<unsigned long long>(s.fade_outs),
        static_cast<unsigned long long>(s.fade_ins), transport_text(s));
    return b;
}

}  // namespace sb::win
