// SPDX-License-Identifier: MIT
// SBIPC ring algorithm on an in-process mapping image (AtomicRefWords policy):
// endpoint wrap across thousands of ring wraps, full-ring loss with W unchanged,
// attach-at-head skip, malformed lengths, and a two-thread exact counter transfer.
// Cross-process correctness is M2 (T05); this covers the portable algorithm only.
#include <array>
#include <atomic>
#include <thread>
#include <vector>

#include "files.hpp"
#include "sb/wire_ring.hpp"
#include "sbtest.hpp"

using namespace sb;
using namespace sb::wire;

namespace {

constexpr std::uint64_t kRun = make_run_word(1, RunMode::eligible);

inline float counter_sample(std::uint64_t f, int c) {
    const auto v = static_cast<std::int32_t>(f & 0xFFFFFF);
    return static_cast<float>(c == 0 ? v : -v);
}

void init_map(sbtest::AlignedBytes& m) {
    HeaderMetadata md{48000, 1, 4242, {}, 10'000'000};
    for (std::size_t i = 0; i < 16; ++i) md.generation[i] = static_cast<std::byte>(0xA0 + i);
    (void)encode_header(m.span(), md);
    AtomicRefWords::store(m.span().data() + off::run, kRun);
    AtomicRefWords::store(m.span().data() + off::lifecycle, 1);  // ready last
}

void fill(std::vector<float>& buf, std::uint64_t first, std::uint32_t n) {
    buf.resize(2 * n);
    for (std::uint32_t i = 0; i < n; ++i) {
        buf[2 * i] = counter_sample(first + i, 0);
        buf[2 * i + 1] = counter_sample(first + i, 1);
    }
}

}  // namespace

SB_TEST(single_thread_thousands_of_wraps) {
    sbtest::AlignedBytes m(kMapBytes);
    init_map(m);
    WireWriter<AtomicRefWords> w(m.span());
    WireReader<AtomicRefWords> r(m.span());
    SB_REQUIRE(w.valid() && r.valid() && r.attach_at_head());
    sbtest::Rng rng(9);
    std::vector<float> buf;
    std::array<std::byte, kRecordStride> scratch{};
    std::uint64_t first = 0, expect = 0, records = 0;
    for (int i = 0; i < 600000; ++i) {
        const auto n = static_cast<std::uint32_t>(1 + rng.below(512));
        fill(buf, first, n);
        SB_REQUIRE(w.publish(RecordHeader{0, kRun, first, 1, n, 0}, buf) == PublishResult::committed);
        first += n;
        std::uint64_t seq = 0;
        SB_REQUIRE(r.consume_one(scratch, seq) == ConsumeResult::copied);
        RecordHeader h;
        SB_REQUIRE(decode_record(scratch, seq, kRun, h) == RecordStatus::ok);
        SB_CHECK_EQ(h.first_frame, expect);
        float L = 0, R = 0;
        SB_CHECK(record_frame(scratch, h.frames - 1, L, R));
        SB_CHECK(L == counter_sample(h.first_frame + h.frames - 1, 0) && R == -L);
        // Unused tail is zero when publishing.
        if (h.frames < kMaxFrames) {
            SB_CHECK(record_frame(scratch, h.frames, L, R) && L == 0.0f && R == 0.0f);
        }
        expect += h.frames;
        ++records;
    }
    SB_CHECK(records / kCapacity > 2000);  // > 2,000 full ring wraps
}

SB_TEST(full_ring_drops_new_record_and_keeps_W) {
    sbtest::AlignedBytes m(kMapBytes);
    init_map(m);
    WireWriter<AtomicRefWords> w(m.span());
    WireReader<AtomicRefWords> r(m.span());
    SB_REQUIRE(r.attach_at_head());
    std::vector<float> buf;
    fill(buf, 0, 100);
    for (std::size_t i = 0; i < kCapacity; ++i)
        SB_REQUIRE(w.publish(RecordHeader{0, kRun, i * 100, 1, 100, 0}, buf) == PublishResult::committed);
    const auto before = sbtest::AlignedBytes(m.span());
    SB_CHECK(w.publish(RecordHeader{0, kRun, 25600, 1, 100, 0}, buf) == PublishResult::full);
    SB_CHECK(w.publish(RecordHeader{0, kRun, 25700, 1, 37, 0}, std::span<const float>(buf.data(), 74)) == PublishResult::full);
    SB_CHECK_EQ(w.load_word(off::write_cursor), 256ull);
    SB_CHECK_EQ(w.load_word(off::ipc_drops), 137ull);  // exact loss in frames
    // No slot bytes changed by the dropped publications.
    auto now = m.span();
    auto old = const_cast<sbtest::AlignedBytes&>(before).span();
    SB_CHECK(std::equal(now.begin() + kHeaderBytes, now.end(), old.begin() + kHeaderBytes));
    // After one consume, one more fits; the next index reveals the gap.
    std::array<std::byte, kRecordStride> scratch{};
    std::uint64_t seq = 0;
    SB_REQUIRE(r.consume_one(scratch, seq) == ConsumeResult::copied);
    SB_CHECK(w.publish(RecordHeader{0, kRun, 25800, 1, 1, 0}, std::span<const float>(buf.data(), 2)) == PublishResult::committed);
}

