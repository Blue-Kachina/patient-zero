// SPDX-License-Identifier: MIT
#include "sb/win/sender_worker.hpp"

#include <cstdio>
#include <optional>
#include <span>
#include <thread>

#include "sb/clock.hpp"
#include "sb/protocol.hpp"
#include "sb/wire_ring.hpp"
#include "sb/win/ipc.hpp"

namespace sb::win {

const char* to_code(TxStatus s) noexcept {
    switch (s) {
        case TxStatus::stopped: return "STOPPED";
        case TxStatus::off: return "OFF";
        case TxStatus::unsupported_rate: return "RATE";
        case TxStatus::claiming: return "CLAIMING";
        case TxStatus::waiting_previous: return "WAIT_PREVIOUS";
        case TxStatus::connected_waiting: return "CONNECTED";
        case TxStatus::publishing: return "PUBLISHING";
        case TxStatus::conflict: return "CONFLICT";
        case TxStatus::fault: return "FAULT";
    }
    return "?";
}

namespace {
constexpr std::uint64_t kStaleMs = 100;
constexpr std::uint64_t kHeartbeatMs = 20;
constexpr std::uint64_t kPublishTickNs = 1'000'000;     // ~1 ms while a mapping is live
constexpr std::uint64_t kIdleTickNs = 20'000'000;       // off / conflict / unsupported
constexpr std::uint64_t kStaleNameRetryNs = 100'000'000;
constexpr std::uint64_t kFaultRetryNs = 1'000'000'000;

struct Counter {
    std::atomic<std::uint64_t> v{0};
    void add(std::uint64_t n = 1) noexcept { v.store(v.load(std::memory_order_relaxed) + n, std::memory_order_relaxed); }
    [[nodiscard]] std::uint64_t get() const noexcept { return v.load(std::memory_order_relaxed); }
};
}  // namespace

struct SenderWorker::Impl {
    send::SenderShared& shared;
    SpscRecordQueue& queue;
    const CaptureFrontEnd& capture;
    Config cfg;
    Waiter waiter;
    std::thread thread;
    std::atomic<bool> started{false};

    std::atomic<TxStatus> status{TxStatus::stopped};
    std::atomic<std::uint32_t> route_now{0};
    std::atomic<std::uint8_t> mode_now{0};
    Counter generations, runs, published_records, published_frames, discarded_records, discarded_frames,
        stale_records, stale_frames, ipc_full, conflicts, stale_name_polls, create_errors;

    Impl(send::SenderShared& s, SpscRecordQueue& q, const CaptureFrontEnd& c, Config k)
        : shared(s), queue(q), capture(c), cfg(std::move(k)) {}

    // Worker-thread state.
    std::unique_ptr<WriterEndpoint> ep;
    std::optional<wire::WireWriter<InterlockedWords>> writer;
    std::uint32_t route = 0;          // route this worker currently owns or tries to own
    bool conflict_latched = false;
    std::uint64_t claim_t0 = 0;
    std::uint64_t next_attempt = 0;
    std::uint64_t run_base = 1, run_seq = 0;
    std::uint64_t run_word = 0;
    std::uint64_t current_token = 0;
    std::uint64_t last_hb = 0;
    std::uint64_t rt_drop_seen = 0;   // callback drop total already forwarded (or baselined)
    // Transport copy (docs/12): the header count starts at 0 per generation.
    std::uint64_t transport_base = 0;          // callback transition count at generation start
    std::uint64_t transport_written = 0, transport_qpc_written = 0;

    [[nodiscard]] std::uint64_t callback_drops() const noexcept {
        return capture.frames_dropped_full() + capture.frames_dropped_bound() + capture.frames_dropped_invalid();
    }

    void set_status(TxStatus s) noexcept {
        const TxStatus old = status.exchange(s, std::memory_order_relaxed);
        shared.tx_status.store(static_cast<std::uint64_t>(s), std::memory_order_relaxed);
        if (old != s && (s == TxStatus::conflict || s == TxStatus::fault)) write_transition(s);
    }

    // Transition-based diagnostic line (docs/02, docs/05: a sender that lost arbitration needs its
    // own indication with a non-sensitive instance token). Worker thread only; optional file.
    void write_transition(TxStatus s) const {
        if (cfg.report_path.empty()) return;
        FILE* f = nullptr;
        if (_wfopen_s(&f, cfg.report_path.c_str(), L"ab") != 0 || !f) return;
        std::fprintf(f, "{\"event\":\"sender_transition\",\"status\":\"%s\",\"route\":%u,\"instance\":\"%016llx\"}\n",
                     to_code(s), route_now.load(), static_cast<unsigned long long>(cfg.instance_token));
        std::fclose(f);
    }

