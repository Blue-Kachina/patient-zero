// SPDX-License-Identifier: MIT
#include "sb/transport_follow.hpp"

#include "sb/clock.hpp"
#include "sb/receiver_policy.hpp"

namespace sb::follow {

const char* to_string(Transport t) noexcept {
    switch (t) {
        case Transport::unknown: return "unknown";
        case Transport::stopped: return "stopped";
        case Transport::playing: return "playing";
    }
    return "?";
}

const char* to_string(Reason r) noexcept {
    switch (r) {
        case Reason::none: return "none";
        case Reason::started_playing: return "start requested (Cubase playing)";
        case Reason::started_short_take: return "start requested (Cubase played between ticks)";
        case Reason::stopped_hold: return "stop requested (Cubase stopped for the hold time)";
        case Reason::stopped_unknown: return "stop requested (transport unknown for the timeout)";
        case Reason::holding_unknown: return "holding - transport unknown";
        case Reason::start_timed_out: return "OBS did not start recording; waiting for Cubase to stop";
        case Reason::stop_timed_out: return "OBS did not stop recording; will retry";
        case Reason::manual_stop: return "recording stopped outside follow; waiting for Cubase to stop";
        case Reason::released: return "following off; the running recording is left alone";
        case Reason::conflict: return "Patient Zero sources in Program disagree about the transport; doing nothing";
        case Reason::split_replay: return "new file requested (Cubase played again)";
        case Reason::split_refused:
            return "OBS did not split the file; turn on manual file splitting in Settings > Output > Recording";
    }
    return "?";
}

// ---- reader ---------------------------------------------------------------------------------

TransportSnapshot TransportReader::update(const Input& in) noexcept {
    TransportSnapshot s{};
    if (!in.attached || in.minor < 1 || in.qpc_freq == 0) return s;
    // Only an eligible (real-time, capturing) run carries a meaningful transport.
    if (!wire::run_word_valid(in.run_word) || wire::run_mode_of(in.run_word) != 0) return s;
    const wire::TransportWord w = wire::classify_transport_word(in.word);
    if (w == wire::TransportWord::malformed) {
        ++malformed_;
        return s;
    }
    const std::uint64_t count = wire::transport_count_of(in.word);
    if (have_count_ && count < last_count_) {  // backwards within one generation
        ++malformed_;
        return s;
    }
    have_count_ = true;
    last_count_ = count;
    if (w == wire::TransportWord::unknown || in.qpc == 0) return s;
    std::uint64_t age_ticks = 0;
    if (in.qpc > in.now_qpc) {
        // Sampling order allows a small future skew; beyond it the stamp is not trustworthy.
        if (in.qpc - in.now_qpc > ms_to_ticks(rx::kFutureSkewMs, in.qpc_freq)) {
            ++malformed_;
            return s;
        }
    } else {
        age_ticks = in.now_qpc - in.qpc;
    }
    const std::uint64_t age_ms = age_ticks / (in.qpc_freq / 1000 ? in.qpc_freq / 1000 : 1);
    s.count = count;
    s.age_ms = age_ms > 0xFFFFFFFFull ? 0xFFFFFFFFu : static_cast<std::uint32_t>(age_ms);
    if (age_ms > kMaxTransportAgeMs) return s;  // stale: suspended plug-in, stall, closed project
    s.state = w == wire::TransportWord::playing ? Transport::playing : Transport::stopped;
    return s;
}

// ---- state machine ------------------------------------------------------------------------

void TransportFollow::on_recording_started() noexcept {
    recording_ = true;
    owned_ = start_pending_;  // a recording we did not request is the user's
    start_pending_ = false;
    started_event_ = true;
    in_stop_hold_ = false;
}

void TransportFollow::on_recording_stopped() noexcept {
    if (!stop_pending_) {
        // Stopped by the user (or by OBS): never fight it. Restart only after Cubase stops once.
        blocked_until_stopped_ = true;
        manual_note_ = true;
    }
    recording_ = false;
    owned_ = false;
    stop_pending_ = false;
    in_stop_hold_ = false;
    in_unknown_hold_ = false;
    paused_ = false;
}

void TransportFollow::on_split_result(bool ok) noexcept {
    if (!ok) split_note_ = true;  // logged once per session; the take keeps recording into one file
}

Decision TransportFollow::request_start(std::uint64_t now, Reason why) noexcept {
    start_pending_ = true;
    pending_since_ = now;
    return {Action::start, why};
}

Decision TransportFollow::request_stop(std::uint64_t now, Reason why) noexcept {
    stop_pending_ = true;
    pending_since_ = now;
    in_stop_hold_ = false;
    in_unknown_hold_ = false;
    hold_logged_ = false;
    return {Action::stop, why};
}

Decision TransportFollow::tick(const FollowInput& in) noexcept {
    const std::uint64_t now = in.now_ns;
    Decision d{};
    if (started_event_) {
        take_start_ = now;
        file_start_ = now;
        started_event_ = false;
        paused_ = false;
    }
    if (split_note_) {
        split_note_ = false;
        if (!split_refused_logged_) {
            split_refused_logged_ = true;
            return {Action::none, Reason::split_refused};
        }
    }
    if (manual_note_) {
        manual_note_ = false;
        return {Action::none, Reason::manual_stop};
    }
    // A request OBS never confirmed (bad output path, encoder failure, ...).
    if (start_pending_ && now - pending_since_ >= s_.request_timeout_ns) {
        start_pending_ = false;
        blocked_until_stopped_ = true;  // no retry storm: wait for the next Cubase stop/play
        return {Action::none, Reason::start_timed_out};
    }
    if (stop_pending_ && now - pending_since_ >= s_.request_timeout_ns) {
        stop_pending_ = false;  // the hold logic below may ask again
        return {Action::none, Reason::stop_timed_out};
    }

    const Control prev_control = last_control_;
    last_control_ = in.control;
    if (in.control != Control::conflict) conflict_logged_ = false;

    if (in.control == Control::none) {
        // Following turned off or the source is gone: leave any recording running, drop ownership.
        const bool had = owned_ || start_pending_;
        owned_ = false;
        start_pending_ = false;
        in_stop_hold_ = in_unknown_hold_ = false;
        hold_logged_ = false;
        last_state_ = Transport::unknown;
        if (had || prev_control == Control::one) d.reason = Reason::released;
        return d;
    }
    if (in.control == Control::conflict) {
        in_stop_hold_ = in_unknown_hold_ = false;
        last_state_ = Transport::unknown;
        if (!conflict_logged_) {
            conflict_logged_ = true;
            d.reason = Reason::conflict;
        }
        return d;
    }

    const TransportSnapshot& t = in.snapshot;
    // R9: a new controlling source has its own transition count. Take it as the baseline and do
    // not read a count difference across two senders as a play edge.
    const bool rebased = in.controller_epoch != epoch_;
    epoch_ = in.controller_epoch;
    if (rebased) last_count_ = t.count;
    switch (t.state) {
        case Transport::unknown: {
            in_stop_hold_ = false;
            last_state_ = Transport::unknown;
            if (recording_ && owned_) paused_ = true;
            if (recording_ && owned_ && !stop_pending_) {
                if (!in_unknown_hold_) {
                    in_unknown_hold_ = true;
                    unknown_since_ = now;
                    if (!hold_logged_) {
                        hold_logged_ = true;
                        d.reason = Reason::holding_unknown;
                    }
                } else if (now - unknown_since_ >= s_.unknown_timeout_ns) {
                    return request_stop(now, Reason::stopped_unknown);
                }
            } else {
                in_unknown_hold_ = false;
            }
            return d;  // never start on unknown
        }
        case Transport::playing: {
            in_unknown_hold_ = false;
            in_stop_hold_ = false;
            hold_logged_ = false;
            last_state_ = Transport::playing;
            last_count_ = t.count;
            const bool resumed = paused_;
            paused_ = false;
            if (blocked_until_stopped_) return d;
            if (!recording_ && !start_pending_ && !stop_pending_) return request_start(now, Reason::started_playing);
            if (resumed && in.split_on_replay && recording_ && owned_ && !start_pending_ && !stop_pending_ &&
                now - file_start_ >= s_.min_split_ns) {
                file_start_ = now;
                return {Action::split, Reason::split_replay};
            }
            return d;
        }
        case Transport::stopped: {
            in_unknown_hold_ = false;
            hold_logged_ = false;
            // stop -> play -> stop between two ticks advances the count by two or more.
            const bool edge = !rebased && last_state_ == Transport::stopped && t.count >= last_count_ + 2;
            last_state_ = Transport::stopped;
            last_count_ = t.count;
            if (recording_ && owned_) paused_ = true;
            const bool was_blocked = blocked_until_stopped_;
            blocked_until_stopped_ = false;  // Cubase has been seen stopped
            if (edge) in_stop_hold_ = false;  // a play happened: the hold restarts
            if (edge && !was_blocked && !recording_ && !start_pending_ && !stop_pending_) {
                return request_start(now, Reason::started_short_take);
            }
            if (recording_ && owned_ && !stop_pending_ && !start_pending_) {
                if (!in_stop_hold_) {
                    in_stop_hold_ = true;
                    stopped_since_ = now;
                }
                const bool hold_done = now - stopped_since_ >= s_.stop_hold_ns;
                const bool take_done = now - take_start_ >= s_.min_take_ns;
                if (hold_done && take_done) return request_stop(now, Reason::stopped_hold);
            } else {
                in_stop_hold_ = false;
            }
            return d;
        }
    }
    return d;
}

// ---- controller choice (R9) -----------------------------------------------------------------

Choice ControllerChooser::choose(bool follow_on, const Candidate* list, std::size_t n,
                                 std::uint64_t now_ns) noexcept {
    Choice c{};
    if (!follow_on) {
        set_key(0);
        disagreeing_ = false;
        c.epoch = epoch_;
        return c;  // Control::none
    }
    c.control = Control::one;
    const Candidate* current = nullptr;
    const Candidate* first_known = nullptr;
    for (std::size_t i = 0; i < n; ++i) {
        if (list[i].key == 0) continue;
        if (list[i].key == key_) current = &list[i];
        if (!first_known && list[i].snapshot.state != Transport::unknown) first_known = &list[i];
    }
    const Candidate* pick = nullptr;
    if (current && current->snapshot.state != Transport::unknown) {
        pick = current;                       // (1) keep a known controller
    } else if (first_known) {
        pick = first_known;                   // (2) first known candidate
    } else if (current) {
        pick = current;                       // (3) none known: keep the current one
    } else {
        for (std::size_t i = 0; i < n && !pick; ++i)
            if (list[i].key != 0) pick = &list[i];  // (3) or take the first
    }
    set_key(pick ? pick->key : 0);            // (4) no candidate: snapshot stays unknown
    c.key = key_;
    c.epoch = epoch_;
    if (pick) c.snapshot = pick->snapshot;

    // (5) disagreement between known candidates
    bool disagree = false;
    if (pick && pick->snapshot.state != Transport::unknown) {
        for (std::size_t i = 0; i < n; ++i) {
            const Transport s = list[i].snapshot.state;
            if (list[i].key != 0 && s != Transport::unknown && s != pick->snapshot.state) disagree = true;
        }
    }
    if (!disagree) {
        disagreeing_ = false;
    } else if (!disagreeing_) {
        disagreeing_ = true;
        disagree_since_ = now_ns;
    } else if (now_ns - disagree_since_ > disagree_ns_) {
        c.control = Control::conflict;
    }
    return c;
}

}  // namespace sb::follow
