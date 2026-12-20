// SPDX-License-Identifier: MIT
// T04 (private queue): variable capacities, full queue drops new data without partial
// commit, slot ownership under contention, paused reader, exact loss accounting.
#include <array>
#include <atomic>
#include <chrono>
#include <thread>
#include <vector>

#include "files.hpp"
#include "sb/passthrough.hpp"
#include "sb/spsc_queue.hpp"
#include "sbtest.hpp"

using namespace sb;

namespace {

// Deterministic sample value for absolute frame index f, channel c.
inline float pattern(std::uint64_t f, int c) {
    const auto v = static_cast<std::int32_t>(f & 0xFFFFFF);  // 24-bit counter
    return static_cast<float>(c == 0 ? v : -v);               // opposite right-channel sign
}

}  // namespace

SB_TEST(variable_capacities_and_cursor_wrap) {
    for (std::size_t cap : {std::size_t{1}, std::size_t{2}, std::size_t{3}, std::size_t{7}, std::size_t{64},
                            std::size_t{255}, std::size_t{256}, std::size_t{257}}) {
        SpscRecordQueue q(cap);
        SB_CHECK_EQ(q.capacity(), cap);
        std::uint64_t next_write = 0, next_read = 0;
        sbtest::Rng rng(cap);
        for (int step = 0; step < 20000; ++step) {
            if (rng.below(2)) {
                const std::size_t want = 1 + rng.below(cap);
                if (q.free_slots() >= want) {
                    for (std::size_t i = 0; i < want; ++i) q.producer_slot(i).first_frame = next_write + i;
                    q.commit(want);
                    next_write += want;
                }
            } else {
                const std::size_t avail = q.available();
                const std::size_t take = avail ? 1 + rng.below(avail) : 0;
                for (std::size_t i = 0; i < take; ++i) SB_CHECK_EQ(q.consumer_slot(i).first_frame, next_read + i);
                q.release(take);
                next_read += take;
            }
            SB_CHECK_EQ(q.available(), static_cast<std::size_t>(next_write - next_read));
            SB_CHECK(q.available() <= cap);
        }
        SB_CHECK(next_write > cap * 10);  // many wraps
    }
}

SB_TEST(full_queue_drops_whole_callback_without_partial_commit) {
    SpscRecordQueue q(8);
    CaptureFrontEnd cap(q, 8192);
    std::vector<float> buf(8192, 0.5f);
    float* ch[2] = {buf.data(), buf.data()};
    BusView<const float> in{ch, 2, 0, true};
    SB_REQUIRE(cap.capture(in, 512 * 6, {1, 1, 1}) == CaptureResult::published);  // 6 of 8 slots
    SB_CHECK_EQ(q.write_cursor(), 6ull);
    // Needs 3 pieces, only 2 free: refuse entirely.
    SB_CHECK(cap.capture(in, 1025, {1, 1, 2}) == CaptureResult::dropped_full);
    SB_CHECK_EQ(q.write_cursor(), 6ull);
    SB_CHECK_EQ(cap.frames_dropped_full(), 1025ull);
    // Fits exactly.
    SB_CHECK(cap.capture(in, 1024, {1, 1, 3}) == CaptureResult::published);
    SB_CHECK_EQ(q.write_cursor(), 8ull);
    SB_CHECK(cap.capture(in, 1, {1, 1, 4}) == CaptureResult::dropped_full);
    SB_CHECK_EQ(cap.frames_dropped_full(), 1026ull);
    // Gap visible: next index = 3072 + 1025 + 1024 + 1.
    q.release(8);
    SB_REQUIRE(cap.capture(in, 1, {1, 1, 5}) == CaptureResult::published);
    SB_CHECK_EQ(q.consumer_slot(0).first_frame, 3072ull + 1025 + 1024 + 1);
    // Token change restarts the index at zero.
    q.release(1);
    SB_REQUIRE(cap.capture(in, 3, {2, 1, 6}) == CaptureResult::published);
    SB_CHECK_EQ(q.consumer_slot(0).first_frame, 0ull);
    SB_CHECK_EQ(q.consumer_slot(0).token, 2ull);
}

