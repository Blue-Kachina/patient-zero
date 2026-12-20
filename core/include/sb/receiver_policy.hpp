// SPDX-License-Identifier: MIT
// Pure reader-side policy from docs/03 "Reader lifetime", "Run transition race" and
// "Gap versus corruption". No OS calls: time is passed in as raw QPC ticks so unit tests
// drive it with sb::FakeClock. platform/win wires it to real mappings.
#pragma once

#include <cstdint>

#include "sb/clock.hpp"
#include "sb/protocol.hpp"

namespace sb::rx {

inline constexpr std::uint64_t kStaleRecordMs = 100;   // reject records older than this
inline constexpr std::uint64_t kHeartbeatExpiryMs = 750;
inline constexpr std::uint64_t kFutureSkewMs = 20;     // tolerated stamp-ahead from sampling order
inline constexpr std::uint64_t kWaitingRetryMs = 250;
inline constexpr std::uint64_t kFaultRetryMs = 1000;

enum class Verdict {
    accept,          // contiguous (or first) record of the current eligible run
    accept_after_gap,// valid record after a forward break: caller resets continuity first
    skip_pre_attach, // stamped before the attachment cutoff (backlog of the worker)
    skip_stale,      // older than 100 ms
    skip_old_run,    // belongs to an earlier run: discard silently
    skip_suppressed, // current run is not eligible (bypass, prefetch, offline, waiting)
    fault,           // reversed index in one run, future stamp, invalid run word: detach
};

[[nodiscard]] const char* to_string(Verdict v) noexcept;

struct FilterStats {
    std::uint64_t accepted_records = 0, accepted_frames = 0;
    std::uint64_t gaps = 0, gap_frames = 0;
    std::uint64_t stale_records = 0, stale_frames = 0;
    std::uint64_t pre_attach_records = 0;
    std::uint64_t old_run_records = 0, suppressed_records = 0;
    std::uint64_t run_changes = 0;
};

// Classifies decoded private record copies in sequence order for one attachment.
class RecordFilter {
public:
    RecordFilter(std::uint64_t qpc_freq, std::uint64_t attach_cutoff_qpc) noexcept
        : freq_(qpc_freq), cutoff_(attach_cutoff_qpc),
          stale_ticks_(ms_to_ticks(kStaleRecordMs, qpc_freq)), skew_ticks_(ms_to_ticks(kFutureSkewMs, qpc_freq)) {}

    // header_run: run word loaded from the header after copying the record.
    // now: QPC sampled after the copy.
    Verdict classify(const wire::RecordHeader& rec, std::uint64_t header_run, std::uint64_t now) noexcept;

    [[nodiscard]] const FilterStats& stats() const noexcept { return stats_; }
    [[nodiscard]] bool has_position() const noexcept { return have_next_; }
    [[nodiscard]] std::uint64_t next_expected_frame() const noexcept { return next_; }

private:
    void restart_continuity() noexcept { have_next_ = false; }
    std::uint64_t freq_, cutoff_, stale_ticks_, skew_ticks_;
    std::uint64_t current_run_ = 0;
    bool have_next_ = false;
    std::uint64_t next_ = 0;
    FilterStats stats_;
};

// Heartbeat liveness for an attached view. The heartbeat is sampled, then `now` is sampled
// after the read so a heartbeat written between the two reads is not mistaken for future.
enum class Liveness { alive, expired, future };

[[nodiscard]] inline Liveness check_heartbeat(std::uint64_t heartbeat, std::uint64_t now_after_read,
                                              std::uint64_t freq) noexcept {
    switch (classify_stamp(now_after_read, heartbeat, ms_to_ticks(kHeartbeatExpiryMs, freq),
                           ms_to_ticks(kFutureSkewMs, freq))) {
        case StampAge::fresh: return Liveness::alive;
        case StampAge::stale: return Liveness::expired;
        case StampAge::future: return Liveness::future;
    }
    return Liveness::expired;
}

// Deadline-based retry schedule (no sleeping inside; caller waits interruptibly).
class RetryClock {
public:
    explicit RetryClock(std::uint64_t freq) noexcept : freq_(freq) {}
    void schedule(std::uint64_t now, std::uint64_t ms) noexcept { due_ = now + ms_to_ticks(ms, freq_); armed_ = true; }
    [[nodiscard]] bool due(std::uint64_t now) const noexcept { return !armed_ || now >= due_; }
    void clear() noexcept { armed_ = false; }

private:
    std::uint64_t freq_;
    std::uint64_t due_ = 0;
    bool armed_ = false;
};

}  // namespace sb::rx
