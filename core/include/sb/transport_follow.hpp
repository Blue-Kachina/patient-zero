// SPDX-License-Identifier: MIT
// Transport follow (docs/12, decision R6). Pure logic: no OS calls, no allocation, no clocks of
// its own. Two pieces:
//
//  * TransportReader: turns the 1.1 header words of an attached mapping into an advisory
//    snapshot {state, count, age_ms}. Anything doubtful reads as unknown; it never detaches audio.
//  * TransportFollow: the companion's per-tick state machine that decides whether to request an
//    OBS recording start or stop. The adapter feeds it frontend events and executes its actions.
#pragma once

#include <cstddef>
#include <cstdint>

#include "sb/protocol.hpp"

namespace sb::follow {

enum class Transport : std::uint8_t { unknown = 0, stopped = 1, playing = 2 };
[[nodiscard]] const char* to_string(Transport t) noexcept;

struct TransportSnapshot {
    Transport state = Transport::unknown;
    std::uint64_t count = 0;    // transition count of the current generation (0 if never known)
    std::uint32_t age_ms = 0;   // since the sender's last realtime process call (0 if unknown)
};

inline constexpr std::uint32_t kMaxTransportAgeMs = 250;

// Reader side (OBS source worker). One per attachment: call reset() on every new attachment so a
// count regression is judged within one generation only.
class TransportReader {
public:
    struct Input {
        bool attached = false;          // a ready, live view
        std::uint16_t minor = 0;        // decoded header minor (0 = 1.0 writer, no transport)
        std::uint64_t run_word = 0;     // header run word
        std::uint64_t word = 0;         // header offset 88
        std::uint64_t qpc = 0;          // header offset 96
        std::uint64_t now_qpc = 0;      // sampled after the two loads
        std::uint64_t qpc_freq = 0;
    };

    void reset() noexcept { have_count_ = false; last_count_ = 0; }
    [[nodiscard]] TransportSnapshot update(const Input& in) noexcept;
    [[nodiscard]] std::uint64_t malformed() const noexcept { return malformed_; }

private:
    bool have_count_ = false;
    std::uint64_t last_count_ = 0;
    std::uint64_t malformed_ = 0;  // diagnostic: words rejected as malformed
};

// ---- Companion state machine ---------------------------------------------------------------

// split: start a new file without stopping the recording (OBS manual file splitting).
enum class Action : std::uint8_t { none, start, stop, split };

enum class Reason : std::uint8_t {
    none,
    started_playing,     // start: Cubase is playing
    started_short_take,  // start: play edge seen only through the transition count
    stopped_hold,        // stop: Cubase stopped for stop_hold
    stopped_unknown,     // stop: transport unknown for unknown_timeout
    holding_unknown,     // no action: owned recording held while the transport is unknown
    start_timed_out,     // no action: OBS never reported the requested start
    stop_timed_out,      // no action: OBS never reported the requested stop; may retry
    manual_stop,         // no action: a recording stopped that we did not stop; waits for Cubase stop
    released,            // no action: following turned off or the source went away; ownership dropped
    conflict,            // no action: sources in Program disagree about the transport
    split_replay,        // split: Cubase played again during an owned take (split_on_replay)
    split_refused,       // no action: OBS refused the split (manual file splitting is off)
};
[[nodiscard]] const char* to_string(Reason r) noexcept;

struct FollowSettings {
    std::uint64_t stop_hold_ns = 1'500'000'000;
    std::uint64_t unknown_timeout_ns = 60'000'000'000;
    std::uint64_t min_take_ns = 0;
    std::uint64_t request_timeout_ns = 10'000'000'000;  // start/stop never confirmed by OBS
    // No split while the current file is younger than this, so a brief "playing" between two
    // reconnects (Cubase restarts the plug-in between export ranges) cannot leave a sliver file.
    std::uint64_t min_split_ns = 2'000'000'000;
};

enum class Control : std::uint8_t {
    none,      // following is off
    one,       // following: `snapshot` is the controlling source's transport (unknown if none)
    conflict,  // sources in Program disagree about the transport: do nothing (fail closed)
};

struct FollowInput {
    std::uint64_t now_ns = 0;
    Control control = Control::none;
    TransportSnapshot snapshot{};
    bool split_on_replay = false;  // global "new file each time Cubase plays" (R9)
    // R9: changes whenever the controlling source changes. The transition count is per sender,
    // so on a new epoch the machine takes the new count as its baseline and does not act on it.
    std::uint64_t controller_epoch = 0;
};

// ---- Controller choice (R9, docs/15 Step A2) ------------------------------------------------
// With follow set OBS-wide, every Patient Zero source in Program is a candidate. The chooser keeps
// one controlling source, by key, while it stays a candidate with a known transport. Otherwise it
// takes the first candidate with a known transport; with none known it keeps the current one (or
// takes the first). Two known candidates that disagree for longer than disagree_ns fail closed.

struct Candidate {
    std::uint64_t key = 0;         // stable per source (the adapter hashes the source UUID); 0 is not valid
    TransportSnapshot snapshot{};
};

struct Choice {
    Control control = Control::none;
    TransportSnapshot snapshot{};
    std::uint64_t key = 0;         // controlling source, 0 if none
    std::uint64_t epoch = 0;       // bumped whenever `key` changes
};

class ControllerChooser {
public:
    static constexpr std::uint64_t kDefaultDisagreeNs = 1'000'000'000;
    explicit ControllerChooser(std::uint64_t disagree_ns = kDefaultDisagreeNs) noexcept
        : disagree_ns_(disagree_ns) {}