    void retire() noexcept {
        writer.reset();
        if (ep) {
            ep->retire();          // closing first, unmap, close
            ep->release_lease();   // on the owning thread
            ep.reset();
        }
        current_token = 0;
        run_word = 0;
    }

    // Creates the endpoint, takes the lease and a fresh generation. Returns true when live.
    bool claim(std::uint64_t now, std::uint64_t freq) {
        if (now < next_attempt) return false;
        DWORD err = 0;
        if (!ep) {
            ep = std::make_unique<WriterEndpoint>(EndpointConfig{route, cfg.test_tag});
            if (ep->init(err) != Status::ok) {
                create_errors.add();
                ep.reset();
                set_status(TxStatus::fault);
                next_attempt = now + sb::ms_to_ticks(kFaultRetryNs / 1'000'000, freq);
                return false;
            }
            const Status ls = ep->claim_lease(err);
            if (ls == Status::busy) {
                // Another writer owns the route: discard and latch (docs/02 "Conflict").
                conflicts.add();
                conflict_latched = true;
                ep.reset();
                set_status(TxStatus::conflict);
                return false;
            }
            if (ls != Status::ok) {
                create_errors.add();
                ep.reset();
                set_status(TxStatus::fault);
                next_attempt = now + sb::ms_to_ticks(kFaultRetryNs / 1'000'000, freq);
                return false;
            }
            claim_t0 = now;
            set_status(TxStatus::claiming);
        }
        std::uint64_t id = 0;
        if (!random_u64(id)) id = now;
        run_base = (id & (wire::kRunIdMask >> 8)) | 1;  // headroom for many increments
        run_seq = 0;
        const std::uint64_t first_run = wire::make_run_word(run_base, wire::RunMode::waiting);
        const Status cs = ep->create_generation(static_cast<std::uint32_t>(cfg.sample_rate), first_run, err);
        if (cs == Status::stale_name) {
            stale_name_polls.add();
            if (now - claim_t0 >= 2 * freq) set_status(TxStatus::waiting_previous);
            next_attempt = now + sb::ms_to_ticks(kStaleNameRetryNs / 1'000'000, freq);
            return false;
        }
        if (cs != Status::ok) {
            create_errors.add();
            set_status(TxStatus::fault);
            next_attempt = now + sb::ms_to_ticks(kFaultRetryNs / 1'000'000, freq);
            return false;
        }
        writer.emplace(ep->map());
        if (!writer->valid()) {
            create_errors.add();
            retire();
            set_status(TxStatus::fault);
            next_attempt = now + sb::ms_to_ticks(kFaultRetryNs / 1'000'000, freq);
            return false;
        }
        generations.add();
        run_word = first_run;
        current_token = 0;
        rt_drop_seen = callback_drops();  // counters describe this generation
        transport_base = wire::transport_count_of(shared.transport_state.load(std::memory_order_acquire));
        transport_written = transport_qpc_written = 0;  // fresh mapping bytes are zero
        last_hb = now;
        mode_now.store(static_cast<std::uint8_t>(wire::RunMode::waiting), std::memory_order_relaxed);
        set_status(TxStatus::connected_waiting);  // prepared before the first callback
        return true;
    }

    void update_run(std::uint64_t token) noexcept {
        const bool ours = PublicationToken::route(token) == route && token != 0;
        const auto mode = ours ? static_cast<wire::RunMode>(PublicationToken::mode(token)) : wire::RunMode::waiting;
        if (token == current_token && run_word != 0) return;
        current_token = token;
        ++run_seq;
        run_word = wire::make_run_word(run_base + run_seq, mode);
        ep->set_run(run_word);  // new run word before any record of the run
        runs.add();
        mode_now.store(static_cast<std::uint8_t>(mode), std::memory_order_relaxed);
        set_status(mode == wire::RunMode::eligible ? TxStatus::publishing : TxStatus::connected_waiting);
    }

    // Copies the callback's transport atomics into header 88/96 (interlocked) when they change.
    void copy_transport() noexcept {
        const std::uint64_t st = shared.transport_state.load(std::memory_order_acquire);
        const std::uint64_t q = shared.transport_qpc.load(std::memory_order_acquire);
        const std::uint64_t count = wire::transport_count_of(st);
        const std::uint64_t flags = st & wire::kTransportFlagMask;
        const std::uint64_t word = wire::make_transport_word((flags & wire::kTransportKnown) != 0,
                                                             (flags & wire::kTransportPlaying) != 0,
                                                             count >= transport_base ? count - transport_base : 0);
        if (word == transport_written && q == transport_qpc_written) return;
        ep->set_transport(word, q);
        transport_written = word;
        transport_qpc_written = q;
    }

