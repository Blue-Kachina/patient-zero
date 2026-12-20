// SPDX-License-Identifier: MIT
// Receiver engine (docs/05 "Worker loop", docs/06 "Output clock"). Owns one route's reader
// lease and view on its own worker thread and submits fixed 10 ms planar blocks to a sink.
// Host-neutral: the OBS adapter supplies a sink backed by obs_source_output_audio and
// os_gettime_ns; tests supply a verifying sink. M5: with a converter (Config::converter) the
// input passes through it with drift correction and 44.1/48/96 kHz senders are accepted; without
// one the M3a raw 48 kHz path remains (transport isolation tests).
#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <thread>

#include "sb/playout.hpp"
#include "sb/win/ipc.hpp"

namespace sb::win {

class ReceiverSink {
public:
    virtual ~ReceiverSink() = default;
    // Host monotonic clock in ns (OBS: os_gettime_ns). Must be the timestamp clock of submit().
    virtual std::uint64_t now_ns() noexcept = 0;
    // Current host mix format. false = audio subsystem unavailable.
    virtual bool host_format(std::uint32_t& rate_hz, std::uint32_t& channels) noexcept = 0;
    // Synchronous submission of exactly `frames` planar frames stamped at `first_frame_ns`.
    // The arrays stay valid and unmodified only for the duration of the call.
    virtual void submit(const float* left, const float* right, std::uint32_t frames,
                        std::uint64_t first_frame_ns) noexcept = 0;
};

// Operator-visible status (docs/05 "Minimum visible status messages").
enum class RxStatus : std::uint8_t {
    inactive,  // not active in any view: no output, no lease
    off,       // active, route 0: timed zeros
    wait,      // waiting for a sender on the route
    busy,      // another reader holds the route
    prime,     // connected, filling the receiver buffer
    live,      // streaming
    quiet,     // connected, no real-time audio arriving
    mode,      // sender reports bypass/prefetch/offline/waiting
    format,    // host mix is not 48 kHz stereo
    version,   // incompatible mapping
    access,    // access denied (logon/elevation)
    stale,     // publisher stopped responding
    rate,      // sender rate unsupported (or not 48 kHz on the raw path)
};
[[nodiscard]] const char* to_code(RxStatus s) noexcept;  // "OFF", "WAIT", ...
// Status values that are operator-relevant errors (kept as "last error").
[[nodiscard]] constexpr bool is_error_status(RxStatus s) noexcept {
    return s == RxStatus::busy || s == RxStatus::format || s == RxStatus::version || s == RxStatus::access ||
           s == RxStatus::stale || s == RxStatus::rate;
}

struct RxSnapshot {
    RxStatus status = RxStatus::inactive;
    std::uint32_t route = 0;
    bool active = false;
    std::uint32_t buffered_frames = 0;
    std::uint32_t writer_pid = 0;
    std::uint8_t sender_mode = 0;
    std::uint32_t host_rate = 0, host_channels = 0;
    std::uint64_t submissions = 0, audio_blocks = 0, silent_blocks = 0, partial_blocks = 0;
    std::uint64_t gaps = 0, gap_frames = 0, stale_records = 0, starvations = 0, quiet_drains = 0, overruns = 0;
    std::uint64_t attaches = 0, detaches = 0, lease_busy = 0, faults = 0;
    std::uint64_t timing_discontinuities = 0, catch_up_blocks = 0;
    std::uint64_t ipc_drop_delta = 0;
    std::uint64_t late_p50_us = 0, late_p95_us = 0, late_p99_us = 0, late_max_us = 0;
    std::uint64_t submit_max_us = 0;
    // M5 converter/controller diagnostics
    std::uint32_t input_rate = 0;
    bool converting = false;
    double correction_ppm = 0.0;
    std::uint32_t depth_min = 0, depth_max = 0;  // ready frames before a streaming pop (0 = none yet)
    std::uint64_t tail_pads = 0, tail_rejoins = 0, suspected_starvations = 0, convert_faults = 0;
    std::uint64_t suspected_in_catch_up = 0;  // of suspected_starvations: began on a catch-up submission
    // M6 diagnostics
    RxStatus last_error = RxStatus::inactive;  // last BUSY/FORMAT/VERSION/ACCESS/STALE/RATE seen (inactive = none)
    std::uint64_t fade_outs = 0, fade_ins = 0;
    std::uint64_t run_splices = 0;  // eligible run changes that cleared converter history
    std::uint64_t logged_transitions = 0, suppressed_logs = 0;
    // M8 transport (docs/12): advisory, derived per tick; unknown unless attached and eligible.
    std::uint8_t transport = 0;            // sb::follow::Transport: 0 unknown, 1 stopped, 2 playing
    std::uint64_t transport_count = 0;     // transition count of the attached generation
    std::uint32_t transport_age_ms = 0;
    std::uint64_t transport_malformed = 0; // words rejected as malformed (diagnostic)
};

class ReceiverEngine {
public:
    struct Config {
        std::wstring test_tag;  // empty = product namespace
        // Non-owning; must outlive the engine. Used only on the worker thread. nullptr = raw path.
        rx::Converter* converter = nullptr;
    };
    explicit ReceiverEngine(ReceiverSink& sink, Config cfg = {});
    ~ReceiverEngine();
    ReceiverEngine(const ReceiverEngine&) = delete;
    ReceiverEngine& operator=(const ReceiverEngine&) = delete;

    // Starts the worker (inactive). false if OS resources could not be created.
    bool start();
    // Marks stopping, signals and joins. Safe to call more than once. Never detaches.
    void stop();

    // Non-blocking control from any thread; each bumps a revision and wakes the worker.
    // Invalid routes are treated as 0 (Off). Neither call can erase the other's field.
    void set_route(std::uint32_t route) noexcept;
    void set_active(bool active) noexcept;

    [[nodiscard]] RxSnapshot snapshot() const noexcept;
    [[nodiscard]] std::uint32_t desired_route() const noexcept;

    // Operator log (M6, docs/02): status transitions, throttled by the worker to one per reason
    // per 10 s and queued lock-free (16 slots; overflow is counted as suppressed). The worker
    // never formats or writes them: a single non-timing consumer thread (the tool's main loop,
    // OBS video_tick) pops them here. Writes one plain-text line, never sample data or SIDs.
    // Returns false when the queue is empty.
    bool pop_log_line(char* out, std::size_t size) noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// Plain-text status line for properties/diagnostics. Peer text is never a format string.
[[nodiscard]] std::string describe(const RxSnapshot& s);
// Multi-line diagnostics for the properties panel (docs/02): route, connection result, last error,
// format, pre-pop depth, correction, lateness, gaps, drops, starvations, reconnects, fades.
std::string describe_details(const RxSnapshot& s);
// "playing" / "stopped" / "unknown".
[[nodiscard]] const char* transport_text(const RxSnapshot& s) noexcept;

}  // namespace sb::win
