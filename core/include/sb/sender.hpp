// SPDX-License-Identifier: MIT
// Host-neutral sender callback logic (docs/04-vst3.md "Block rules", "Atomic settings and reset
// policy", docs/02-architecture.md "Producer handoff"). The VST3 adapter maps ProcessData and
// IParamValueQueue onto the plain views below; no Steinberg type appears here.
//
// Real-time contract for SenderCallback::process / set_processing: bounded loops only, no
// allocation, locks, waits, logging, system calls or host messaging. The only clock access is the
// injected `now` function (one QPC sample per capturing call in the product).
#pragma once

#include <atomic>
#include <cstdint>

#include "sb/passthrough.hpp"
#include "sb/protocol.hpp"
#include "sb/spsc_queue.hpp"
#include "sb/state.hpp"

namespace sb::send {

inline constexpr std::uint32_t kMaxInspectedPoints = 64;  // per known queue and block
inline constexpr std::uint32_t kRouteParamId = 100;
inline constexpr std::uint32_t kBypassParamId = 101;

enum class HostMode : std::uint8_t { realtime = 0, prefetch = 1, offline = 2, unknown = 3 };

// Host transport for one call (docs/12). known = the host supplied a process context; playing =
// its kPlaying flag (Cubase also sets it while recording). Read-only input: publication never
// depends on it (docs/04 block rule 5).
struct TransportIn {
    bool known = false;
    bool playing = false;
};

// Capture-eligible sample rates. docs/04: 44100/48000/96000 later; M4 enables 48000 only.
// docs/04 setupProcessing: capture at exactly 44100, 48000 and 96000 (all three since M5); any
// other rate stays transparent with capture disabled.
[[nodiscard]] constexpr bool capture_rate_enabled(double rate) noexcept {
    return rate == 44100.0 || rate == 48000.0 || rate == 96000.0;
}

// One known parameter queue for this block, read through an adapter callback.
struct ParamPoints {
    const void* ctx = nullptr;
    std::int32_t count = 0;  // 0 or absent queue: no points
    // Returns false for a failed read. Must be bounded and real-time safe.
    bool (*get)(const void* ctx, std::int32_t index, double& normalized) noexcept = nullptr;
};

struct ParamScan {
    bool any_valid = false;    // at least one valid point was read
    std::uint8_t final_value = 0;  // quantized: route 0..8, bypass 0/1 (unchanged if !any_valid)
    std::uint32_t transitions = 0;  // quantized value changes among inspected points
    bool overflow = false;     // more than 64 points: final point read explicitly, block suppressed
};

enum class ParamKind : std::uint8_t { route, bypass };

// Pure scan: takes the last valid point, counts transitions against `current` within the cap.
[[nodiscard]] ParamScan scan_param(const ParamPoints& q, ParamKind kind, std::uint8_t current) noexcept;

// Shared between the callback, the UI thread (restore/save) and the worker. Lock-free atomics only.
struct SenderShared {
    std::atomic<std::uint64_t> config{ConfigWord::pack(0, false, 0)};  // route/bypass/revision
    std::atomic<std::uint64_t> desired_token{0};    // PublicationToken: route, wire mode, serial
    std::atomic<std::uint64_t> acked_revision{0};   // config revision the callback has adopted
    // Diagnostics (single writer per counter; relaxed).
    std::atomic<std::uint64_t> calls{0}, zero_frame_calls{0}, realtime_calls{0}, prefetch_calls{0},
        offline_calls{0}, unknown_mode_calls{0}, suppressed_blocks{0}, queue_overflows{0}, restore_races{0},
        min_block{UINT64_MAX}, max_block{0}, malformed_calls{0}, input_missing_calls{0}, sample64_calls{0};
    // Worker status code (sb::win::TxStatus as an integer), written by the worker, read by the
    // callback to forward to the host's read-only Status parameter (M6). Relaxed.
    std::atomic<std::uint64_t> tx_status{0};
    // Transport (docs/12), written only by realtime process calls with a route selected:
    // wire::make_transport_word(known, playing, transitions since construction) and the QPC of
    // the last such call. The worker rebases the count per generation and copies both into the
    // header. Two plain lock-free stores per call; no other work.
    std::atomic<std::uint64_t> transport_state{0}, transport_qpc{0};

    // UI/state thread: commit a restored setting. Always bumps the revision, retries the CAS.
    void restore(std::uint8_t route, bool bypass) noexcept;
    [[nodiscard]] PersistedSettings snapshot() const noexcept;
};
static_assert(std::atomic<std::uint64_t>::is_always_lock_free);

template <typename T>
struct BlockIO {
    std::int32_t frames = 0;
    BusView<const T> in{};
    BusView<T> out{};
    bool has_out_bus = true;  // false for a parameter-only flush with no buses
};

struct BlockParams {
    ParamPoints route{};  // count 0 when absent
    ParamPoints bypass{};
};

struct BlockOutcome {
    PassStatus pass = PassStatus::zero_frames;
    CaptureResult capture = CaptureResult::zero_frames;
    bool attempted_capture = false;
    bool suppressed = false;
    std::uint64_t token = 0;
    std::uint64_t out_silence = 0;  // silence flags to report on the output bus
};

class SenderCallback {
public:
    using NowFn = std::uint64_t (*)() noexcept;
    SenderCallback(SenderShared& shared, SpscRecordQueue& queue, std::uint32_t capture_bound, NowFn now) noexcept
        : shared_(shared), capture_(queue, capture_bound), now_(now) {}

