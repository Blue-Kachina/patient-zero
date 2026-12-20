// SPDX-License-Identifier: MIT
// sb-publish: standalone SBIPC 1.1 test writer (docs/08 M2; transport words docs/12).
//   sb-publish --route A --rate 48000 --block 128 --signal stereo-id --seconds 30 [--json]
// Test-only options:
//   --ppm X               cadence adjustment (positive = faster than nominal)
//   --tone-hz F           tones L = F, R = F + 502 Hz at -20 dBFS instead of --signal (M6 multi-route)
//   --lead-ms N           N ms of exact zeros before the signal (a sender with a stopped transport)
//   --accelerated         no real-time pacing; wait for ring room instead of dropping (paced/no-drop)
//   --frames N            stop after N frames
//   --stall-at-ms T --stall-ms D [--stall-heartbeat]   pause production (and heartbeat)
//   --die-after-records N --die-point before-commit|after-commit   TerminateProcess at a cursor boundary
//   --exit-mode graceful|abandon   abandon: exit without retiring (lease abandoned, view left ready)
//   --test-tag T          isolated test namespace (never the product namespace)
//   --poke OFF:WIDTH:VAL  after creating the generation, overwrite WIDTH (1,2,4,8) little-endian
//                         bytes at header offset OFF (< 4096) with VAL: a verification/vectors
//                         header mutation served live (M7 T22 mismatched-protocol check)
//   --transport SPEC      M8: scripted transport words, e.g. "play@2s,stop@6s,none@7s" (audio
//                         seconds). Without it the transport stays unknown (word 0), as a sender
//                         whose host gives no process context.
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <algorithm>
#include <string>
#include <vector>

#include "common.hpp"
#include "sb/protocol.hpp"
#include "sb/signals.hpp"
#include "sb/wire_ring.hpp"

using namespace sb;
using sbtool::JsonLine;

namespace {

enum class DiePoint { none, before_commit, after_commit };

struct DieHooks {
    std::uint64_t after_records = 0;  // 0 = disabled
    DiePoint point = DiePoint::none;
    std::uint64_t* committed = nullptr;
    void before_commit(std::uint64_t) noexcept {
        if (point == DiePoint::before_commit && *committed + 1 == after_records) sbtool::die_now(97);
    }
    void after_commit(std::uint64_t) noexcept {
        ++*committed;
        if (point == DiePoint::after_commit && *committed == after_records) sbtool::die_now(98);
    }
    void before_release(std::uint64_t) noexcept {}
    void after_release(std::uint64_t) noexcept {}
};

struct Options {
    std::uint32_t route = 0;
    std::uint32_t rate = 48000;
    std::uint64_t block = 128;
    signals::Kind signal = signals::Kind::stereo_id;
    double seconds = 30.0;
    double ppm = 0.0;
    std::uint64_t lead_ms = 0;  // exact digital zeros before the signal starts
    double tone_hz = 0;         // M6: distinct per-route tones, L = F, R = F + 502 Hz, -20 dBFS
    bool accelerated = false;
    std::uint64_t frames = 0;
    std::uint64_t stall_at_ms = 0, stall_ms = 0;
    bool stall_heartbeat = false;
    std::uint64_t die_after = 0;
    DiePoint die_point = DiePoint::none;
    bool abandon = false;
    bool json = false;
    std::wstring tag;
    bool poke = false;
    std::uint64_t poke_off = 0, poke_width = 0, poke_value = 0;
    sbtool::TransportSchedule transport;
};

int usage(const char* why) {
    std::fprintf(stderr, "sb-publish: %s\n", why);
    return 2;
}

}  // namespace