// Two threads, randomized callback sizes, randomized consumer batches with deliberate
// pauses. A per-slot ownership state machine (test instrumentation around the queue API)
// detects any write to a slot the consumer still owns or any read of an unpublished slot.
SB_TEST(two_thread_contention_slot_ownership_and_exact_loss) {
    constexpr std::size_t kCap = 256;
    enum : int { kFree = 0, kWriting = 1, kPublished = 2, kReading = 3 };
    SpscRecordQueue q(kCap);
    CaptureFrontEnd cap(q, 8192);
    std::array<std::atomic<int>, kCap> own{};
    std::atomic<std::uint64_t> violations{0};
    std::atomic<bool> producer_done{false};

    constexpr std::uint64_t kCallbacks = 400000;
    std::uint64_t produced_frames = 0;

    std::thread consumer([&] {
        sbtest::Rng rng(77);
        std::uint64_t expect_first = 0;
        std::uint64_t gaps = 0, torn = 0, consumed = 0;
        std::uint64_t r = 0;
        for (;;) {
            const std::size_t avail = q.available();
            if (avail == 0) {
                if (producer_done.load(std::memory_order_acquire) && q.available() == 0) break;
                std::this_thread::yield();
                continue;
            }
            const std::size_t take = 1 + rng.below(avail);
            for (std::size_t i = 0; i < take; ++i) {
                const std::size_t slot = static_cast<std::size_t>((r + i) % kCap);
                // A slot the queue exposes must be marked kPublished by the producer. If the
                // producer published into slots it found only inside capture() (free space grew
                // after its pre-check), it marks them right after capture(): wait briefly for that.
                // Any other state (kReading) or a timeout is an ownership violation.
                int expected = kPublished;
                bool ok = false;
                for (int spin = 0; spin < 2000000; ++spin) {
                    expected = kPublished;
                    if (own[slot].compare_exchange_strong(expected, kReading)) { ok = true; break; }
                    if (expected != kFree) break;
                    std::this_thread::yield();
                }
                if (!ok) violations.fetch_add(1);
                const LocalRecord& rec = q.consumer_slot(i);
                if (rec.first_frame != expect_first) {
                    if (rec.first_frame < expect_first) ++torn; else ++gaps;
                }
                for (std::uint32_t k = 0; k < rec.frames; ++k) {
                    const std::uint64_t f = rec.first_frame + k;
                    if (rec.samples[2 * k] != pattern(f, 0) || rec.samples[2 * k + 1] != pattern(f, 1)) {
                        ++torn;
                        break;
                    }
                }
                expect_first = rec.first_frame + rec.frames;
                consumed += rec.frames;
                own[slot].store(kFree);
            }
            q.release(take);
            r += take;
            const auto pause = rng.below(1000);
            if (pause == 0) std::this_thread::sleep_for(std::chrono::milliseconds(20));  // paused reader
            else if (pause < 50) std::this_thread::yield();
        }
        SB_CHECK_EQ(torn, 0ull);
        // Every gap the consumer sees must be explained by producer-side drops.
        SB_CHECK_EQ(consumed + cap.frames_dropped_full(), cap.next_frame_index());
        std::printf("  consumed_frames=%llu gaps_seen=%llu\n", static_cast<unsigned long long>(consumed),
                    static_cast<unsigned long long>(gaps));
    });

    sbtest::Rng rng(1234);
    std::vector<float> l(8192), rr(8192);
    float* ch[2] = {l.data(), rr.data()};
    std::uint64_t w = 0;
    std::uint64_t full_events = 0;
    std::uint64_t late_room = 0;
    for (std::uint64_t cb = 0; cb < kCallbacks; ++cb) {
        static const std::int32_t sizes[] = {1, 32, 64, 127, 128, 256, 511, 512, 513, 1024, 2048, 4096, 8192};
        const std::int32_t n = sizes[rng.below(std::size(sizes))];
        for (std::int32_t i = 0; i < n; ++i) {
            l[i] = pattern(produced_frames + i, 0);
            rr[i] = pattern(produced_frames + i, 1);
        }
        const std::size_t pieces = (static_cast<std::size_t>(n) + 511) / 512;
        const bool room = q.free_slots() >= pieces;
        // Ownership instrumentation: the consumer marks a slot kFree *before* releasing it, so
        // a slot the producer may write must already be kFree. The producer marks the slots it
        // is about to fill kPublished *before* capture() commits them; the consumer can only
        // observe them after the commit, so it must always find kPublished.
        if (room) {
            for (std::size_t p = 0; p < pieces; ++p) {
                int expected = kFree;
                if (!own[(w + p) % kCap].compare_exchange_strong(expected, kPublished)) violations.fetch_add(1);
            }
        }
        const auto res = cap.capture(BusView<const float>{ch, 2, 0, true}, n, {1, 1, cb});
        if (res == CaptureResult::published) {
            if (!room) {
                // Legal: the consumer released slots between the pre-check and capture().
                // Those slots were kFree (consumer marks before release); claim them now.
                ++late_room;
                for (std::size_t p = 0; p < pieces; ++p) {
                    int expected = kFree;
                    if (!own[(w + p) % kCap].compare_exchange_strong(expected, kPublished)) violations.fetch_add(1);
                }
            }
            w += pieces;
        } else {
            SB_CHECK(res == CaptureResult::dropped_full);
            // Free space only grows between pre-check and capture (single producer), so a
            // drop after a successful pre-check would be a queue defect.
            SB_CHECK(!room);
            ++full_events;
        }
        produced_frames += static_cast<std::uint64_t>(n);
    }
    producer_done.store(true, std::memory_order_release);
    consumer.join();
    SB_CHECK_EQ(cap.next_frame_index(), produced_frames);
    SB_CHECK(full_events > 0);  // the paused reader really forced drops
    std::printf("  late_room_publications=%llu\n", static_cast<unsigned long long>(late_room));
    std::printf("  callbacks=%llu produced_frames=%llu dropped_full=%llu full_events=%llu violations=%llu\n",
                static_cast<unsigned long long>(kCallbacks), static_cast<unsigned long long>(produced_frames),
                static_cast<unsigned long long>(cap.frames_dropped_full()),
                static_cast<unsigned long long>(full_events), static_cast<unsigned long long>(violations.load()));
    SB_CHECK_EQ(violations.load(), 0ull);
}

