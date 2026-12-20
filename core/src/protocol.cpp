// SPDX-License-Identifier: MIT
#include "sb/protocol.hpp"

#include <algorithm>

namespace sb::wire {

namespace {
template <typename U>
U rd(ConstBytes b, std::size_t o) noexcept {
    // Callers have already validated extents; a missing value reads as zero (rejected later).
    return read_le<U>(b, o).value_or(U{0});
}
bool all_zero(std::span<const std::byte> s) noexcept {
    return std::all_of(s.begin(), s.end(), [](std::byte x) { return x == std::byte{0}; });
}
}  // namespace

HeaderStatus decode_header(ConstBytes map, std::uint32_t expected_route, std::uint64_t local_qpc_freq,
                           HeaderMetadata& out) noexcept {
    if (map.size() != kMapBytes) return HeaderStatus::extent;
    if (!std::equal(kMagic.begin(), kMagic.end(), map.begin())) return HeaderStatus::format;
    const std::uint16_t minor = rd<std::uint16_t>(map, off::minor);
    if (rd<std::uint16_t>(map, off::major) != kMajor || minor > kMinor ||  // accepts kMinMinor (0) .. kMinor
        rd<std::uint32_t>(map, off::header_bytes) != kHeaderBytes ||
        rd<std::uint32_t>(map, off::stride) != kRecordStride ||
        rd<std::uint32_t>(map, off::capacity) != kCapacity ||
        rd<std::uint16_t>(map, off::channels) != kChannels ||
        rd<std::uint16_t>(map, off::encoding) != kEncodingF32Interleaved) {
        return HeaderStatus::format;
    }
    HeaderMetadata md;
    md.minor = minor;
    md.rate_hz = rd<std::uint32_t>(map, off::rate_hz);
    md.route = rd<std::uint32_t>(map, off::route);
    md.pid = rd<std::uint32_t>(map, off::pid);
    std::copy_n(map.begin() + off::generation, md.generation.size(), md.generation.begin());
    md.qpc_freq = rd<std::uint64_t>(map, off::qpc_freq);
    if (!supported_rate(md.rate_hz) || !route_valid_for_ipc(md.route) || md.route != expected_route ||
        md.pid == 0 || all_zero(md.generation) || md.qpc_freq == 0 || md.qpc_freq != local_qpc_freq) {
        return HeaderStatus::metadata;
    }
    out = md;
    return HeaderStatus::ok;
}

bool encode_header(MutBytes map, const HeaderMetadata& md) noexcept {
    if (map.size() != kMapBytes) return false;
    if (!supported_rate(md.rate_hz) || !route_valid_for_ipc(md.route) || md.pid == 0 ||
        all_zero(md.generation) || md.qpc_freq == 0 || md.minor > kMinor) {
        return false;
    }
    std::copy(kMagic.begin(), kMagic.end(), map.begin());
    bool ok = write_le<std::uint16_t>(map, off::major, kMajor) &&
              write_le<std::uint16_t>(map, off::minor, md.minor) &&
              write_le<std::uint32_t>(map, off::header_bytes, static_cast<std::uint32_t>(kHeaderBytes)) &&
              write_le<std::uint32_t>(map, off::stride, static_cast<std::uint32_t>(kRecordStride)) &&
              write_le<std::uint32_t>(map, off::capacity, static_cast<std::uint32_t>(kCapacity)) &&
              write_le<std::uint32_t>(map, off::rate_hz, md.rate_hz) &&
              write_le<std::uint16_t>(map, off::channels, kChannels) &&
              write_le<std::uint16_t>(map, off::encoding, kEncodingF32Interleaved) &&
              write_le<std::uint32_t>(map, off::route, md.route) &&
              write_le<std::uint32_t>(map, off::pid, md.pid) &&
              write_le<std::uint64_t>(map, off::qpc_freq, md.qpc_freq);
    std::copy(md.generation.begin(), md.generation.end(), map.begin() + off::generation);
    return ok;
}

bool peek_record_header(ConstBytes r, RecordHeader& out) noexcept {
    if (r.size() != kRecordStride) return false;
    out.sequence = rd<std::uint64_t>(r, roff::sequence);
    out.run = rd<std::uint64_t>(r, roff::run);
    out.first_frame = rd<std::uint64_t>(r, roff::first_frame);
    out.qpc = rd<std::uint64_t>(r, roff::qpc);
    out.frames = rd<std::uint32_t>(r, roff::frames);
    out.flags = rd<std::uint32_t>(r, roff::flags);
    return true;
}

RecordStatus decode_record(ConstBytes r, std::uint64_t expected_sequence, std::uint64_t expected_run,
                           RecordHeader& out) noexcept {
    RecordHeader h;
    if (!peek_record_header(r, h)) return RecordStatus::extent;
    if (h.sequence != expected_sequence) return RecordStatus::sequence;
    if (h.run != expected_run) return RecordStatus::run;
    if (h.flags != 0) return RecordStatus::flags;
    if (h.frames < 1 || h.frames > kMaxFrames) return RecordStatus::length;
    if (add_overflows(h.first_frame, h.frames)) return RecordStatus::overflow;
    out = h;
    return RecordStatus::ok;
}

bool record_frame(ConstBytes r, std::uint32_t i, float& left, float& right) noexcept {
    if (i >= kMaxFrames) return false;
    const std::size_t o = roff::payload + static_cast<std::size_t>(i) * 8u;
    auto l = read_f32_le(r, o);
    auto rr = read_f32_le(r, o + 4);
    if (!l || !rr) return false;
    left = *l;
    right = *rr;
    return true;
}

bool encode_record(MutBytes r, const RecordHeader& h, std::span<const float> interleaved) noexcept {
    if (r.size() != kRecordStride) return false;
    if (h.frames < 1 || h.frames > kMaxFrames || h.flags != 0) return false;
    if (interleaved.size() != static_cast<std::size_t>(h.frames) * kChannels) return false;
    bool ok = write_le<std::uint64_t>(r, roff::sequence, h.sequence) &&
              write_le<std::uint64_t>(r, roff::run, h.run) &&
              write_le<std::uint64_t>(r, roff::first_frame, h.first_frame) &&
              write_le<std::uint64_t>(r, roff::qpc, h.qpc) &&
              write_le<std::uint32_t>(r, roff::frames, h.frames) &&
              write_le<std::uint32_t>(r, roff::flags, h.flags);
    std::fill(r.begin() + 40, r.begin() + kRecordHeaderBytes, std::byte{0});  // reserved
    for (std::size_t i = 0; i < interleaved.size(); ++i) {
        ok = write_f32_le(r, roff::payload + i * 4u, interleaved[i]) && ok;
    }
    std::fill(r.begin() + static_cast<std::ptrdiff_t>(roff::payload + interleaved.size() * 4u), r.end(),
              std::byte{0});
    return ok;
}

const char* to_string(TransportWord t) noexcept {
    switch (t) {
        case TransportWord::unknown: return "unknown";
        case TransportWord::stopped: return "stopped";
        case TransportWord::playing: return "playing";
        case TransportWord::malformed: return "malformed";
    }
    return "?";
}

TransportWord snapshot_transport(ConstBytes map) noexcept {
    if (map.size() < kHeaderBytes || rd<std::uint16_t>(map, off::minor) < 1) return TransportWord::unknown;
    return classify_transport_word(rd<std::uint64_t>(map, off::transport));
}

const char* to_string(SnapshotResult r) noexcept {
    switch (r) {
        case SnapshotResult::ok: return "ok";
        case SnapshotResult::extent: return "extent";
        case SnapshotResult::format: return "format";
        case SnapshotResult::metadata: return "metadata";
        case SnapshotResult::state: return "state";
        case SnapshotResult::distance: return "distance";
        case SnapshotResult::record: return "record";
        case SnapshotResult::length: return "length";
        case SnapshotResult::gap: return "gap";
    }
    return "?";
}

SnapshotResult inspect_snapshot(ConstBytes map, std::uint32_t expected_route, std::uint64_t local_qpc_freq,
                                SnapshotRecordVisitor visitor) noexcept {
    HeaderMetadata md;
    switch (decode_header(map, expected_route, local_qpc_freq, md)) {
        case HeaderStatus::ok: break;
        case HeaderStatus::extent: return SnapshotResult::extent;
        case HeaderStatus::format: return SnapshotResult::format;
        case HeaderStatus::metadata: return SnapshotResult::metadata;
    }
    const std::uint64_t lifecycle = rd<std::uint64_t>(map, off::lifecycle);
    const std::uint64_t run = rd<std::uint64_t>(map, off::run);
    if (lifecycle != static_cast<std::uint64_t>(Lifecycle::ready) || !run_word_valid(run)) {
        return SnapshotResult::state;
    }
    const std::uint64_t w = rd<std::uint64_t>(map, off::write_cursor);
    const std::uint64_t r = rd<std::uint64_t>(map, off::read_cursor);
    if (r > w || w - r > kCapacity) return SnapshotResult::distance;

    bool have_expected = false;
    std::uint64_t expected_first = 0;
    for (std::uint64_t seq = r; seq != w; ++seq) {
        const auto rec = map.subspan(record_offset(seq), kRecordStride);
        RecordHeader h;
        switch (decode_record(rec, seq, run, h)) {
            case RecordStatus::ok: break;
            case RecordStatus::length: return SnapshotResult::length;
            case RecordStatus::extent:
            case RecordStatus::sequence:
            case RecordStatus::run:
            case RecordStatus::flags:
            case RecordStatus::overflow: return SnapshotResult::record;
        }
        if (have_expected && h.first_frame != expected_first) return SnapshotResult::gap;
        expected_first = h.first_frame + h.frames;  // overflow excluded by decode_record
        have_expected = true;
        if (visitor.fn) visitor.fn(visitor.ctx, h, rec);
    }
    return SnapshotResult::ok;
}

}  // namespace sb::wire