    // setupProcessing (non-RT). Changes eligibility; takes effect as a new token.
    void setup(double sample_rate) noexcept { rate_ok_ = capture_rate_enabled(sample_rate); dirty_ = true; }
    // setProcessing (may be RT): small state only, invalidate the previous token.
    void set_processing(bool on) noexcept;

    template <typename T>
    BlockOutcome process(const BlockIO<T>& io, const BlockParams& params, HostMode mode,
                         TransportIn transport = {}) noexcept;

    [[nodiscard]] const CaptureFrontEnd& capture() const noexcept { return capture_; }
    [[nodiscard]] std::uint64_t token() const noexcept { return token_; }

private:
    // Applies parameter queues; returns true when the block must be suppressed.
    bool apply_params(const BlockParams& params, std::int32_t frames) noexcept;
    void publish_token(HostMode mode) noexcept;
    static void bump(std::atomic<std::uint64_t>& c, std::uint64_t n = 1) noexcept {
        c.store(c.load(std::memory_order_relaxed) + n, std::memory_order_relaxed);
    }

    SenderShared& shared_;
    CaptureFrontEnd capture_;
    NowFn now_;
    // Callback-owned state (serialized by the host's processing lifecycle).
    std::uint8_t route_ = 0;
    bool bypass_ = false;
    std::uint64_t revision_ = 0;
    bool processing_ = false;
    bool rate_ok_ = false;
    bool dirty_ = true;        // force a new token on the next call
    std::uint64_t serial_ = 0;
    std::uint64_t token_ = 0;  // last published desired token
    std::uint64_t transport_word_ = 0;  // last stored transport_state
};

// ---- template implementation ------------------------------------------------------------

template <typename T>
BlockOutcome SenderCallback::process(const BlockIO<T>& io, const BlockParams& params, HostMode mode,
                                     TransportIn transport) noexcept {
    BlockOutcome r{};
    bump(shared_.calls);
    switch (mode) {
        case HostMode::realtime: bump(shared_.realtime_calls); break;
        case HostMode::prefetch: bump(shared_.prefetch_calls); break;
        case HostMode::offline: bump(shared_.offline_calls); break;
        default: bump(shared_.unknown_mode_calls); break;
    }
    if constexpr (std::is_same_v<T, double>) bump(shared_.sample64_calls);
    if (io.frames == 0) bump(shared_.zero_frame_calls);
    if (io.frames > 0) {
        const auto n = static_cast<std::uint64_t>(io.frames);
        if (n < shared_.min_block.load(std::memory_order_relaxed)) shared_.min_block.store(n, std::memory_order_relaxed);
        if (n > shared_.max_block.load(std::memory_order_relaxed)) shared_.max_block.store(n, std::memory_order_relaxed);
    }

    // 1. Parameters first, even for N == 0.
    r.suppressed = apply_params(params, io.frames);

    // 2. Monitor path: identity before any capture work.
    if (io.frames != 0 && io.has_out_bus) {
        BusView<T> out = io.out;
        r.pass = pass_through(io.in, out, io.frames);
        r.out_silence = out.silence_flags;
        if (r.pass == PassStatus::malformed) bump(shared_.malformed_calls);
        if (r.pass == PassStatus::input_missing) bump(shared_.input_missing_calls);
    } else if (io.frames < 0) {
        r.pass = PassStatus::malformed;
        bump(shared_.malformed_calls);
    }

    // 3. Token for this call (mode is inspected on every call).
    publish_token(mode);
    r.token = token_;

    // 3b. Transport (docs/12): realtime calls with a route selected only. Prefetch and offline
    // leave the words unchanged; the receiver treats those run modes as unknown anyway. The QPC
    // sample is the call's single clock sample and doubles as the capture stamp below.
    std::uint64_t qpc = 0;
    bool have_qpc = false;
    if (mode == HostMode::realtime && route_ != 0) {
        qpc = now_();
        have_qpc = true;
        const std::uint64_t flags = wire::make_transport_word(transport.known, transport.playing, 0);
        shared_.transport_qpc.store(qpc, std::memory_order_release);
        if ((transport_word_ & wire::kTransportFlagMask) != flags) {
            transport_word_ = wire::make_transport_word(transport.known, transport.playing,
                                                        wire::transport_count_of(transport_word_) + 1);
            shared_.transport_state.store(transport_word_, std::memory_order_release);
        }
    }
    if (io.frames <= 0) return r;
    if (r.suppressed) {
        bump(shared_.suppressed_blocks);
        return r;
    }
    if (PublicationToken::mode(token_) != static_cast<std::uint8_t>(wire::RunMode::eligible)) return r;
    if (r.pass == PassStatus::malformed || r.pass == PassStatus::input_missing) return r;

    // 4. Capture: one clock sample, whole callback or nothing.
    r.attempted_capture = true;
    const CaptureStamp stamp{token_, revision_, have_qpc ? qpc : now_()};
    r.capture = capture_.capture(io.in, io.frames, stamp);
    return r;
}

}  // namespace sb::send