// Paced, no-drop variant: the producer waits for room, so every callback arrives exactly once.
SB_TEST(two_thread_paced_no_drop_exact) {
    SpscRecordQueue q(256);
    CaptureFrontEnd cap(q, 8192);
    constexpr std::uint64_t kCallbacks = 200000;
    std::uint64_t produced = 0;
    std::atomic<bool> done{false};
    std::uint64_t consumed = 0, bad = 0;
    std::thread consumer([&] {
        std::uint64_t expect = 0;
        for (;;) {
            const std::size_t avail = q.available();
            if (avail == 0) {
                if (done.load(std::memory_order_acquire) && q.available() == 0) break;
                std::this_thread::yield();
                continue;
            }
            for (std::size_t i = 0; i < avail; ++i) {
                const LocalRecord& rec = q.consumer_slot(i);
                if (rec.first_frame != expect) ++bad;
                for (std::uint32_t k = 0; k < rec.frames; ++k)
                    if (rec.samples[2 * k] != pattern(expect + k, 0) || rec.samples[2 * k + 1] != pattern(expect + k, 1)) { ++bad; break; }
                expect = rec.first_frame + rec.frames;
                consumed += rec.frames;
            }
            q.release(avail);
        }
    });
    sbtest::Rng rng(4321);
    std::vector<float> l(8192), r(8192);
    float* ch[2] = {l.data(), r.data()};
    for (std::uint64_t cb = 0; cb < kCallbacks; ++cb) {
        const auto n = static_cast<std::int32_t>(1 + rng.below(2048));
        for (std::int32_t i = 0; i < n; ++i) {
            l[i] = pattern(produced + i, 0);
            r[i] = pattern(produced + i, 1);
        }
        const std::size_t pieces = (static_cast<std::size_t>(n) + 511) / 512;
        while (q.free_slots() < pieces) std::this_thread::yield();  // test-only pacing
        SB_REQUIRE(cap.capture(BusView<const float>{ch, 2, 0, true}, n, {1, 1, cb}) == CaptureResult::published);
        produced += static_cast<std::uint64_t>(n);
    }
    done.store(true, std::memory_order_release);
    consumer.join();
    std::printf("  paced callbacks=%llu frames=%llu dropped=%llu\n", (unsigned long long)kCallbacks,
                (unsigned long long)consumed, (unsigned long long)cap.frames_dropped_full());
    SB_CHECK_EQ(bad, 0ull);
    SB_CHECK_EQ(consumed, produced);
    SB_CHECK_EQ(cap.frames_dropped_full(), 0ull);
}
