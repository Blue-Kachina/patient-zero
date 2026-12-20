// SPDX-License-Identifier: MIT
// Private in-process capture queue (docs/02-architecture.md "Producer handoff").
// Single producer (audio callback) / single consumer (sender worker). Storage is
// allocated and pre-touched in the constructor (setup thread). Producer and consumer
// operations never allocate, lock or wait.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>

#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4324)  // padding from alignas is intentional (cache-line isolation)
#endif

namespace sb {

inline constexpr std::size_t kCacheLine = 64;
inline constexpr std::uint32_t kLocalMaxFrames = 512;

static_assert(std::atomic<std::uint64_t>::is_always_lock_free, "lock-free 64-bit atomics required");

// Same logical fields as a wire record plus local identity tokens.
struct alignas(kCacheLine) LocalRecord {
    std::uint64_t token = 0;            // PublicationToken word at capture time
    std::uint64_t config_revision = 0;  // ConfigWord revision at capture time
    std::uint64_t first_frame = 0;      // cumulative first-frame index within the token's run
    std::uint64_t qpc = 0;              // callback-entry QPC ticks; shared by pieces of one callback
    std::uint32_t frames = 0;           // 1..512
    std::uint32_t reserved = 0;
    float samples[kLocalMaxFrames * 2] = {};  // interleaved L,R
};

class SpscRecordQueue {
public:
    // Allocates and touches all storage. Not real-time safe. capacity >= 1.
    explicit SpscRecordQueue(std::size_t capacity)
        : capacity_(capacity == 0 ? 1 : capacity), slots_(new LocalRecord[capacity_]) {
        // Value-initialized by new[] above (members have default initializers): pages touched.
        for (std::size_t i = 0; i < capacity_; ++i) slots_[i].reserved = 0;
    }
    SpscRecordQueue(const SpscRecordQueue&) = delete;
    SpscRecordQueue& operator=(const SpscRecordQueue&) = delete;

    [[nodiscard]] std::size_t capacity() const noexcept { return capacity_; }

    // ---- producer side ----
    [[nodiscard]] std::size_t free_slots() const noexcept {
        const std::uint64_t w = write_.value.load(std::memory_order_relaxed);
        const std::uint64_t r = read_.value.load(std::memory_order_acquire);
        return capacity_ - static_cast<std::size_t>(w - r);
    }
    // Slot `i` past the current write cursor. Valid only for i < free_slots() just observed.
    [[nodiscard]] LocalRecord& producer_slot(std::size_t i) noexcept {
        const std::uint64_t w = write_.value.load(std::memory_order_relaxed);
        return slots_[static_cast<std::size_t>((w + i) % capacity_)];
    }
    // Publishes n filled slots at once (release). n must not exceed the reserved count.
    void commit(std::size_t n) noexcept {
        const std::uint64_t w = write_.value.load(std::memory_order_relaxed);
        write_.value.store(w + n, std::memory_order_release);
    }

    // ---- consumer side ----
    [[nodiscard]] std::size_t available() const noexcept {
        const std::uint64_t w = write_.value.load(std::memory_order_acquire);
        const std::uint64_t r = read_.value.load(std::memory_order_relaxed);
        return static_cast<std::size_t>(w - r);
    }
    // Slot `i` past the read cursor. Valid only for i < available() just observed.
    [[nodiscard]] const LocalRecord& consumer_slot(std::size_t i) const noexcept {
        const std::uint64_t r = read_.value.load(std::memory_order_relaxed);
        return slots_[static_cast<std::size_t>((r + i) % capacity_)];
    }
    // Returns n slots to the producer (release).
    void release(std::size_t n) noexcept {
        const std::uint64_t r = read_.value.load(std::memory_order_relaxed);
        read_.value.store(r + n, std::memory_order_release);
    }

    // Diagnostics only (any thread).
    [[nodiscard]] std::uint64_t write_cursor() const noexcept {
        return write_.value.load(std::memory_order_acquire);
    }
    [[nodiscard]] std::uint64_t read_cursor() const noexcept {
        return read_.value.load(std::memory_order_acquire);
    }

private:
    struct alignas(kCacheLine) Cursor {
        std::atomic<std::uint64_t> value{0};
    };
    const std::size_t capacity_;
    std::unique_ptr<LocalRecord[]> slots_;
    Cursor write_;  // separate cache lines
    Cursor read_;
};

}  // namespace sb

#if defined(_MSC_VER)
#pragma warning(pop)
#endif
