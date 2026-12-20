// SPDX-License-Identifier: MIT
// M3b/T09-T10 at unit level: sender callback logic without the Steinberg SDK
// (docs/04-vst3.md "Block rules", "Atomic settings and reset policy").
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <vector>

#include "sb/sender.hpp"
#include "sbtest.hpp"

using namespace sb;
using namespace sb::send;

namespace {

std::uint64_t g_now = 1000;
std::uint64_t fake_now() noexcept { return ++g_now; }

struct Points {
    std::vector<double> v;
    std::vector<bool> fail;  // per index: read fails
    void (*side_effect)(void*) = nullptr;
    void* side_ctx = nullptr;
    mutable int reads = 0;
    static bool get(const void* ctx, std::int32_t i, double& x) noexcept {
        auto* p = static_cast<const Points*>(ctx);
        ++p->reads;
        if (p->side_effect) p->side_effect(p->side_ctx);
        if (i < 0 || static_cast<std::size_t>(i) >= p->v.size()) return false;
        if (!p->fail.empty() && p->fail[static_cast<std::size_t>(i)]) return false;
        x = p->v[static_cast<std::size_t>(i)];
        return true;
    }
    [[nodiscard]] ParamPoints view() const { return {this, static_cast<std::int32_t>(v.size()), &Points::get}; }
};

double route_norm(int r) { return route_to_normalized(static_cast<std::uint8_t>(r)); }

template <typename T>
struct Rig {
    SenderShared shared;
    SpscRecordQueue queue{256};
    SenderCallback cb{shared, queue, 8192, &fake_now};
    std::vector<T> il, ir, ol, orr;
    T* in[2]{};
    T* out[2]{};
    std::uint64_t n_gen = 0;
    TransportIn tr{};  // host transport passed with every block

    explicit Rig(double rate = 48000.0) {
        cb.setup(rate);
        cb.set_processing(true);
    }
    // Fills a counter signal (exactly representable) and processes one block.
    BlockOutcome run(std::int32_t frames, const BlockParams& p = {}, HostMode m = HostMode::realtime,
                     std::uint64_t silence = 0) {
        il.assign(static_cast<std::size_t>(frames > 0 ? frames : 1), T(0));
        ir = il; ol = il; orr = il;
        for (std::int32_t i = 0; i < frames; ++i) {
            il[static_cast<std::size_t>(i)] = static_cast<T>((n_gen + static_cast<std::uint64_t>(i)) & 0xFFFFFF);
            ir[static_cast<std::size_t>(i)] = -il[static_cast<std::size_t>(i)];
        }
        if (silence & 1) std::fill(il.begin(), il.end(), T(0));
        if (silence & 2) std::fill(ir.begin(), ir.end(), T(0));
        if (frames > 0) n_gen += static_cast<std::uint64_t>(frames);
        in[0] = il.data(); in[1] = ir.data();
        out[0] = ol.data(); out[1] = orr.data();
        BlockIO<T> io;
        io.frames = frames;
        io.in = BusView<const T>{in, 2, silence, true};
        io.out = BusView<T>{out, 2, 0, true};
        return cb.process(io, p, m, tr);
    }
    bool output_identical(std::int32_t frames) const {
        return std::memcmp(il.data(), ol.data(), sizeof(T) * static_cast<std::size_t>(frames)) == 0 &&
               std::memcmp(ir.data(), orr.data(), sizeof(T) * static_cast<std::size_t>(frames)) == 0;
    }
    std::vector<LocalRecord> drain() {
        std::vector<LocalRecord> out_records;
        const std::size_t n = queue.available();
        for (std::size_t i = 0; i < n; ++i) out_records.push_back(queue.consumer_slot(i));
        queue.release(n);
        return out_records;
    }
    BlockParams route_to(int r, Points& holder) {
        holder.v = {route_norm(r)};
        BlockParams bp;
        bp.route = holder.view();
        return bp;
    }
};

}  // namespace

