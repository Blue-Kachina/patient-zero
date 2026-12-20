// SPDX-License-Identifier: MIT
#include "sb/receiver_policy.hpp"

namespace sb::rx {

const char* to_string(Verdict v) noexcept {
    switch (v) {
        case Verdict::accept: return "accept";
        case Verdict::accept_after_gap: return "accept_after_gap";
        case Verdict::skip_pre_attach: return "skip_pre_attach";
        case Verdict::skip_stale: return "skip_stale";
        case Verdict::skip_old_run: return "skip_old_run";
        case Verdict::skip_suppressed: return "skip_suppressed";
        case Verdict::fault: return "fault";
    }
    return "?";
}

Verdict RecordFilter::classify(const wire::RecordHeader& rec, std::uint64_t header_run, std::uint64_t now) noexcept {
    // A record always carries an eligible run word (docs/03 record table: mode must be 0).
    if (!wire::run_word_valid(rec.run) || wire::run_mode_of(rec.run) != 0) return Verdict::fault;
    if (!wire::run_word_valid(header_run)) return Verdict::fault;

    // Run transition race: adopt the header's current run; records of other runs are old.
    if (header_run != current_run_) {
        if (current_run_ != 0) ++stats_.run_changes;
        current_run_ = header_run;
        restart_continuity();
    }
    if (rec.run != header_run) {
        if (wire::run_mode_of(header_run) != 0) {
            ++stats_.suppressed_records;
            return Verdict::skip_suppressed;
        }
        ++stats_.old_run_records;
        return Verdict::skip_old_run;
    }

    switch (classify_stamp(now, rec.qpc, stale_ticks_, skew_ticks_)) {
        case StampAge::future: return Verdict::fault;
        case StampAge::stale:
            if (rec.qpc < cutoff_) {
                ++stats_.pre_attach_records;
                return Verdict::skip_pre_attach;
            }
            ++stats_.stale_records;
            stats_.stale_frames += rec.frames;
            return Verdict::skip_stale;  // keep next_: the next accepted index exposes the gap
        case StampAge::fresh: break;
    }
    if (rec.qpc < cutoff_) {
        ++stats_.pre_attach_records;
        return Verdict::skip_pre_attach;
    }

    Verdict v = Verdict::accept;
    if (have_next_) {
        if (rec.first_frame < next_) return Verdict::fault;  // reversed index within one run
        if (rec.first_frame > next_) {
            ++stats_.gaps;
            stats_.gap_frames += rec.first_frame - next_;
            v = Verdict::accept_after_gap;
        }
    }
    next_ = rec.first_frame + rec.frames;  // overflow excluded by wire::decode_record
    have_next_ = true;
    ++stats_.accepted_records;
    stats_.accepted_frames += rec.frames;
    return v;
}

}  // namespace sb::rx
