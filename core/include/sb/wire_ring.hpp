// SPDX-License-Identifier: MIT
// SBIPC 1.0 publication/consumption algorithm (docs/03-protocol.md "Publication algorithm").
// Header words are accessed only through a WordAccess policy:
//   static std::uint64_t load(std::byte* p) noexcept;   // full-barrier 64-bit load
//   static void store(std::byte* p, std::uint64_t v) noexcept;  // full-barrier 64-bit store
// M2 supplies a Win32 InterlockedCompareExchange64/InterlockedExchange64 policy.
// AtomicRefWords is the portable in-process policy used by unit tests.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>

#include "sb/protocol.hpp"

namespace sb::wire {

struct AtomicRefWords {
    static_assert(std::atomic_ref<std::uint64_t>::required_alignment <= 8);
    static std::uint64_t load(std::byte* p) noexcept {
        return std::atomic_ref<std::uint64_t>(*reinterpret_cast<std::uint64_t*>(p)).load(std::memory_order_seq_cst);
    }
    static void store(std::byte* p, std::uint64_t v) noexcept {
        std::atomic_ref<std::uint64_t>(*reinterpret_cast<std::uint64_t*>(p)).store(v, std::memory_order_seq_cst);
    }
};

// True when every mutable header word of a mapping at `base` is 8-aligned.
[[nodiscard]] inline bool mutable_words_aligned(const std::byte* base) noexcept {
    const auto addr = reinterpret_cast<std::uintptr_t>(base);
    for (std::size_t o : kMutableWords) {
        if ((addr + o) % 8 != 0) return false;
    }
    return true;
}

// Fault-injection points around every cursor store (docs/09 T07). The default compiles away.
// Test tools supply a type with the same members to terminate deliberately at a boundary.
struct NoRingHooks {
    void before_commit(std::uint64_t /*sequence*/) noexcept {}
    void after_commit(std::uint64_t /*sequence*/) noexcept {}
    void before_release(std::uint64_t /*sequence*/) noexcept {}
    void after_release(std::uint64_t /*sequence*/) noexcept {}
};

enum class PublishResult { committed, full, fault };
enum class ConsumeResult { empty, copied, fault };

template <typename Words, typename Hooks = NoRingHooks>
class WireWriter {
public:
    // `map` must be exactly kMapBytes, 8-aligned. Starts at W as currently published.
    explicit WireWriter(MutBytes map, Hooks hooks = {}) noexcept : map_(map), hooks_(hooks) {
        valid_ = map_.size() == kMapBytes && mutable_words_aligned(map_.data());
        if (valid_) w_ = Words::load(word(off::write_cursor));
    }
    [[nodiscard]] bool valid() const noexcept { return valid_; }
    [[nodiscard]] std::uint64_t local_write_cursor() const noexcept { return w_; }

    // Fills slot[w % 256] completely, then stores W = w + 1. Full ring -> counts loss, drops.
    PublishResult publish(const RecordHeader& hdr_in, std::span<const float> interleaved) noexcept {
        if (!valid_) return PublishResult::fault;
        const std::uint64_t r = Words::load(word(off::read_cursor));
        if (r > w_ || w_ - r > kCapacity) return PublishResult::fault;
        if (w_ - r == kCapacity) {
            add_counter(off::ipc_drops, hdr_in.frames);
            return PublishResult::full;
        }
        if (add_overflows(w_, 1)) return PublishResult::fault;
        RecordHeader hdr = hdr_in;
        hdr.sequence = w_;
        if (!encode_record(map_.subspan(record_offset(w_), kRecordStride), hdr, interleaved)) {
            return PublishResult::fault;
        }
        hooks_.before_commit(w_);
        Words::store(word(off::write_cursor), w_ + 1);
        hooks_.after_commit(w_);
        ++w_;
        return PublishResult::committed;
    }

    void store_word(std::size_t offset, std::uint64_t v) noexcept { Words::store(word(offset), v); }
    [[nodiscard]] std::uint64_t load_word(std::size_t offset) noexcept { return Words::load(word(offset)); }
    void add_counter(std::size_t offset, std::uint64_t n) noexcept {
        // Publisher-owned counters: single writer, so load+store is sufficient.
        Words::store(word(offset), Words::load(word(offset)) + n);
    }

private:
    std::byte* word(std::size_t o) noexcept { return map_.data() + o; }
    MutBytes map_;
    Hooks hooks_;
    std::uint64_t w_ = 0;
    bool valid_ = false;
};

template <typename Words, typename Hooks = NoRingHooks>
class WireReader {
public:
    explicit WireReader(MutBytes map, Hooks hooks = {}) noexcept : map_(map), hooks_(hooks) {
        valid_ = map_.size() == kMapBytes && mutable_words_aligned(map_.data());
    }
    [[nodiscard]] bool valid() const noexcept { return valid_; }

    // New attachment: publish R = W, skipping everything already committed.
    // Returns false (fault) for an impossible cursor distance.
    bool attach_at_head() noexcept {
        if (!valid_) return false;
        const std::uint64_t w = Words::load(word(off::write_cursor));
        const std::uint64_t r = Words::load(word(off::read_cursor));
        if (r > w || w - r > kCapacity) return false;
        Words::store(word(off::read_cursor), w);
        r_ = w;
        attached_ = true;
        return true;
    }
    // Offline fixtures only: adopt the existing R (already-attached reader).
    bool adopt_existing_cursor() noexcept {
        if (!valid_) return false;
        r_ = Words::load(word(off::read_cursor));
        attached_ = true;
        return true;
    }
    [[nodiscard]] std::uint64_t local_read_cursor() const noexcept { return r_; }

    // Copies exactly one record into `scratch` (kRecordStride bytes) and releases its slot.
    // `sequence_out` receives the sequence the slot must carry.
    ConsumeResult consume_one(std::span<std::byte, kRecordStride> scratch, std::uint64_t& sequence_out) noexcept {
        if (!valid_ || !attached_) return ConsumeResult::fault;
        const std::uint64_t w = Words::load(word(off::write_cursor));
        if (r_ > w || w - r_ > kCapacity) return ConsumeResult::fault;
        if (w == r_) return ConsumeResult::empty;
        std::memcpy(scratch.data(), map_.data() + record_offset(r_), kRecordStride);
        sequence_out = r_;
        hooks_.before_release(r_);
        Words::store(word(off::read_cursor), r_ + 1);
        hooks_.after_release(r_);
        ++r_;
        return ConsumeResult::copied;
    }

    [[nodiscard]] std::uint64_t load_word(std::size_t offset) noexcept { return Words::load(word(offset)); }

private:
    std::byte* word(std::size_t o) noexcept { return map_.data() + o; }
    MutBytes map_;
    Hooks hooks_;
    std::uint64_t r_ = 0;
    bool valid_ = false;
    bool attached_ = false;
};

}  // namespace sb::wire