SB_TEST(scan_takes_last_valid_point_and_counts_transitions) {
    Points p;
    p.v = {route_norm(1), route_norm(1), route_norm(2), std::numeric_limits<double>::quiet_NaN(), route_norm(2)};
    const ParamScan s = scan_param(p.view(), ParamKind::route, 1);
    SB_CHECK(s.any_valid);
    SB_CHECK_EQ(s.final_value, 2);
    SB_CHECK_EQ(s.transitions, 1u);  // repeated identical values are not transitions
    SB_CHECK(!s.overflow);

    Points f;
    f.v = {route_norm(3), route_norm(4)};
    f.fail = {false, true};  // failed read of the last point is ignored
    const ParamScan t = scan_param(f.view(), ParamKind::route, 0);
    SB_CHECK_EQ(t.final_value, 3);

    Points b;
    b.v = {0.2, 0.7, 0.49, 0.5, -3.0, 9.0};  // clamp: -3 -> 0, 9 -> 1
    const ParamScan bs = scan_param(b.view(), ParamKind::bypass, 0);
    SB_CHECK_EQ(bs.final_value, 1);
    SB_CHECK_EQ(bs.transitions, 5u);  // 0 1 0 1 0 1
    Points none;
    const ParamScan ns = scan_param(none.view(), ParamKind::route, 5);
    SB_CHECK(!ns.any_valid && ns.final_value == 5 && ns.transitions == 0);
}

SB_TEST(scan_caps_inspection_and_reads_final_point_on_overflow) {
    Points p;
    for (int i = 0; i < 200; ++i) p.v.push_back(route_norm(1));
    p.v.back() = route_norm(6);
    const ParamScan s = scan_param(p.view(), ParamKind::route, 1);
    SB_CHECK(s.overflow);
    SB_CHECK_EQ(s.final_value, 6);
    SB_CHECK_EQ(p.reads, 65);  // 64 inspected + the explicit final point
    Points q;
    for (int i = 0; i < 64; ++i) q.v.push_back(route_norm(2));
    const ParamScan t = scan_param(q.view(), ParamKind::route, 2);
    SB_CHECK(!t.overflow && t.transitions == 0);  // identical values within the cap never suppress
}

SB_TEST(new_instance_is_off_and_never_captures) {
    Rig<float> r;
    for (int i = 0; i < 10; ++i) {
        const BlockOutcome o = r.run(128);
        SB_CHECK(!o.attempted_capture);
        SB_CHECK(r.output_identical(128));
        SB_CHECK_EQ(PublicationToken::route(o.token), 0);
        SB_CHECK_EQ(PublicationToken::mode(o.token), static_cast<std::uint8_t>(wire::RunMode::waiting));
    }
    SB_CHECK_EQ(r.queue.available(), 0u);
}

SB_TEST(route_change_in_audio_block_suppresses_block_then_captures_from_frame_zero) {
    Rig<float> r;
    Points p;
    const BlockOutcome first = r.run(256, r.route_to(1, p));
    SB_CHECK(first.suppressed && !first.attempted_capture);
    SB_CHECK(r.output_identical(256));  // monitor path untouched by suppression
    SB_CHECK_EQ(ConfigWord::route(r.shared.config.load()), 1);
    SB_CHECK_EQ(ConfigWord::revision(r.shared.config.load()), 1u);
    const BlockOutcome second = r.run(700);
    SB_CHECK(second.attempted_capture && second.capture == CaptureResult::published);
    SB_CHECK_EQ(PublicationToken::route(second.token), 1);
    SB_CHECK_EQ(PublicationToken::mode(second.token), static_cast<std::uint8_t>(wire::RunMode::eligible));
    const auto recs = r.drain();
    SB_REQUIRE((recs.size()) == (2u));  // 512 + 188
    SB_CHECK_EQ(recs[0].first_frame, 0u);
    SB_CHECK_EQ(recs[1].first_frame, 512u);
    SB_CHECK_EQ(recs[0].token, second.token);
    SB_CHECK_EQ(recs[0].config_revision, 1u);
    SB_CHECK_EQ(recs[0].qpc, recs[1].qpc);  // one clock sample per callback
    // Captured content equals the input (counter values 256..955 were the second block).
    SB_CHECK_EQ(recs[0].samples[0], 256.0f);
    SB_CHECK_EQ(recs[0].samples[1], -256.0f);
    SB_CHECK_EQ(r.shared.desired_token.load(), second.token);
}