    void drain(std::uint64_t now, std::uint64_t freq) noexcept {
        const std::size_t n = queue.available();  // one snapshot per turn
        if (n == 0) return;
        const std::uint64_t cfg_rev = ConfigWord::revision(shared.config.load(std::memory_order_acquire));
        const std::uint64_t stale_ticks = sb::ms_to_ticks(kStaleMs, freq);
        bool publishable = writer.has_value() && wire::run_mode_of(run_word) == 0 && current_token != 0;
        float payload[2 * kLocalMaxFrames];
        for (std::size_t i = 0; i < n; ++i) {
            const LocalRecord& rec = queue.consumer_slot(i);
            // Recheck the desired token before each record; a change ends publication this turn.
            if (publishable && shared.desired_token.load(std::memory_order_acquire) != current_token) publishable = false;
            if (!publishable || rec.token != current_token || rec.config_revision < cfg_rev ||
                rec.frames == 0 || rec.frames > kLocalMaxFrames) {
                discarded_records.add();
                discarded_frames.add(rec.frames);
                continue;
            }
            if (now > rec.qpc && now - rec.qpc > stale_ticks) {
                stale_records.add();
                stale_frames.add(rec.frames);
                writer->add_counter(wire::off::stale_drops, rec.frames);
                continue;
            }
            std::memcpy(payload, rec.samples, sizeof(float) * 2 * rec.frames);
            wire::RecordHeader h{};
            h.run = run_word;
            h.first_frame = rec.first_frame;
            h.qpc = rec.qpc;
            h.frames = rec.frames;
            switch (writer->publish(h, std::span<const float>(payload, std::size_t{2} * rec.frames))) {
                case wire::PublishResult::committed:
                    published_records.add();
                    published_frames.add(rec.frames);
                    break;
                case wire::PublishResult::full: ipc_full.add(); break;  // writer counted ipc_drops
                case wire::PublishResult::fault:
                    // Impossible cursor distance: stop using this generation, recreate it.
                    create_errors.add();
                    publishable = false;
                    retire();
                    set_status(TxStatus::fault);
                    next_attempt = now + sb::ms_to_ticks(kFaultRetryNs / 1'000'000, freq);
                    break;
            }
        }
        queue.release(n);  // even on overflow or discard
    }

    void run() {
        const std::uint64_t freq = qpc_frequency();
        const bool rate_ok = send::capture_rate_enabled(cfg.sample_rate);
        while (!waiter.stop_requested()) {
            const std::uint64_t now = qpc_now();
            const std::uint64_t cfg_word = shared.config.load(std::memory_order_acquire);
            const std::uint32_t want = rate_ok ? ConfigWord::route(cfg_word) : 0;
            if (want != route) {
                retire();
                route = want;
                conflict_latched = false;
                next_attempt = 0;
                route_now.store(route, std::memory_order_relaxed);
            }
            if (route == 0) {
                set_status(rate_ok ? TxStatus::off : TxStatus::unsupported_rate);
            } else if (!writer && !conflict_latched) {
                (void)claim(now, freq);
            }
            if (writer) {
                update_run(shared.desired_token.load(std::memory_order_acquire));
                if (now - last_hb >= sb::ms_to_ticks(kHeartbeatMs, freq)) {
                    ep->heartbeat(now);
                    last_hb = now;
                }
                copy_transport();
                const std::uint64_t drops = callback_drops();
                if (drops > rt_drop_seen) {
                    writer->add_counter(wire::off::rt_drops, drops - rt_drop_seen);
                    rt_drop_seen = drops;
                }
            }
            drain(now, freq);  // discards everything when no mapping is live
            const std::uint64_t wait = writer ? kPublishTickNs
                                       : (route != 0 && !conflict_latched ? kPublishTickNs * 10 : kIdleTickNs);
            waiter.wait_ns(wait);
        }
        retire();
        set_status(TxStatus::stopped);
        write_report();
    }

