// SPDX-License-Identifier: MIT
// T02: 100,000 deterministic bounded mutations of the frozen snapshot plus malformed
// extents, rates, versions, flags, lengths and cursor distances. Run this suite in the
// ASan tree as well (memory instrumentation). Oracle: an independent straightforward
// structural checker written from docs/03 tables; decoder acceptance must equal it.
#include <chrono>
#include <cstring>
#include <vector>

#include "files.hpp"
#include "sb/protocol.hpp"
#include "sbtest.hpp"

using namespace sb::wire;

namespace {

constexpr std::uint64_t kFreq = 10'000'000;

template <typename T>
T raw(const std::vector<std::byte>& b, std::size_t o) {
    T v;
    std::memcpy(&v, b.data() + o, sizeof v);  // x64 is little-endian (asserted below)
    return v;
}

// Independent oracle. Returns true when the snapshot must be accepted.
bool oracle_accepts(const std::vector<std::byte>& b, std::size_t size) {
    if (size != 1069056) return false;
    static const char magic[8] = {'S', 'B', 'P', 'C', 'M', '0', '0', '1'};
    if (std::memcmp(b.data(), magic, 8) != 0) return false;
    // Major 1, minor 0 or 1 (SBIPC 1.1, docs/12 / R6). The transport words are advisory: the
    // snapshot decoder never rejects on them.
    if (raw<std::uint16_t>(b, 8) != 1 || raw<std::uint16_t>(b, 10) > 1) return false;
    if (raw<std::uint32_t>(b, 12) != 4096 || raw<std::uint32_t>(b, 16) != 4160 || raw<std::uint32_t>(b, 20) != 256)
        return false;
    if (raw<std::uint16_t>(b, 28) != 2 || raw<std::uint16_t>(b, 30) != 1) return false;
    const auto hz = raw<std::uint32_t>(b, 24);
    if (hz != 44100 && hz != 48000 && hz != 96000) return false;
    if (raw<std::uint32_t>(b, 32) != 1 || raw<std::uint32_t>(b, 36) == 0) return false;
    bool gen_nonzero = false;
    for (int i = 40; i < 56; ++i) gen_nonzero |= b[i] != std::byte{0};
    if (!gen_nonzero || raw<std::uint64_t>(b, 56) != kFreq) return false;
    if (raw<std::uint64_t>(b, 64) != 1) return false;
    const auto run = raw<std::uint64_t>(b, 80);
    if ((run & ((1ull << 56) - 1)) == 0 || (run >> 56) > 4) return false;
    const auto w = raw<std::uint64_t>(b, 128), r = raw<std::uint64_t>(b, 192);
    if (r > w || w - r > 256) return false;
    std::uint64_t expect = 0;
    for (std::uint64_t s = r; s < w; ++s) {
        const std::size_t o = 4096 + static_cast<std::size_t>(s % 256) * 4160;
        if (raw<std::uint64_t>(b, o) != s || raw<std::uint64_t>(b, o + 8) != run || raw<std::uint32_t>(b, o + 36) != 0)
            return false;
        const auto n = raw<std::uint32_t>(b, o + 32);
        if (n < 1 || n > 512) return false;
        const auto f = raw<std::uint64_t>(b, o + 16);
        if (f > UINT64_MAX - n) return false;
        if (s != r && f != expect) return false;
        expect = f + n;
    }
    return true;
}

struct Undo {
    std::size_t offset;
    std::byte old[8];
    std::size_t width;
};

// Offsets the mutator concentrates on: header fields, both live records, and random slots.
std::size_t pick_offset(sbtest::Rng& rng) {
    switch (rng.below(6)) {
        case 0: return rng.below(300);                                               // header fields + counters
        case 1: return record_offset(255) + rng.below(64);                           // live record header
        case 2: return record_offset(256) + rng.below(64);                           // wrapped record header
        case 3: return static_cast<std::size_t>(rng.below(kMapBytes - 8));           // anywhere
        case 4: return kMutableWords[rng.below(kMutableWords.size())];               // mutable word
        default: return record_offset(rng.below(256)) + 32;                         // some frame count
    }
}

}  // namespace

SB_TEST(shorter_or_longer_views_rejected_before_reading) {
    auto b = sbtest::read_file_bytes(sbtest::vectors_dir() + "/wrap.bin");
    for (std::size_t n : {std::size_t{0}, std::size_t{1}, std::size_t{63}, std::size_t{4096},
                          kMapBytes - 4160, kMapBytes - 1}) {
        SB_CHECK(inspect_snapshot(sb::ConstBytes{b.data(), n}, 1, kFreq) == SnapshotResult::extent);
    }
    b.resize(kMapBytes + 8);
    SB_CHECK(inspect_snapshot(b, 1, kFreq) == SnapshotResult::extent);
}