SB_TEST(route_change_at_zero_frames_applies_without_suppression) {
    Rig<float> r;
    Points p;
    const BlockOutcome flush = r.run(0, r.route_to(2, p));
    SB_CHECK(!flush.suppressed);
    SB_CHECK_EQ(PublicationToken::route(flush.token), 2);
    const BlockOutcome a = r.run(64);
    SB_CHECK(a.attempted_capture && a.capture == CaptureResult::published);
    SB_CHECK_EQ(r.shared.zero_frame_calls.load(), 1u);
}

SB_TEST(transition_and_return_within_block_suppresses_and_invalidates_run) {
    Rig<float> r;
    Points p;
    (void)r.run(0, r.route_to(1, p));
    const BlockOutcome live = r.run(64);
    (void)r.drain();
    const std::uint64_t rev = ConfigWord::revision(r.shared.config.load());
    Points q;
    q.v = {route_norm(3), route_norm(1)};  // A -> C -> A within one block
    BlockParams bp;
    bp.route = q.view();
    const BlockOutcome o = r.run(64, bp);
    SB_CHECK(o.suppressed);
    SB_CHECK_EQ(ConfigWord::revision(r.shared.config.load()), rev);  // setting unchanged
    SB_CHECK(o.token != live.token);                                  // but the run is new
    const BlockOutcome next = r.run(64);
    const auto recs = r.drain();
    SB_REQUIRE((recs.size()) == (1u));
    SB_CHECK_EQ(recs[0].first_frame, 0u);
    SB_CHECK_EQ(recs[0].token, next.token);
}

SB_TEST(bypass_stops_capture_keeps_signal_and_multi_toggle_suppresses) {
    Rig<double> r;
    Points p;
    (void)r.run(0, r.route_to(1, p));
    SB_CHECK(r.run(128).attempted_capture);
    Points b;
    b.v = {1.0};
    BlockParams bp;
    bp.bypass = b.view();
    const BlockOutcome on = r.run(128, bp);
    SB_CHECK(on.suppressed);
    const BlockOutcome during = r.run(128);
    SB_CHECK(!during.attempted_capture);
    SB_CHECK(r.output_identical(128));
    SB_CHECK_EQ(PublicationToken::mode(during.token), static_cast<std::uint8_t>(wire::RunMode::bypass));
    Points same;
    same.v = {1.0, 1.0, 1.0};
    BlockParams sp;
    sp.bypass = same.view();
    SB_CHECK(!r.run(128, sp).suppressed);  // repeated identical bypass values never mute audio
    Points off;
    off.v = {0.0};
    BlockParams op;
    op.bypass = off.view();
    SB_CHECK(r.run(128, op).suppressed);
    SB_CHECK(r.run(128).attempted_capture);
    Points multi;
    multi.v = {1.0, 0.0};  // two transitions, ends where it started
    BlockParams mp;
    mp.bypass = multi.view();
    const BlockOutcome m = r.run(128, mp);
    SB_CHECK(m.suppressed);
    SB_CHECK(!ConfigWord::bypass(r.shared.config.load()));
}