SB_TEST(attach_skips_backlog) {
    sbtest::AlignedBytes m(kMapBytes);
    init_map(m);
    WireWriter<AtomicRefWords> w(m.span());
    std::vector<float> buf;
    fill(buf, 0, 10);
    for (int i = 0; i < 300; ++i) (void)w.publish(RecordHeader{0, kRun, std::uint64_t(i) * 10, 1, 10, 0}, buf);
    SB_CHECK_EQ(w.load_word(off::write_cursor), 256ull);  // writer ran with no reader
    WireReader<AtomicRefWords> r(m.span());
    SB_REQUIRE(r.attach_at_head());
    std::array<std::byte, kRecordStride> scratch{};
    std::uint64_t seq = 0;
    SB_CHECK(r.consume_one(scratch, seq) == ConsumeResult::empty);
    SB_CHECK_EQ(r.load_word(off::read_cursor), 256ull);
}

SB_TEST(malformed_lengths_and_cursors) {
    sbtest::AlignedBytes m(kMapBytes);
    init_map(m);
    WireWriter<AtomicRefWords> w(m.span());
    std::vector<float> buf(2 * 513, 0.0f);
    SB_CHECK(w.publish(RecordHeader{0, kRun, 0, 1, 0, 0}, std::span<const float>()) == PublishResult::fault);
    SB_CHECK(w.publish(RecordHeader{0, kRun, 0, 1, 513, 0}, buf) == PublishResult::fault);
    SB_CHECK(w.publish(RecordHeader{0, kRun, 0, 1, 4, 0}, std::span<const float>(buf.data(), 6)) == PublishResult::fault);
    SB_CHECK(w.publish(RecordHeader{0, kRun, 0, 1, 4, 1}, std::span<const float>(buf.data(), 8)) == PublishResult::fault);
    SB_CHECK_EQ(w.load_word(off::write_cursor), 0ull);
    // Reader sees an impossible cursor distance -> fault, never interprets.
    WireReader<AtomicRefWords> r(m.span());
    AtomicRefWords::store(m.span().data() + off::write_cursor, 1000);
    SB_CHECK(!r.attach_at_head());
    AtomicRefWords::store(m.span().data() + off::write_cursor, 0);
    SB_REQUIRE(r.attach_at_head());
    AtomicRefWords::store(m.span().data() + off::write_cursor, 300);
    std::array<std::byte, kRecordStride> scratch{};
    std::uint64_t seq = 0;
    SB_CHECK(r.consume_one(scratch, seq) == ConsumeResult::fault);
    // Wrong-size or misaligned maps are rejected up front.
    SB_CHECK(!WireWriter<AtomicRefWords>(m.span().first(kMapBytes - 1)).valid());
    sbtest::AlignedBytes bigger(kMapBytes + 8);
    SB_CHECK(!WireReader<AtomicRefWords>(bigger.span().subspan(4, kMapBytes)).valid());
}

SB_TEST(record_decode_rejects_corruption) {
    std::array<std::byte, kRecordStride> rec{};
    float s[2] = {1, -1};
    SB_REQUIRE(encode_record(rec, RecordHeader{5, kRun, 10, 1, 1, 0}, s));
    RecordHeader h;
    SB_CHECK(decode_record(rec, 5, kRun, h) == RecordStatus::ok);
    SB_CHECK(decode_record(rec, 6, kRun, h) == RecordStatus::sequence);
    SB_CHECK(decode_record(rec, 5, kRun + 1, h) == RecordStatus::run);
    SB_CHECK(decode_record(std::span<const std::byte>(rec).first(kRecordStride - 1), 5, kRun, h) == RecordStatus::extent);
    auto bad = rec;
    (void)write_le<std::uint32_t>(bad, roff::flags, 2);
    SB_CHECK(decode_record(bad, 5, kRun, h) == RecordStatus::flags);
    bad = rec;
    (void)write_le<std::uint32_t>(bad, roff::frames, 0);
    SB_CHECK(decode_record(bad, 5, kRun, h) == RecordStatus::length);
    (void)write_le<std::uint32_t>(bad, roff::frames, 513);
    SB_CHECK(decode_record(bad, 5, kRun, h) == RecordStatus::length);
    bad = rec;
    (void)write_le<std::uint64_t>(bad, roff::first_frame, UINT64_MAX);
    SB_CHECK(decode_record(bad, 5, kRun, h) == RecordStatus::overflow);
}