int main(int argc, char** argv) {
    Options o;
    sbtool::Args a(argc, argv);
    std::string s;
    if (!a.value("--route", s) || !win::parse_route_letter(s, o.route)) return usage("--route A..H required");
    std::uint64_t rate = o.rate;
    if (!a.u64("--rate", rate) || !wire::supported_rate(static_cast<std::uint32_t>(rate))) return usage("bad --rate");
    o.rate = static_cast<std::uint32_t>(rate);
    if (!a.u64("--block", o.block) || o.block == 0 || o.block > 8192) return usage("--block 1..8192");
    if (a.value("--signal", s) && !signals::parse_kind(s, o.signal)) return usage("bad --signal");
    if (!a.dbl("--seconds", o.seconds) || !(o.seconds > 0)) return usage("bad --seconds");
    if (!a.dbl("--ppm", o.ppm) || o.ppm <= -1e5 || o.ppm >= 1e5) return usage("bad --ppm");
    o.accelerated = a.flag("--accelerated");
    if (!a.u64("--lead-ms", o.lead_ms) || o.lead_ms > 3'600'000) return usage("bad --lead-ms");
    if (!a.dbl("--tone-hz", o.tone_hz) || o.tone_hz < 0 || o.tone_hz > 15000) return usage("bad --tone-hz");
    if (!a.u64("--frames", o.frames)) return usage("bad --frames");
    if (!a.u64("--stall-at-ms", o.stall_at_ms) || !a.u64("--stall-ms", o.stall_ms)) return usage("bad stall");
    o.stall_heartbeat = a.flag("--stall-heartbeat");
    if (!a.u64("--die-after-records", o.die_after)) return usage("bad --die-after-records");
    if (a.value("--die-point", s)) {
        if (s == "before-commit") o.die_point = DiePoint::before_commit;
        else if (s == "after-commit") o.die_point = DiePoint::after_commit;
        else return usage("bad --die-point");
    }
    if (a.value("--exit-mode", s)) {
        if (s == "abandon") o.abandon = true;
        else if (s != "graceful") return usage("bad --exit-mode");
    }
    if (a.value("--test-tag", s)) o.tag = sbtool::widen(s);
    if (a.value("--poke", s)) {
        char* e1 = nullptr;
        o.poke_off = std::strtoull(s.c_str(), &e1, 10);
        char* e2 = nullptr;
        o.poke_width = (e1 && *e1 == ':') ? std::strtoull(e1 + 1, &e2, 10) : 0;
        char* e3 = nullptr;
        o.poke_value = (e2 && *e2 == ':') ? std::strtoull(e2 + 1, &e3, 10) : 0;
        const bool w_ok = o.poke_width == 1 || o.poke_width == 2 || o.poke_width == 4 || o.poke_width == 8;
        if (!e3 || *e3 != 0 || !w_ok || o.poke_off + o.poke_width > 4096) return usage("--poke OFF:WIDTH:VALUE");
        o.poke = true;
    }
    if (a.value("--transport", s) && !o.transport.parse(s)) return usage("bad --transport (play@2s,stop@6s,none@7s)");
    o.json = a.flag("--json");
    if (a.leftovers(s)) return usage(("unknown argument " + s).c_str());

    win::Waiter waiter;
    if (!waiter.valid()) return usage("waiter init failed");
    sbtool::install_ctrl_handler(waiter);
    const std::uint64_t freq = win::qpc_frequency();
    const std::uint64_t t0 = win::qpc_now();
    const std::uint64_t deadline = t0 + static_cast<std::uint64_t>(o.seconds * static_cast<double>(freq));
    auto expired = [&] { return waiter.stop_requested() || win::qpc_now() >= deadline; };

    win::WriterEndpoint ep({o.route, o.tag});
    DWORD err = 0;
    if (win::Status st = ep.init(err); st != win::Status::ok) {
        JsonLine("error").str("stage", "init").str("status", win::to_string(st)).u("win32", err).emit();
        return 4;
    }
    JsonLine("starting").u("pid", ::GetCurrentProcessId()).u("route", o.route).u("rate", o.rate).u("block", o.block)
        .str("signal", signals::to_string(o.signal)).b("accelerated", o.accelerated).f("ppm", o.ppm)
        .str("namespace", o.tag.empty() ? "product" : "test").emit();

    // Writer lease. A collision is reported once and retried; never taken over.
    std::uint64_t busy = 0;
    for (;;) {
        win::Status st = ep.claim_lease(err);
        if (st == win::Status::ok) break;
        if (st == win::Status::busy) {
            if (busy++ == 0) JsonLine("writer_busy").u("route", o.route).emit();
        } else {
            JsonLine("lease_error").str("status", win::to_string(st)).u("win32", err).emit();
        }
        if (expired() || !waiter.wait_ns(250'000'000)) {
            JsonLine("summary").b("ready", false).u("writer_busy_polls", busy).emit();
            return busy ? 3 : 4;
        }
    }
    if (ep.lease_was_abandoned()) JsonLine("lease_abandoned").str("role", "writer").emit();

    std::uint64_t run_id = 0;
    if (!win::random_u64(run_id)) return usage("rng failed");
    const std::uint64_t run = wire::make_run_word(run_id & wire::kRunIdMask ? run_id & wire::kRunIdMask : 1,
                                                  wire::RunMode::eligible);
    // Stale-name retry every 100 ms, interruptible; "waiting for previous reader" after 2 s.
    const std::uint64_t create_t0 = win::qpc_now();
    bool waiting_reported = false;
    std::uint64_t stale_polls = 0, denied = 0;
    for (;;) {
        win::Status st = ep.create_generation(o.rate, run, err);
        if (st == win::Status::ok) break;
        if (st == win::Status::stale_name) {
            ++stale_polls;
            if (!waiting_reported && win::qpc_now() - create_t0 >= 2 * freq) {
                JsonLine("waiting_previous_reader").u("route", o.route).emit();
                waiting_reported = true;
            }
        } else {
            if (denied++ == 0) JsonLine("create_error").str("status", win::to_string(st)).u("win32", err).emit();
        }
        if (expired() || !waiter.wait_ns(st == win::Status::stale_name ? 100'000'000 : 1'000'000'000)) {
            JsonLine("summary").b("ready", false).u("stale_name_polls", stale_polls).u("create_errors", denied).emit();
            ep.release_lease();
            return 5;
        }
    }
    if (o.poke) {
        MutBytes m = ep.map();
        unsigned char le[8];
        for (unsigned i = 0; i < 8; ++i) le[i] = static_cast<unsigned char>(o.poke_value >> (8 * i));
        std::memcpy(m.data() + o.poke_off, le, static_cast<std::size_t>(o.poke_width));
        JsonLine("poked").u("offset", o.poke_off).u("width", o.poke_width).u("value", o.poke_value).emit();
    }
    const wire::HeaderMetadata& md = ep.metadata();
    JsonLine("ready").u("pid", md.pid).u("route", o.route).str("generation", sbtool::hex(md.generation.data(), 16))
        .u("run_id", wire::run_id_of(run)).u("stale_name_polls", stale_polls)
        .f("ms_to_ready", sbtool::ticks_to_ms(win::qpc_now() - t0, freq)).emit();

    std::uint64_t committed = 0;
    DieHooks hooks{o.die_after, o.die_point, &committed};
    wire::WireWriter<win::InterlockedWords, DieHooks> writer(ep.map(), hooks);
    if (!writer.valid()) return usage("writer view invalid");

    std::vector<float> buf(static_cast<std::size_t>(std::min<std::uint64_t>(o.block, wire::kMaxFrames)) * 2);
    const double period_ticks = static_cast<double>(o.block) * static_cast<double>(freq) /
                                static_cast<double>(o.rate) / (1.0 + o.ppm * 1e-6);
    std::uint64_t frame = 0, records = 0, full = 0, full_frames = 0, room_waits = 0, faults = 0;
    std::uint64_t callbacks = 0, last_hb = 0;
    const std::uint64_t stream_t0 = win::qpc_now();
    const std::uint64_t stall_begin = stream_t0 + sb::ms_to_ticks(o.stall_at_ms, freq);
    const std::uint64_t stall_end = stall_begin + sb::ms_to_ticks(o.stall_ms, freq);
    const bool stall_enabled = o.stall_ms > 0;
    bool stall_reported = false;
    double next_tick = static_cast<double>(stream_t0);  // absolute schedule, resynced after a stall

    std::uint64_t transport_word = 0;
    bool transport_started = false;
    while (!expired() && (o.frames == 0 || frame < o.frames)) {
        std::uint64_t now = win::qpc_now();
        const bool stalled = stall_enabled && now >= stall_begin && now < stall_end;
        if (!(stalled && o.stall_heartbeat) && now - last_hb >= freq / 50) {  // every 20 ms
            ep.heartbeat(now);
            last_hb = now;
        }
        if (stalled) {
            if (!stall_reported) {
                JsonLine("stall").u("ms", o.stall_ms).b("heartbeat_stopped", o.stall_heartbeat).emit();
                stall_reported = true;
            }
            waiter.wait_ns(1'000'000);
            next_tick = static_cast<double>(win::qpc_now());
            continue;
        }
        // One "callback" of o.block frames, split into <=512-frame records.
        std::uint64_t done = 0;
        const std::uint64_t block = o.frames ? std::min(o.block, o.frames - frame) : o.block;
        const std::uint64_t cb_qpc = win::qpc_now();
        if (!o.transport.empty()) {  // one transport refresh per "callback", like the sender
            bool known = false, playing = false;
            o.transport.at(static_cast<double>(frame) / o.rate, known, playing);
            const std::uint64_t flags = wire::make_transport_word(known, playing, 0);
            if (flags != (transport_word & wire::kTransportFlagMask) || !transport_started) {
                transport_word = wire::make_transport_word(known, playing,
                                                           transport_started ? wire::transport_count_of(transport_word) + 1 : 0);
                transport_started = true;
                JsonLine("transport").str("state", playing ? "playing" : known ? "stopped" : "unknown")
                    .u("count", wire::transport_count_of(transport_word)).u("qpc", cb_qpc)
                    .f("audio_s", static_cast<double>(frame) / o.rate).emit();
            }
            ep.set_transport(transport_word, cb_qpc);
        }
        const std::uint64_t lead_frames = o.lead_ms * o.rate / 1000;
        while (done < block) {
            const auto n = static_cast<std::uint32_t>(std::min<std::uint64_t>(block - done, wire::kMaxFrames));
            for (std::uint32_t i = 0; i < n; ++i) {
                const std::uint64_t k = frame + done + i;
                if (k < lead_frames) {
                    buf[2 * i] = 0.0f;  // lead-in: a running sender with a stopped transport
                    buf[2 * i + 1] = 0.0f;
                } else {
                    if (o.tone_hz > 0) {
                        const double t = static_cast<double>((k - lead_frames) % (std::uint64_t{o.rate} * 100)) / o.rate;
                        buf[2 * i] = static_cast<float>(0.1 * std::sin(2.0 * 3.141592653589793 * o.tone_hz * t));
                        buf[2 * i + 1] = static_cast<float>(0.1 * std::sin(2.0 * 3.141592653589793 * (o.tone_hz + 502.0) * t));
                    } else {
                        signals::frame(o.signal, k - lead_frames, o.rate, buf[2 * i], buf[2 * i + 1]);
                    }
                }
            }
            if (o.accelerated) {
                // Paced/no-drop: wait for room (counted), keep the heartbeat alive.
                while (writer.local_write_cursor() - writer.load_word(wire::off::read_cursor) >= wire::kCapacity) {
                    ++room_waits;
                    const std::uint64_t t = win::qpc_now();
                    if (t - last_hb >= freq / 50) { ep.heartbeat(t); last_hb = t; }
                    if (expired()) break;
                    waiter.wait_ns(200'000);
                }
                if (expired()) break;
            }
            wire::RecordHeader h{};
            h.run = run;
            h.first_frame = frame + done;
            h.qpc = cb_qpc;
            h.frames = n;
            switch (writer.publish(h, std::span<const float>(buf.data(), std::size_t{n} * 2))) {
                case wire::PublishResult::committed: ++records; break;
                case wire::PublishResult::full: ++full; full_frames += n; break;
                case wire::PublishResult::fault: ++faults; break;
            }
            done += n;
        }
        if (faults) {
            JsonLine("fault").str("stage", "publish").u("records", records).emit();
            break;
        }
        frame += done;
        ++callbacks;
        if (!o.accelerated) {
            next_tick += period_ticks;
            now = win::qpc_now();
            const auto target = static_cast<std::uint64_t>(next_tick);
            if (target > now) waiter.wait_ns(sb::ticks_to_ns(target - now, freq));
        }
    }
    const std::uint64_t w = writer.local_write_cursor();
    JsonLine("summary").b("ready", true).u("pid", md.pid).u("records", records).u("frames", frame)
        .u("full_drops", full).u("full_drop_frames", full_frames).u("room_waits", room_waits).u("faults", faults)
        .u("write_cursor", w).f("wraps", static_cast<double>(w) / wire::kCapacity)
        .u("ipc_drops_word", writer.load_word(wire::off::ipc_drops))
        .f("seconds", sbtool::ticks_to_ms(win::qpc_now() - t0, freq) / 1000.0)
        .str("exit", o.abandon ? "abandon" : "graceful").emit();
    if (o.abandon) sbtool::die_now(0);  // no retirement: lease abandoned, view left "ready"
    ep.retire();
    ep.release_lease();
    return faults ? 6 : 0;
}