SB_TEST(prefetch_offline_and_unknown_modes_never_capture) {
    Rig<float> r;
    Points p;
    (void)r.run(0, r.route_to(1, p));
    const BlockOutcome rt = r.run(128);
    SB_CHECK(rt.attempted_capture);
    (void)r.drain();
    const HostMode modes[] = {HostMode::prefetch, HostMode::offline, HostMode::unknown};
    const wire::RunMode wm[] = {wire::RunMode::prefetch, wire::RunMode::offline, wire::RunMode::offline};
    std::uint64_t prev = rt.token;
    for (int i = 0; i < 3; ++i) {
        const BlockOutcome o = r.run(128, {}, modes[i]);
        SB_CHECK(!o.attempted_capture);
        SB_CHECK(r.output_identical(128));
        SB_CHECK_EQ(PublicationToken::mode(o.token), static_cast<std::uint8_t>(wm[i]));
        // offline -> unknown keeps the wire mode (offline), so the token is unchanged.
        if (i < 2) SB_CHECK(o.token != prev);
        else SB_CHECK_EQ(o.token, prev);
        prev = o.token;
    }
    SB_CHECK_EQ(r.queue.available(), 0u);
    const BlockOutcome back = r.run(128);
    SB_CHECK(back.attempted_capture && back.token != rt.token);
    const auto after = r.drain();  // keep the vector alive: SB_CHECK_EQ binds by reference
    SB_CHECK(!after.empty());
    SB_CHECK_EQ(after[0].first_frame, 0u);
    SB_CHECK_EQ(r.shared.prefetch_calls.load(), 1u);
    SB_CHECK_EQ(r.shared.offline_calls.load(), 1u);
    SB_CHECK_EQ(r.shared.unknown_mode_calls.load(), 1u);
}

SB_TEST(restore_is_adopted_on_next_call_with_new_token) {
    Rig<float> r;
    Points p;
    (void)r.run(0, r.route_to(1, p));
    const BlockOutcome a = r.run(64);
    r.shared.restore(1, false);  // same visible values: revision still increments
    SB_CHECK_EQ(ConfigWord::revision(r.shared.config.load()), 2u);
    const BlockOutcome b = r.run(64);
    SB_CHECK(b.token != a.token);
    SB_CHECK_EQ(r.shared.acked_revision.load(), 2u);
    r.shared.restore(4, true);
    const BlockOutcome c = r.run(64);
    SB_CHECK_EQ(PublicationToken::route(c.token), 4);
    SB_CHECK_EQ(PublicationToken::mode(c.token), static_cast<std::uint8_t>(wire::RunMode::bypass));
    const auto s = r.shared.snapshot();
    SB_CHECK(s.route == 4 && s.bypass);
}

namespace {
SenderShared* g_race_shared = nullptr;
bool g_race_fired = false;
void restore_during_scan(void*) {
    if (!g_race_fired && g_race_shared) {
        g_race_fired = true;
        g_race_shared->restore(7, false);  // UI thread wins between snapshot and CAS
    }
}
}  // namespace

SB_TEST(restore_racing_a_queue_change_wins_and_block_is_suppressed) {
    Rig<float> r;
    Points p;
    (void)r.run(0, r.route_to(1, p));
    (void)r.run(64);
    Points q;
    q.v = {route_norm(2)};
    g_race_shared = &r.shared;
    g_race_fired = false;
    q.side_effect = &restore_during_scan;
    BlockParams bp;
    bp.route = q.view();
    const BlockOutcome o = r.run(64, bp);
    SB_CHECK(o.suppressed);
    SB_CHECK_EQ(r.shared.restore_races.load(), 1u);
    SB_CHECK_EQ(ConfigWord::route(r.shared.config.load()), 7);  // stale state never overwrote the restore
    const BlockOutcome next = r.run(64);
    SB_CHECK_EQ(PublicationToken::route(next.token), 7);
    g_race_shared = nullptr;
}

SB_TEST(set_processing_invalidates_token_and_waits) {
    Rig<float> r;
    Points p;
    (void)r.run(0, r.route_to(1, p));
    const BlockOutcome a = r.run(64);
    r.cb.set_processing(false);
    const std::uint64_t off = r.shared.desired_token.load();
    SB_CHECK_EQ(PublicationToken::mode(off), static_cast<std::uint8_t>(wire::RunMode::waiting));
    r.cb.set_processing(true);
    r.cb.set_processing(false);  // true immediately followed by false is accepted
    r.cb.set_processing(true);
    const BlockOutcome b = r.run(64);
    SB_CHECK(b.attempted_capture);
    SB_CHECK(b.token != a.token && b.token != off);
}