    void write_report() const {
        if (cfg.report_path.empty()) return;
        FILE* f = nullptr;
        if (_wfopen_s(&f, cfg.report_path.c_str(), L"ab") != 0 || !f) return;
        const auto& s = shared;
        std::fprintf(f,
                     "{\"event\":\"sender_report\",\"instance\":\"%016llx\",\"status\":\"%s\",\"rate\":%.0f,\"route\":%u,\"calls\":%llu,\"zero_frame_calls\":%llu,"
                     "\"realtime_calls\":%llu,\"prefetch_calls\":%llu,\"offline_calls\":%llu,\"unknown_mode_calls\":%llu,"
                     "\"sample64_calls\":%llu,\"min_block\":%llu,\"max_block\":%llu,\"suppressed_blocks\":%llu,"
                     "\"queue_overflows\":%llu,\"restore_races\":%llu,\"malformed_calls\":%llu,\"input_missing_calls\":%llu,"
                     "\"captured_frames\":%llu,\"dropped_full\":%llu,\"dropped_bound\":%llu,\"sanitized\":%llu,"
                     "\"generations\":%llu,\"runs\":%llu,\"published_frames\":%llu,\"discarded_frames\":%llu,"
                     "\"stale_frames\":%llu,\"ipc_full_records\":%llu,\"conflicts\":%llu}\n",
                     static_cast<unsigned long long>(cfg.instance_token), to_code(status.load()), cfg.sample_rate,
                     route_now.load(),
                     static_cast<unsigned long long>(s.calls.load()), static_cast<unsigned long long>(s.zero_frame_calls.load()),
                     static_cast<unsigned long long>(s.realtime_calls.load()), static_cast<unsigned long long>(s.prefetch_calls.load()),
                     static_cast<unsigned long long>(s.offline_calls.load()), static_cast<unsigned long long>(s.unknown_mode_calls.load()),
                     static_cast<unsigned long long>(s.sample64_calls.load()),
                     static_cast<unsigned long long>(s.min_block.load() == UINT64_MAX ? 0 : s.min_block.load()),
                     static_cast<unsigned long long>(s.max_block.load()), static_cast<unsigned long long>(s.suppressed_blocks.load()),
                     static_cast<unsigned long long>(s.queue_overflows.load()), static_cast<unsigned long long>(s.restore_races.load()),
                     static_cast<unsigned long long>(s.malformed_calls.load()), static_cast<unsigned long long>(s.input_missing_calls.load()),
                     static_cast<unsigned long long>(capture.frames_captured()),
                     static_cast<unsigned long long>(capture.frames_dropped_full()),
                     static_cast<unsigned long long>(capture.frames_dropped_bound()),
                     static_cast<unsigned long long>(capture.samples_sanitized()),
                     static_cast<unsigned long long>(generations.get()), static_cast<unsigned long long>(runs.get()),
                     static_cast<unsigned long long>(published_frames.get()), static_cast<unsigned long long>(discarded_frames.get()),
                     static_cast<unsigned long long>(stale_frames.get()), static_cast<unsigned long long>(ipc_full.get()),
                     static_cast<unsigned long long>(conflicts.get()));
        std::fclose(f);
    }
};

SenderWorker::SenderWorker(send::SenderShared& shared, SpscRecordQueue& queue, const CaptureFrontEnd& capture,
                           Config cfg)
    : impl_(std::make_unique<Impl>(shared, queue, capture, std::move(cfg))) {}

SenderWorker::~SenderWorker() { stop(); }

bool SenderWorker::start() {
    Impl& m = *impl_;
    if (m.started.load()) return true;
    if (!m.waiter.valid()) return false;
    try {
        m.thread = std::thread([&m] { m.run(); });
    } catch (...) {
        return false;
    }
    m.started.store(true);
    return true;
}

void SenderWorker::stop() {
    if (!impl_) return;
    Impl& m = *impl_;
    m.waiter.request_stop();
    if (m.thread.joinable()) m.thread.join();
    m.started.store(false);
}

TxSnapshot SenderWorker::snapshot() const noexcept {
    const Impl& m = *impl_;
    TxSnapshot s;
    s.status = m.status.load(std::memory_order_relaxed);
    s.route = m.route_now.load(std::memory_order_relaxed);
    s.wire_mode = m.mode_now.load(std::memory_order_relaxed);
    s.generations = m.generations.get();
    s.runs = m.runs.get();
    s.published_records = m.published_records.get();
    s.published_frames = m.published_frames.get();
    s.discarded_records = m.discarded_records.get();
    s.discarded_frames = m.discarded_frames.get();
    s.stale_records = m.stale_records.get();
    s.stale_frames = m.stale_frames.get();
    s.ipc_full_records = m.ipc_full.get();
    s.conflicts = m.conflicts.get();
    s.stale_name_polls = m.stale_name_polls.get();
    s.create_errors = m.create_errors.get();
    return s;
}

}  // namespace sb::win
