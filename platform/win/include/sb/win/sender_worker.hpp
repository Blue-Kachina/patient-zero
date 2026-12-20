// SPDX-License-Identifier: MIT
// Sender worker (docs/02-architecture.md "Producer handoff", "Endpoint states"; docs/03 "Writer
// lifetime"). One per active processor. Owns the writer lease, the mapping, the heartbeat and the
// run word; drains the callback's private queue. Never called from the audio callback.
#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>

#include "sb/passthrough.hpp"
#include "sb/sender.hpp"
#include "sb/spsc_queue.hpp"

namespace sb::win {

enum class TxStatus : std::uint8_t {
    stopped,             // worker not running
    off,                 // route Off: no mapping
    unsupported_rate,    // processor rate cannot be captured: transparent, no mapping
    claiming,            // taking the writer lease / creating the mapping
    waiting_previous,    // old mapping name still alive (a reader keeps it); retrying every 100 ms
    connected_waiting,   // mapping live, callback not eligible (stopped, bypass, prefetch, offline)
    publishing,          // mapping live, eligible run
    conflict,            // another writer owns the route; latched until the route changes
    fault,               // OS error creating the mapping; retried every second
};
[[nodiscard]] const char* to_code(TxStatus s) noexcept;

struct TxSnapshot {
    TxStatus status = TxStatus::stopped;
    std::uint32_t route = 0;
    std::uint8_t wire_mode = 0;
    std::uint64_t generations = 0, runs = 0;
    std::uint64_t published_records = 0, published_frames = 0;
    std::uint64_t discarded_records = 0, discarded_frames = 0;  // token/revision/mode/no mapping
    std::uint64_t stale_records = 0, stale_frames = 0;          // > 100 ms old by callback QPC
    std::uint64_t ipc_full_records = 0;                         // ring full (reader absent/slow)
    std::uint64_t conflicts = 0, stale_name_polls = 0, create_errors = 0;
};

class SenderWorker {
public:
    struct Config {
        std::wstring test_tag;         // empty = product namespace
        double sample_rate = 0.0;      // from setupProcessing
        std::wstring report_path;      // optional user-initiated JSON report written on stop
        std::uint64_t instance_token = 0;  // non-sensitive per-instance id for report lines (M6)
    };
    SenderWorker(send::SenderShared& shared, SpscRecordQueue& queue, const CaptureFrontEnd& capture, Config cfg);
    ~SenderWorker();
    SenderWorker(const SenderWorker&) = delete;
    SenderWorker& operator=(const SenderWorker&) = delete;

    // Starts the thread. false if OS resources could not be created (caller stays pass-through).
    bool start();
    // Signals, wakes and joins. The worker retires its mapping and releases its lease on its own
    // thread before exiting. Safe to call more than once.
    void stop();
    [[nodiscard]] TxSnapshot snapshot() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace sb::win