    // `list` holds `n` candidates in a stable order (the adapter sorts by source name).
    [[nodiscard]] Choice choose(bool follow_on, const Candidate* list, std::size_t n,
                                std::uint64_t now_ns) noexcept;

private:
    void set_key(std::uint64_t key) noexcept {
        if (key != key_) {
            key_ = key;
            ++epoch_;
        }
    }
    std::uint64_t disagree_ns_;
    std::uint64_t key_ = 0;
    std::uint64_t epoch_ = 0;
    bool disagreeing_ = false;
    std::uint64_t disagree_since_ = 0;
};

struct Decision {
    Action action = Action::none;
    Reason reason = Reason::none;  // nonzero when something worth one log line happened
};

class TransportFollow {
public:
    explicit TransportFollow(FollowSettings s = {}) noexcept : s_(s) {}

    // Frontend events, applied by the adapter on the tick thread in the order OBS reported them.
    void on_recording_started() noexcept;
    void on_recording_stopped() noexcept;
    // Initial state when the companion loads while a recording is already running (never owned).
    void assume_recording(bool active) noexcept { recording_ = active; owned_ = false; }
    // OBS answered a split request: true = a new file was started, false = refused.
    void on_split_result(bool ok) noexcept;

    [[nodiscard]] Decision tick(const FollowInput& in) noexcept;

    [[nodiscard]] bool recording() const noexcept { return recording_; }
    [[nodiscard]] bool owned() const noexcept { return owned_; }
    [[nodiscard]] bool start_pending() const noexcept { return start_pending_; }
    [[nodiscard]] bool stop_pending() const noexcept { return stop_pending_; }
    [[nodiscard]] bool blocked() const noexcept { return blocked_until_stopped_; }
    // M9 (docs/13): read-only views for the companion's state proc, which the OBS panel shows.
    [[nodiscard]] bool in_unknown_hold() const noexcept { return in_unknown_hold_; }
    // Time left before an owned take is stopped; 0 when no stop hold is running.
    [[nodiscard]] std::uint64_t stop_hold_left_ns(std::uint64_t now_ns) const noexcept {
        if (!in_stop_hold_ || !owned_ || !recording_) return 0;
        const std::uint64_t elapsed = now_ns >= stopped_since_ ? now_ns - stopped_since_ : 0;
        return elapsed >= s_.stop_hold_ns ? 0 : s_.stop_hold_ns - elapsed;
    }

private:
    Decision request_start(std::uint64_t now, Reason why) noexcept;
    Decision request_stop(std::uint64_t now, Reason why) noexcept;

    FollowSettings s_;
    // Event-driven state.
    bool recording_ = false;
    bool owned_ = false;
    bool start_pending_ = false;
    bool stop_pending_ = false;
    bool blocked_until_stopped_ = false;  // no restart until Cubase has been seen stopped once
    bool started_event_ = false;          // a start event awaits its first tick (take timing)
    // Tick-driven state.
    std::uint64_t pending_since_ = 0;
    std::uint64_t take_start_ = 0;        // first tick after RECORDING_STARTED
    std::uint64_t stopped_since_ = 0;
    std::uint64_t unknown_since_ = 0;
    bool in_stop_hold_ = false;
    bool in_unknown_hold_ = false;
    bool manual_note_ = false;            // report a manual stop on the next tick
    bool paused_ = false;                 // owned take: Cubase stopped or unknown since it last played
    bool split_note_ = false;             // report a refused split on the next tick
    bool split_refused_logged_ = false;
    std::uint64_t file_start_ = 0;        // take start or last split
    bool hold_logged_ = false;
    bool conflict_logged_ = false;
    Transport last_state_ = Transport::unknown;
    std::uint64_t last_count_ = 0;
    std::uint64_t epoch_ = 0;             // controller epoch of the last snapshot acted on
    Control last_control_ = Control::none;
};

}  // namespace sb::follow