SB_TEST(unsupported_rate_is_transparent_and_publishes_no_route) {
    Rig<float> r(88200.0);  // not one of 44100/48000/96000
    Points p;
    (void)r.run(0, r.route_to(1, p));
    const BlockOutcome o = r.run(256);
    SB_CHECK(!o.attempted_capture);
    SB_CHECK(r.output_identical(256));
    SB_CHECK_EQ(PublicationToken::route(o.token), 0);
    SB_CHECK_EQ(ConfigWord::route(r.shared.config.load()), 1);  // setting kept for a supported rate
}

SB_TEST(m5_capture_enabled_at_44100_and_96000) {
    SB_CHECK(capture_rate_enabled(44100.0) && capture_rate_enabled(48000.0) && capture_rate_enabled(96000.0));
    SB_CHECK(!capture_rate_enabled(88200.0) && !capture_rate_enabled(32000.0) && !capture_rate_enabled(44100.5));
    for (double rate : {44100.0, 96000.0}) {
        Rig<float> r(rate);
        Points p;
        (void)r.run(0, r.route_to(1, p));
        const BlockOutcome o = r.run(256);
        SB_CHECK(o.attempted_capture);
        SB_CHECK(r.output_identical(256));
        SB_CHECK_EQ(PublicationToken::route(o.token), 1);
        SB_CHECK_EQ(r.drain().size(), 1u);
    }
}

SB_TEST(identity_and_silence_flags_preserved_in_both_precisions) {
    Rig<double> d;
    Points p;
    (void)d.run(0, d.route_to(1, p));
    const BlockOutcome o = d.run(512, {}, HostMode::realtime, 0b10);
    SB_CHECK(d.output_identical(512));
    SB_CHECK_EQ(o.out_silence, 0b10u);
    const auto recs = d.drain();
    SB_REQUIRE((recs.size()) == (1u));
    SB_CHECK_EQ(recs[0].samples[3], 0.0f);  // silent right channel captured as explicit zero
    SB_CHECK(!std::signbit(recs[0].samples[3]));
    // Doubles that are not float-representable keep their bits in the host output.
    Rig<double> e;
    (void)e.run(0, e.route_to(1, p));
    e.il.assign(64, 0.1);
    std::vector<double> l(64, 0.1), rr(64, -1.0 / 3.0), ol(64), orr(64);
    double* in[2] = {l.data(), rr.data()};
    double* out[2] = {ol.data(), orr.data()};
    BlockIO<double> io;
    io.frames = 64;
    io.in = BusView<const double>{in, 2, 0, true};
    io.out = BusView<double>{out, 2, 0, true};
    (void)e.cb.process(io, {}, HostMode::realtime);
    SB_CHECK(std::memcmp(l.data(), ol.data(), 64 * sizeof(double)) == 0);
    SB_CHECK(std::memcmp(rr.data(), orr.data(), 64 * sizeof(double)) == 0);
}

SB_TEST(parameter_only_flush_without_buses_touches_no_audio) {
    Rig<float> r;
    Points p;
    BlockIO<float> io;  // frames 0, no buses
    io.has_out_bus = false;
    const BlockOutcome o = r.cb.process(io, r.route_to(5, p), HostMode::realtime);
    SB_CHECK(o.pass == PassStatus::zero_frames && !o.suppressed);
    SB_CHECK_EQ(ConfigWord::route(r.shared.config.load()), 5);
}