// Two threads through the shared image: paced producer, consumer that pauses. Exact
// 24-bit counter with opposite right-channel sign; every gap explained by ipc_drops.
SB_TEST(two_thread_counter_transfer) {
    sbtest::AlignedBytes m(kMapBytes);
    init_map(m);
    WireReader<AtomicRefWords> r(m.span());
    SB_REQUIRE(r.attach_at_head());
    std::atomic<bool> done{false};
    std::uint64_t produced = 0;
    std::thread producer([&] {
        WireWriter<AtomicRefWords> w(m.span());
        sbtest::Rng rng(5);
        std::vector<float> buf;
        for (int i = 0; i < 400000; ++i) {
            const auto n = static_cast<std::uint32_t>(1 + rng.below(512));
            fill(buf, produced, n);
            const auto res = w.publish(RecordHeader{0, kRun, produced, 1, n, 0}, buf);
            if (res == PublishResult::fault) break;
            produced += n;
        }
        done.store(true, std::memory_order_release);
    });
    std::array<std::byte, kRecordStride> scratch{};
    std::uint64_t expect = 0, received = 0, gaps = 0, bad = 0;
    sbtest::Rng rng(6);
    for (;;) {
        std::uint64_t seq = 0;
        const auto res = r.consume_one(scratch, seq);
        if (res == ConsumeResult::fault) { ++bad; break; }
        if (res == ConsumeResult::empty) {
            if (done.load(std::memory_order_acquire) && r.consume_one(scratch, seq) == ConsumeResult::empty) break;
            std::this_thread::yield();
            continue;
        }
        RecordHeader h;
        if (decode_record(scratch, seq, kRun, h) != RecordStatus::ok) { ++bad; continue; }
        if (h.first_frame < expect) ++bad;          // repeat/reorder
        if (h.first_frame > expect) ++gaps;
        for (std::uint32_t k = 0; k < h.frames; ++k) {
            float L = 0, R = 0;
            (void)record_frame(scratch, k, L, R);
            if (L != counter_sample(h.first_frame + k, 0) || R != counter_sample(h.first_frame + k, 1)) { ++bad; break; }
        }
        received += h.frames;
        expect = h.first_frame + h.frames;
        if (rng.below(5000) == 0) std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    producer.join();
    std::printf("  produced=%llu received=%llu ipc_drops=%llu gaps=%llu\n", (unsigned long long)produced,
                (unsigned long long)received, (unsigned long long)r.load_word(off::ipc_drops),
                (unsigned long long)gaps);
    SB_CHECK_EQ(bad, 0ull);
    SB_CHECK_EQ(received + r.load_word(off::ipc_drops), produced);
}

// Paced, no-drop variant: the producer yields while the ring is full, so every frame must
// arrive exactly once, in order, across thousands of wraps (separate from the overload test).
SB_TEST(two_thread_paced_no_drop_exact) {
    sbtest::AlignedBytes m(kMapBytes);
    init_map(m);
    WireReader<AtomicRefWords> r(m.span());
    SB_REQUIRE(r.attach_at_head());
    constexpr int kRecords = 256 * 2500;  // 2,500 full ring wraps
    std::uint64_t produced = 0;
    std::thread producer([&] {
        WireWriter<AtomicRefWords> w(m.span());
        sbtest::Rng rng(15);
        std::vector<float> buf;
        for (int i = 0; i < kRecords; ++i) {
            const auto n = static_cast<std::uint32_t>(1 + rng.below(512));
            fill(buf, produced, n);
            // Pace: wait for space instead of overflowing (test-only pacing; production drops).
            while (w.load_word(off::write_cursor) - w.load_word(off::read_cursor) == kCapacity) std::this_thread::yield();
            if (w.publish(RecordHeader{0, kRun, produced, 1, n, 0}, buf) != PublishResult::committed) break;
            produced += n;
        }
    });
    std::array<std::byte, kRecordStride> scratch{};
    std::uint64_t expect = 0, bad = 0;
    int records = 0;
    while (records < kRecords) {
        std::uint64_t seq = 0;
        const auto res = r.consume_one(scratch, seq);
        if (res == ConsumeResult::fault) { ++bad; break; }
        if (res == ConsumeResult::empty) { std::this_thread::yield(); continue; }
        RecordHeader h;
        if (decode_record(scratch, seq, kRun, h) != RecordStatus::ok || h.first_frame != expect) { ++bad; break; }
        for (std::uint32_t k = 0; k < h.frames; ++k) {
            float L = 0, R = 0;
            (void)record_frame(scratch, k, L, R);
            if (L != counter_sample(expect + k, 0) || R != counter_sample(expect + k, 1)) { ++bad; break; }
        }
        expect += h.frames;
        ++records;
    }
    producer.join();
    std::printf("  paced records=%d frames=%llu ipc_drops=%llu\n", records, (unsigned long long)expect,
                (unsigned long long)r.load_word(off::ipc_drops));
    SB_CHECK_EQ(bad, 0ull);
    SB_CHECK_EQ(expect, produced);
    SB_CHECK_EQ(r.load_word(off::ipc_drops), 0ull);
}
