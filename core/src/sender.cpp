// SPDX-License-Identifier: MIT
#include "sb/sender.hpp"

namespace sb::send {

namespace {
[[nodiscard]] bool quantize(ParamKind kind, double x, std::uint8_t& out) noexcept {
    if (kind == ParamKind::route) return normalized_to_route(x, out);
    bool b = false;
    if (!normalized_to_bypass(x, b)) return false;
    out = b ? 1 : 0;
    return true;
}
}  // namespace

ParamScan scan_param(const ParamPoints& q, ParamKind kind, std::uint8_t current) noexcept {
    ParamScan s{};
    s.final_value = current;
    if (q.count <= 0 || q.get == nullptr) return s;
    const std::int32_t inspect = q.count > static_cast<std::int32_t>(kMaxInspectedPoints)
                                     ? static_cast<std::int32_t>(kMaxInspectedPoints)
                                     : q.count;
    std::uint8_t running = current;
    for (std::int32_t i = 0; i < inspect; ++i) {
        double x = 0.0;
        std::uint8_t v = 0;
        if (!q.get(q.ctx, i, x) || !quantize(kind, x, v)) continue;  // ignore failed / non-finite
        s.any_valid = true;
        if (v != running) ++s.transitions;
        running = v;
        s.final_value = v;
    }
    if (q.count > inspect) {
        s.overflow = true;
        double x = 0.0;
        std::uint8_t v = 0;
        if (q.get(q.ctx, q.count - 1, x) && quantize(kind, x, v)) {
            s.any_valid = true;
            if (v != running) ++s.transitions;
            s.final_value = v;
        }
    }
    return s;
}

void SenderShared::restore(std::uint8_t route, bool bypass) noexcept {
    if (route > 8) route = 0;
    std::uint64_t cur = config.load(std::memory_order_acquire);
    for (;;) {
        const std::uint64_t next = ConfigWord::pack(route, bypass, ConfigWord::revision(cur) + 1);
        if (config.compare_exchange_weak(cur, next, std::memory_order_acq_rel, std::memory_order_acquire)) return;
    }
}

PersistedSettings SenderShared::snapshot() const noexcept {
    const std::uint64_t w = config.load(std::memory_order_acquire);
    PersistedSettings s;
    s.route = ConfigWord::route(w);
    s.bypass = ConfigWord::bypass(w);
    return s;
}

void SenderCallback::set_processing(bool on) noexcept {
    if (processing_ != on) {
        processing_ = on;
        dirty_ = true;
    }
    // A host may call setProcessing(false) without a following process call: publish now.
    publish_token(HostMode::realtime);
}

bool SenderCallback::apply_params(const BlockParams& params, std::int32_t frames) noexcept {
    // Coherent snapshot taken before reading the queues.
    const std::uint64_t snap = shared_.config.load(std::memory_order_acquire);
    if (ConfigWord::revision(snap) != revision_) {
        // A restore (or our own earlier change) is newer than what this callback holds: adopt it.
        revision_ = ConfigWord::revision(snap);
        route_ = ConfigWord::route(snap);
        bypass_ = ConfigWord::bypass(snap);
        dirty_ = true;
    }
    const ParamScan rs = scan_param(params.route, ParamKind::route, route_);
    const ParamScan bs = scan_param(params.bypass, ParamKind::bypass, bypass_ ? 1 : 0);
    if (rs.overflow || bs.overflow) bump(shared_.queue_overflows);
    const bool changed = rs.transitions != 0 || bs.transitions != 0;
    bool suppress = frames > 0 && (changed || rs.overflow || bs.overflow);
    if (!changed) return suppress;

    const std::uint8_t new_route = rs.final_value;
    const bool new_bypass = bs.final_value != 0;
    if (new_route != route_ || new_bypass != bypass_) {
        std::uint64_t expected = snap;
        const std::uint64_t next = ConfigWord::pack(new_route, new_bypass, revision_ + 1);
        // One strong CAS against the pre-queue snapshot; a concurrent restore wins.
        if (shared_.config.compare_exchange_strong(expected, next, std::memory_order_acq_rel,
                                                   std::memory_order_acquire)) {
            revision_ += 1;
            route_ = new_route;
            bypass_ = new_bypass;
        } else {
            bump(shared_.restore_races);
            suppress = frames > 0 ? true : suppress;  // take the newer value on the next call
        }
    }
    // Any change, including A -> B -> A within the block, invalidates the run.
    dirty_ = true;
    return suppress;
}

void SenderCallback::publish_token(HostMode mode) noexcept {
    wire::RunMode m = wire::RunMode::eligible;
    if (!processing_ || route_ == 0 || !rate_ok_) {
        m = wire::RunMode::waiting;
    } else if (bypass_) {
        m = wire::RunMode::bypass;
    } else if (mode == HostMode::prefetch) {
        m = wire::RunMode::prefetch;
    } else if (mode != HostMode::realtime) {
        m = wire::RunMode::offline;  // offline and unknown modes never publish
    }
    const std::uint8_t route = rate_ok_ ? route_ : 0;
    const auto mode_bits = static_cast<std::uint8_t>(m);
    if (!dirty_ && token_ != 0 && PublicationToken::route(token_) == route &&
        PublicationToken::mode(token_) == mode_bits) {
        return;  // unchanged
    }
    dirty_ = false;
    serial_ = (serial_ + 1) & PublicationToken::kSerialMask;
    if (serial_ == 0) serial_ = 1;
    token_ = PublicationToken::pack(route, mode_bits, serial_);
    shared_.acked_revision.store(revision_, std::memory_order_release);
    shared_.desired_token.store(token_, std::memory_order_release);
}

}  // namespace sb::send