SB_TEST(missing_input_zeroes_output_and_captures_nothing) {
    Rig<float> r;
    Points p;
    (void)r.run(0, r.route_to(1, p));
    std::vector<float> ol(64, 9.0f), orr(64, 9.0f);
    float* out[2] = {ol.data(), orr.data()};
    BlockIO<float> io;
    io.frames = 64;
    io.in = BusView<const float>{nullptr, 0, 0, false};
    io.out = BusView<float>{out, 2, 0, true};
    const BlockOutcome o = r.cb.process(io, {}, HostMode::realtime);
    SB_CHECK(o.pass == PassStatus::input_missing && !o.attempted_capture);
    SB_CHECK(ol[0] == 0.0f && orr[63] == 0.0f);
    SB_CHECK_EQ(o.out_silence, 0b11u);
}

SB_TEST(full_queue_drops_whole_callback_and_keeps_output) {
    Rig<float> r;
    Points p;
    (void)r.run(0, r.route_to(1, p));
    int published = 0, full = 0;
    for (int i = 0; i < 300; ++i) {
        const BlockOutcome o = r.run(512);
        SB_CHECK(r.output_identical(512));
        if (o.capture == CaptureResult::published) ++published;
        if (o.capture == CaptureResult::dropped_full) ++full;
    }
    SB_CHECK_EQ(published, 256);
    SB_CHECK_EQ(full, 44);
    SB_CHECK_EQ(r.cb.capture().frames_dropped_full(), 44u * 512u);
}

// ---- M8 transport (docs/12 "Sender") ----------------------------------------------------------

SB_TEST(transport_words_follow_realtime_calls_with_a_route) {
    Rig<float> r;
    r.tr = {true, true};
    (void)r.run(64);  // route Off: nothing is sampled or stored
    SB_CHECK_EQ(r.shared.transport_state.load(), 0ull);
    SB_CHECK_EQ(r.shared.transport_qpc.load(), 0ull);

    r.shared.restore(1, false);
    r.tr = {true, false};
    (void)r.run(64);
    SB_CHECK_EQ(r.shared.transport_state.load(), wire::make_transport_word(true, false, 1));
    const std::uint64_t q1 = r.shared.transport_qpc.load();
    SB_CHECK(q1 != 0);

    r.tr = {true, true};
    (void)r.run(64);
    SB_CHECK_EQ(r.shared.transport_state.load(), wire::make_transport_word(true, true, 2));
    (void)r.run(64);  // unchanged state: count unchanged, QPC refreshed
    SB_CHECK_EQ(r.shared.transport_state.load(), wire::make_transport_word(true, true, 2));
    SB_CHECK(r.shared.transport_qpc.load() > q1);

    // Prefetch and offline never touch the words (offline export must not look like playback).
    const std::uint64_t q2 = r.shared.transport_qpc.load();
    r.tr = {true, false};
    (void)r.run(64, {}, HostMode::prefetch);
    (void)r.run(64, {}, HostMode::offline);
    SB_CHECK_EQ(r.shared.transport_state.load(), wire::make_transport_word(true, true, 2));
    SB_CHECK_EQ(r.shared.transport_qpc.load(), q2);

    // Null process context: unknown, one more transition. Zero-frame calls refresh too.
    r.tr = {false, true};
    (void)r.run(0);
    SB_CHECK_EQ(r.shared.transport_state.load(), wire::make_transport_word(false, false, 3));
    SB_CHECK(r.shared.transport_qpc.load() > q2);
}

SB_TEST(transport_does_not_change_samples_capture_or_clock_samples) {
    Rig<double> r;
    r.shared.restore(1, false);
    (void)r.run(0);  // adopt route
    const std::uint64_t before = g_now;
    r.tr = {true, true};
    const BlockOutcome o = r.run(256);
    SB_CHECK(o.attempted_capture);
    SB_CHECK(o.capture == CaptureResult::published);
    SB_CHECK(r.output_identical(256));
    SB_CHECK_EQ(g_now - before, 1ull);  // one QPC sample shared by transport and capture
    const auto recs = r.drain();
    SB_REQUIRE(recs.size() == 1);
    SB_CHECK_EQ(recs[0].qpc, r.shared.transport_qpc.load());
    // Bypass and stopped transport: publication is unaffected by kPlaying either way.
    r.tr = {true, false};
    SB_CHECK(r.run(256).attempted_capture);
}