SB_TEST(targeted_malformed_inputs) {
    const auto base = sbtest::read_file_bytes(sbtest::vectors_dir() + "/wrap.bin");
    auto check = [&](std::size_t off, std::size_t width, std::uint64_t v, SnapshotResult expect) {
        auto b = base;
        for (std::size_t i = 0; i < width; ++i) b[off + i] = static_cast<std::byte>((v >> (8 * i)) & 0xFF);
        const auto got = inspect_snapshot(b, 1, kFreq);
        SB_CHECK_MSG(got == expect, std::string("offset ") + std::to_string(off) + " got " + to_string(got));
    };
    check(off::minor, 2, 1, SnapshotResult::ok);               // 1.1 (R6)
    check(off::minor, 2, 2, SnapshotResult::format);           // unknown minor
    check(off::transport, 8, 0xFF, SnapshotResult::ok);        // malformed transport never rejects
    check(off::major, 2, 0, SnapshotResult::format);
    check(off::stride, 4, 4096, SnapshotResult::format);
    check(off::channels, 2, 1, SnapshotResult::format);
    check(off::encoding, 2, 2, SnapshotResult::format);
    check(off::rate_hz, 4, 22050, SnapshotResult::metadata);   // unsupported rate
    check(off::rate_hz, 4, 44100, SnapshotResult::ok);
    check(off::rate_hz, 4, 96000, SnapshotResult::ok);
    check(off::pid, 4, 0, SnapshotResult::metadata);
    check(off::generation, 8, 0, SnapshotResult::ok);          // half the id zero is still nonzero
    check(off::qpc_freq, 8, 3'000'000, SnapshotResult::metadata);
    check(off::lifecycle, 8, 0, SnapshotResult::state);        // initializing
    check(off::lifecycle, 8, 2, SnapshotResult::state);        // closing
    check(off::run, 8, 0, SnapshotResult::state);
    check(off::run + 7, 1, 5, SnapshotResult::state);          // unknown mode
    check(off::read_cursor, 8, 258, SnapshotResult::distance); // R > W
    check(off::write_cursor, 8, UINT64_MAX, SnapshotResult::distance);
    check(record_offset(256) + roff::flags, 4, 1, SnapshotResult::record);
    check(record_offset(256) + roff::frames, 4, 0xFFFFFFFF, SnapshotResult::length);
    check(record_offset(256) + roff::first_frame, 8, 2, SnapshotResult::gap);    // reversed index
    check(record_offset(255) + roff::first_frame, 8, UINT64_MAX - 1, SnapshotResult::record);  // overflow
    // Empty ring: R == W is a valid connected snapshot with no records.
    check(off::read_cursor, 8, 257, SnapshotResult::ok);
}

SB_TEST(deterministic_mutations_100k) {
    static_assert(std::endian::native == std::endian::little);
    auto b = sbtest::read_file_bytes(sbtest::vectors_dir() + "/wrap.bin");
    SB_REQUIRE(b.size() == kMapBytes);
    const auto pristine = b;
    sbtest::Rng rng(0xC0FFEE0002ull);
    std::vector<Undo> undo;
    std::size_t accepted = 0, rejected = 0, disagreements = 0;
    const auto t0 = std::chrono::steady_clock::now();
    constexpr int kIterations = 100000;
    for (int it = 0; it < kIterations; ++it) {
        undo.clear();
        const int edits = 1 + static_cast<int>(rng.below(4));
        for (int e = 0; e < edits; ++e) {
            const std::size_t width = std::size_t{1} << rng.below(4);  // 1,2,4,8
            std::size_t o = pick_offset(rng);
            if (o + width > kMapBytes) o = kMapBytes - width;
            Undo u{o, {}, width};
            std::memcpy(u.old, b.data() + o, width);
            undo.push_back(u);
            std::uint64_t v;
            switch (rng.below(5)) {
                case 0: v = rng.next(); break;
                case 1: v = rng.below(4); break;                 // small values
                case 2: v = 255 + rng.below(4); break;           // near cursors
                case 3: v = 511 + rng.below(4); break;           // near length limits
                default: v = UINT64_MAX - rng.below(2); break;   // overflow edges
            }
            for (std::size_t i = 0; i < width; ++i) b[o + i] = static_cast<std::byte>((v >> (8 * i)) & 0xFF);
        }
        // Occasionally present a truncated view of the same bytes.
        std::size_t size = kMapBytes;
        if (rng.below(50) == 0) size = static_cast<std::size_t>(rng.below(kMapBytes));
        const auto result = inspect_snapshot(sb::ConstBytes{b.data(), size}, 1, kFreq);
        const bool ok = result == SnapshotResult::ok;
        const bool expect_ok = oracle_accepts(b, size);
        if (ok != expect_ok) {
            ++disagreements;
            SB_CHECK_MSG(false, "iteration " + std::to_string(it) + " decoder=" + to_string(result));
        }
        (ok ? accepted : rejected)++;
        for (auto u = undo.rbegin(); u != undo.rend(); ++u) std::memcpy(b.data() + u->offset, u->old, u->width);
    }
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    std::printf("  mutations=%d accepted=%zu rejected=%zu disagreements=%zu elapsed_ms=%lld\n", kIterations,
                accepted, rejected, disagreements, static_cast<long long>(ms));
    SB_CHECK(b == pristine);
    SB_CHECK(accepted > 0 && rejected > 0);  // both outcomes exercised
}
