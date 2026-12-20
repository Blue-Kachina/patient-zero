// SPDX-License-Identifier: MIT
// SBIPC 1.1 byte contract (docs/03-protocol.md, docs/12 "Protocol 1.1"). Normative offsets live
// here only. Readers accept minor 0 and 1; writers write minor 1 (transport words at 88 and 96).
// Portable: decodes/encodes plain byte spans. The live mapping's atomic words are
// accessed through a WordAccess policy (see wire_ring.hpp); this file never assumes one.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "sb/bytes.hpp"

namespace sb::wire {

inline constexpr std::uint16_t kMajor = 1;
inline constexpr std::uint16_t kMinor = 1;        // written by this revision's writers
inline constexpr std::uint16_t kMinMinor = 0;     // oldest minor a reader accepts (1.0: no transport)
static_assert(kMinMinor == 0, "decode_header checks only the upper bound");
inline constexpr std::size_t kHeaderBytes = 4096;
inline constexpr std::size_t kRecordStride = 4160;
inline constexpr std::size_t kCapacity = 256;
inline constexpr std::size_t kMapBytes = kHeaderBytes + kCapacity * kRecordStride;
static_assert(kMapBytes == 1069056);
inline constexpr std::size_t kRecordHeaderBytes = 64;
inline constexpr std::uint32_t kMaxFrames = 512;
inline constexpr std::uint16_t kChannels = 2;
inline constexpr std::uint16_t kEncodingF32Interleaved = 1;
inline constexpr std::size_t kPayloadBytes = kRecordStride - kRecordHeaderBytes;
static_assert(kPayloadBytes == kMaxFrames * kChannels * sizeof(float));
inline constexpr std::array<std::byte, 8> kMagic = {
    std::byte{'S'}, std::byte{'B'}, std::byte{'P'}, std::byte{'C'},
    std::byte{'M'}, std::byte{'0'}, std::byte{'0'}, std::byte{'1'}};

// Header field offsets (bytes).
namespace off {
inline constexpr std::size_t magic = 0, major = 8, minor = 10, header_bytes = 12, stride = 16,
                             capacity = 20, rate_hz = 24, channels = 28, encoding = 30, route = 32,
                             pid = 36, generation = 40, qpc_freq = 56, lifecycle = 64,
                             heartbeat = 72, run = 80, transport = 88, transport_qpc = 96,
                             write_cursor = 128, read_cursor = 192,
                             rt_drops = 256, ipc_drops = 264, stale_drops = 272;
}  // namespace off
// Record field offsets relative to the record start.
namespace roff {
inline constexpr std::size_t sequence = 0, run = 8, first_frame = 16, qpc = 24, frames = 32,
                             flags = 36, payload = 64;
}  // namespace roff

// Every mutable header word: all are 8-aligned and 8 wide.
inline constexpr std::array<std::size_t, 10> kMutableWords = {
    off::lifecycle,   off::heartbeat, off::run,       off::transport,  off::transport_qpc,
    off::write_cursor, off::read_cursor, off::rt_drops, off::ipc_drops, off::stale_drops};

enum class Lifecycle : std::uint64_t { initializing = 0, ready = 1, closing = 2 };

enum class RunMode : std::uint8_t { eligible = 0, waiting = 1, bypass = 2, prefetch = 3, offline = 4 };
inline constexpr std::uint8_t kMaxRunMode = 4;
inline constexpr std::uint64_t kRunIdMask = (std::uint64_t{1} << 56) - 1;

[[nodiscard]] constexpr std::uint64_t make_run_word(std::uint64_t run_id, RunMode mode) noexcept {
    return (run_id & kRunIdMask) | (static_cast<std::uint64_t>(mode) << 56);
}
[[nodiscard]] constexpr std::uint64_t run_id_of(std::uint64_t word) noexcept { return word & kRunIdMask; }
[[nodiscard]] constexpr std::uint8_t run_mode_of(std::uint64_t word) noexcept {
    return static_cast<std::uint8_t>(word >> 56);
}
[[nodiscard]] constexpr bool run_word_valid(std::uint64_t word) noexcept {
    return run_id_of(word) != 0 && run_mode_of(word) <= kMaxRunMode;
}

// ---- Transport word (1.1, offset 88; docs/12) ----------------------------------------------
// bit 0 known, bit 1 playing, bits 2-7 zero, bits 8-63 a 56-bit transition count that starts at 0
// per generation. Advisory only: a bad word yields "unknown" and never costs audio.
inline constexpr std::uint64_t kTransportKnown = 1, kTransportPlaying = 2, kTransportFlagMask = 0xFF;
inline constexpr std::uint64_t kTransportCountMask = (std::uint64_t{1} << 56) - 1;

[[nodiscard]] constexpr std::uint64_t make_transport_word(bool known, bool playing, std::uint64_t count) noexcept {
    return ((count & kTransportCountMask) << 8) | (known ? kTransportKnown : 0) |
           (known && playing ? kTransportPlaying : 0);
}
[[nodiscard]] constexpr std::uint64_t transport_count_of(std::uint64_t word) noexcept { return word >> 8; }

enum class TransportWord : std::uint8_t { unknown, stopped, playing, malformed };
[[nodiscard]] constexpr TransportWord classify_transport_word(std::uint64_t word) noexcept {
    const std::uint64_t flags = word & kTransportFlagMask;
    if (flags & ~(kTransportKnown | kTransportPlaying)) return TransportWord::malformed;  // bits 2-7
    if ((flags & kTransportPlaying) && !(flags & kTransportKnown)) return TransportWord::malformed;
    if (!(flags & kTransportKnown)) return TransportWord::unknown;
    return (flags & kTransportPlaying) ? TransportWord::playing : TransportWord::stopped;
}
[[nodiscard]] const char* to_string(TransportWord t) noexcept;

[[nodiscard]] constexpr std::size_t record_offset(std::uint64_t sequence) noexcept {
    return kHeaderBytes + static_cast<std::size_t>(sequence % kCapacity) * kRecordStride;
}

[[nodiscard]] constexpr bool supported_rate(std::uint32_t hz) noexcept {
    return hz == 44100 || hz == 48000 || hz == 96000;
}

// Route numbering: 0 = Off (never opens IPC), 1..8 = A..H.
inline constexpr std::uint32_t kMaxRoute = 8;
[[nodiscard]] constexpr bool route_valid_for_ipc(std::uint32_t route) noexcept {
    return route >= 1 && route <= kMaxRoute;
}

// Immutable metadata, read once into a private copy.
struct HeaderMetadata {
    std::uint32_t rate_hz = 0;
    std::uint32_t route = 0;
    std::uint32_t pid = 0;
    std::array<std::byte, 16> generation{};
    std::uint64_t qpc_freq = 0;
    // Last, so positional initializers of the 1.0 fields keep their meaning.
    std::uint16_t minor = kMinor;  // decoded: 0 or 1. 0 means the transport words are not written.
};

enum class HeaderStatus {
    ok,
    extent,    // buffer is not exactly the mapping size
    format,    // magic, version, sizes, channels or encoding mismatch
    metadata,  // rate, route, pid, generation or clock frequency rejected
};

// Validates and copies the immutable header. Never reads mutable words.
[[nodiscard]] HeaderStatus decode_header(ConstBytes map, std::uint32_t expected_route,
                                         std::uint64_t local_qpc_freq, HeaderMetadata& out) noexcept;

// Writes the immutable header fields into a zero-initialized mapping. Mutable words untouched.
// Writes md.minor (kMinor for live writers; 0 only to reproduce 1.0 fixtures).
[[nodiscard]] bool encode_header(MutBytes map, const HeaderMetadata& md) noexcept;

// --- Records -----------------------------------------------------------------

struct RecordHeader {
    std::uint64_t sequence = 0;
    std::uint64_t run = 0;
    std::uint64_t first_frame = 0;
    std::uint64_t qpc = 0;
    std::uint32_t frames = 0;
    std::uint32_t flags = 0;
};

enum class RecordStatus {
    ok,
    extent,    // slice is not exactly one stride
    sequence,  // sequence differs from expected
    run,       // run word differs from expected
    flags,     // unsupported flags
    length,    // frame count outside 1..512
    overflow,  // first_frame + frames overflows
};

// Decodes a private copy of exactly one record (kRecordStride bytes).
[[nodiscard]] RecordStatus decode_record(ConstBytes record, std::uint64_t expected_sequence,
                                         std::uint64_t expected_run, RecordHeader& out) noexcept;

// Reads only the header fields without validation (for inspection/diagnostics).
[[nodiscard]] bool peek_record_header(ConstBytes record, RecordHeader& out) noexcept;

// Copies frame `i` (L,R) of a decoded record. Caller guarantees i < hdr.frames.
[[nodiscard]] bool record_frame(ConstBytes record, std::uint32_t i, float& left, float& right) noexcept;

// Fills one record slot completely: header, interleaved payload, zeroed unused tail.
// `interleaved` holds 2*frames floats (L,R,...). Rejects invalid frame counts.
[[nodiscard]] bool encode_record(MutBytes record, const RecordHeader& hdr,
                                 std::span<const float> interleaved) noexcept;

// --- Offline snapshot inspection ---------------------------------------------
// Strict decoder for frozen fixtures (verification/vectors). Matches
// verification/protocol_vectors.py::inspect. Mutable words are read as plain LE here
// because a snapshot is a private byte copy, not a live mapping.

enum class SnapshotResult { ok, extent, format, metadata, state, distance, record, length, gap };

[[nodiscard]] const char* to_string(SnapshotResult r) noexcept;

struct SnapshotRecordVisitor {
    // Called for each accepted record in order; may be null.
    void (*fn)(void* ctx, const RecordHeader& hdr, ConstBytes record) = nullptr;
    void* ctx = nullptr;
};

[[nodiscard]] SnapshotResult inspect_snapshot(ConstBytes map, std::uint32_t expected_route,
                                              std::uint64_t local_qpc_freq,
                                              SnapshotRecordVisitor visitor = {}) noexcept;

// Transport of a snapshot whose header decodes: a 1.0 header reads as unknown (its reserved bytes
// are ignored), a 1.1 header by classify_transport_word. Matches protocol_vectors.py::transport.
[[nodiscard]] TransportWord snapshot_transport(ConstBytes map) noexcept;

}  // namespace sb::wire
