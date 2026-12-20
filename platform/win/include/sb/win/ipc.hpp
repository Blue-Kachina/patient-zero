// SPDX-License-Identifier: MIT
// sb-win: Win32 adapters for SBIPC 1.0 (docs/03). Handles, views, leases, names, security,
// interlocked header words, QPC and interruptible waits. Depends on sb-core; the core never
// includes this header.
#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cstdint>
#include <string>
#include <string_view>

#include "sb/protocol.hpp"

namespace sb::win {

enum class Status {
    ok,
    busy,           // lease held by another owner (reader: "In use"; writer: conflict)
    stale_name,     // writer: mapping name still exists (old view alive); retry every 100 ms
    not_found,      // no such mapping/object
    access_denied,  // object exists but our token may not open it
    too_small,      // mapping shorter than the protocol extent
    initializing,   // lifecycle 0
    closing,        // lifecycle 2
    stale,          // ready, but heartbeat expired or persistently in the future (dead/hung writer)
    incompatible,   // header rejected (format/metadata/unknown lifecycle)
    os_error,
};
[[nodiscard]] const char* to_string(Status s) noexcept;

// ---- RAII owners --------------------------------------------------------------
class UniqueHandle {
public:
    UniqueHandle() noexcept = default;
    explicit UniqueHandle(HANDLE h) noexcept : h_(h == INVALID_HANDLE_VALUE ? nullptr : h) {}
    UniqueHandle(UniqueHandle&& o) noexcept : h_(o.release()) {}
    UniqueHandle& operator=(UniqueHandle&& o) noexcept { reset(o.release()); return *this; }
    UniqueHandle(const UniqueHandle&) = delete;
    UniqueHandle& operator=(const UniqueHandle&) = delete;
    ~UniqueHandle() { reset(); }
    [[nodiscard]] HANDLE get() const noexcept { return h_; }
    [[nodiscard]] explicit operator bool() const noexcept { return h_ != nullptr; }
    HANDLE release() noexcept { HANDLE h = h_; h_ = nullptr; return h; }
    void reset(HANDLE h = nullptr) noexcept { if (h_) ::CloseHandle(h_); h_ = h; }

private:
    HANDLE h_ = nullptr;
};

class MappedView {
public:
    MappedView() noexcept = default;
    MappedView(void* p, std::size_t n) noexcept : p_(p), n_(n) {}
    MappedView(MappedView&& o) noexcept : p_(o.p_), n_(o.n_) { o.p_ = nullptr; o.n_ = 0; }
    MappedView& operator=(MappedView&& o) noexcept {
        reset();
        p_ = o.p_; n_ = o.n_; o.p_ = nullptr; o.n_ = 0;
        return *this;
    }
    MappedView(const MappedView&) = delete;
    MappedView& operator=(const MappedView&) = delete;
    ~MappedView() { reset(); }
    void reset() noexcept { if (p_) ::UnmapViewOfFile(p_); p_ = nullptr; n_ = 0; }
    [[nodiscard]] bool valid() const noexcept { return p_ != nullptr; }
    [[nodiscard]] MutBytes bytes() const noexcept { return {static_cast<std::byte*>(p_), n_}; }

private:
    void* p_ = nullptr;
    std::size_t n_ = 0;
};

// ---- Identity, names, security --------------------------------------------------
// Canonical text of the token's logon SID (group with SE_GROUP_LOGON_ID). Fails closed.
[[nodiscard]] Status logon_sid_string(std::wstring& out, DWORD& error) noexcept;

struct RouteNames {
    std::wstring writer, reader, audio;
};
// Production: Local\PatientZero.v1.<sid>.<bus>.{Writer,Reader,Audio}.
// A non-empty test_tag selects an isolated test namespace:
// Local\PatientZeroTest.<tag>.v1.<sid>.<bus>.*  (never used by product builds).
[[nodiscard]] RouteNames make_route_names(std::wstring_view logon_sid, std::uint32_t route,
                                          std::wstring_view test_tag = {});
[[nodiscard]] bool parse_route_letter(std::string_view s, std::uint32_t& route) noexcept;  // "A".."H" or "1".."8"

// Protected DACL granting only the given SID full access: D:P(A;;GA;;;<sid>). Non-inheritable.
class SecurityAttributes {
public:
    SecurityAttributes() noexcept = default;
    SecurityAttributes(SecurityAttributes&&) = delete;
    ~SecurityAttributes();
    [[nodiscard]] Status init_for_sid(std::wstring_view sid, DWORD& error) noexcept;
    [[nodiscard]] Status init_from_sddl(std::wstring_view sddl, DWORD& error) noexcept;  // tests only
    [[nodiscard]] SECURITY_ATTRIBUTES* get() noexcept { return sd_ ? &sa_ : nullptr; }

private:
    SECURITY_ATTRIBUTES sa_{};
    PSECURITY_DESCRIPTOR sd_ = nullptr;
};

// ---- Lease: named mutex, single WaitForSingleObject(h, 0) on the owning thread ---------
class Lease {
public:
    Lease() noexcept = default;
    Lease(Lease&&) noexcept;
    Lease& operator=(Lease&&) noexcept;
    ~Lease() { release(); }
    // ok (acquired), busy (timeout), or os_error / access_denied.
    [[nodiscard]] Status acquire(const std::wstring& name, SECURITY_ATTRIBUTES* sa, DWORD& error) noexcept;
    [[nodiscard]] bool held() const noexcept { return owned_; }
    [[nodiscard]] bool was_abandoned() const noexcept { return abandoned_; }
    // Releases exactly once, from the acquiring thread. Returns false on a wrong-thread call.
    bool release() noexcept;

private:
    UniqueHandle h_;
    DWORD owner_thread_ = 0;
    bool owned_ = false;
    bool abandoned_ = false;
};

// ---- Header words and clock -------------------------------------------------------
struct InterlockedWords {
    static std::uint64_t load(std::byte* p) noexcept {
        return static_cast<std::uint64_t>(
            ::InterlockedCompareExchange64(reinterpret_cast<volatile LONG64*>(p), 0, 0));
    }
    static void store(std::byte* p, std::uint64_t v) noexcept {
        ::InterlockedExchange64(reinterpret_cast<volatile LONG64*>(p), static_cast<LONG64>(v));
    }
};

[[nodiscard]] inline std::uint64_t qpc_now() noexcept {
    LARGE_INTEGER t;
    ::QueryPerformanceCounter(&t);
    return static_cast<std::uint64_t>(t.QuadPart);
}
[[nodiscard]] inline std::uint64_t qpc_frequency() noexcept {
    LARGE_INTEGER f;
    ::QueryPerformanceFrequency(&f);
    return static_cast<std::uint64_t>(f.QuadPart);
}

// Nonzero random 64-bit value from the system RNG; false on failure (fail closed).
[[nodiscard]] bool random_u64(std::uint64_t& out) noexcept;

// One-shot waitable timer: high resolution where the OS supports it (Windows 10 1803+), else a
// regular timer. Returns nullptr only if neither can be created. The caller owns the handle.
[[nodiscard]] HANDLE create_wait_timer() noexcept;

// Interruptible high-resolution waits (docs/06 W6). No global timer changes, no spinning.
class Waiter {
public:
    Waiter() noexcept;
    [[nodiscard]] bool valid() const noexcept { return timer_ && stop_; }
    // Waits up to `ns`. Returns false if the stop event was signalled.
    bool wait_ns(std::uint64_t ns) noexcept;
    void request_stop() noexcept { ::SetEvent(stop_.get()); }
    [[nodiscard]] bool stop_requested() const noexcept { return ::WaitForSingleObject(stop_.get(), 0) == WAIT_OBJECT_0; }

private:
    UniqueHandle timer_, stop_;
};

// ---- Endpoints ----------------------------------------------------------------------
struct EndpointConfig {
    std::uint32_t route = 0;
    std::wstring test_tag;  // empty = production namespace
};

// Writer: lease, fresh generation, heartbeat, run word, retirement (docs/03 "Writer lifetime").
// All calls on one worker thread.
class WriterEndpoint {
public:
    explicit WriterEndpoint(EndpointConfig cfg) noexcept : cfg_(std::move(cfg)) {}
    ~WriterEndpoint() { retire(); lease_.release(); }
    [[nodiscard]] Status init(DWORD& error) noexcept;  // SID, names, security
    [[nodiscard]] Status claim_lease(DWORD& error) noexcept;
    [[nodiscard]] bool lease_was_abandoned() const noexcept { return lease_.was_abandoned(); }
    // Creates and publishes a fresh mapping. stale_name when the name still exists.
    [[nodiscard]] Status create_generation(std::uint32_t rate_hz, std::uint64_t run_word, DWORD& error) noexcept;
    [[nodiscard]] bool live() const noexcept { return view_.valid(); }
    [[nodiscard]] MutBytes map() const noexcept { return view_.bytes(); }
    [[nodiscard]] const wire::HeaderMetadata& metadata() const noexcept { return md_; }
    void heartbeat(std::uint64_t now) noexcept;
    void set_run(std::uint64_t run_word) noexcept;
    // 1.1 transport words (docs/12): interlocked stores at 88 (word) and 96 (QPC).
    void set_transport(std::uint64_t word, std::uint64_t qpc) noexcept;
    // Publish closing first, then unmap, close the mapping. Keeps the lease.
    void retire() noexcept;
    void release_lease() noexcept { lease_.release(); }
    [[nodiscard]] const RouteNames& names() const noexcept { return names_; }

private:
    EndpointConfig cfg_;
    std::wstring sid_;
    RouteNames names_;
    SecurityAttributes sa_;
    Lease lease_;
    UniqueHandle mapping_;
    MappedView view_;
    wire::HeaderMetadata md_{};
};

// Reader: lease, open/validate/attach (docs/03 "Reader lifetime").
class ReaderEndpoint {
public:
    explicit ReaderEndpoint(EndpointConfig cfg) noexcept : cfg_(std::move(cfg)) {}
    ~ReaderEndpoint() { close_view(); lease_.release(); }
    [[nodiscard]] Status init(DWORD& error) noexcept;
    [[nodiscard]] Status claim_lease(DWORD& error) noexcept;
    [[nodiscard]] bool lease_was_abandoned() const noexcept { return lease_.was_abandoned(); }
    // Opens, maps the exact extent, requires ready and a fresh heartbeat, copies metadata,
    // rechecks lifecycle. Holds no view on any failure.
    [[nodiscard]] Status open_view(std::uint64_t local_qpc_freq, DWORD& error) noexcept;
    [[nodiscard]] bool live() const noexcept { return view_.valid(); }
    [[nodiscard]] MutBytes map() const noexcept { return view_.bytes(); }
    [[nodiscard]] const wire::HeaderMetadata& metadata() const noexcept { return md_; }
    [[nodiscard]] std::uint64_t load(std::size_t offset) const noexcept {
        return InterlockedWords::load(view_.bytes().data() + offset);
    }
    void close_view() noexcept { view_.reset(); mapping_.reset(); }
    void release_lease() noexcept { lease_.release(); }

private:
    EndpointConfig cfg_;
    std::wstring sid_;
    RouteNames names_;
    SecurityAttributes sa_;
    Lease lease_;
    UniqueHandle mapping_;
    MappedView view_;
    wire::HeaderMetadata md_{};
};

// Read-only logical observer (sb-inspect). Never takes the reader lease, never stores a
// cursor and never reads a sample slot. Uses a short-lived writable view because
// InterlockedCompareExchange64 requires write access (docs/03).
struct RouteSnapshot {
    std::uint32_t route = 0;
    Status open = Status::not_found;
    bool transient = false;  // inconsistent R/W samples after bounded retries
    std::uint64_t lifecycle = 0, run = 0, heartbeat = 0, w = 0, r = 0;
    std::uint64_t rt_drops = 0, ipc_drops = 0, stale_drops = 0;
    wire::HeaderStatus header = wire::HeaderStatus::extent;
    wire::HeaderMetadata md{};
    std::uint64_t now = 0;
    bool writer_lease_object = false, reader_lease_object = false;
};
[[nodiscard]] RouteSnapshot observe_route(const std::wstring& sid, std::uint32_t route, std::wstring_view test_tag,
                                          std::uint64_t local_qpc_freq) noexcept;

}  // namespace sb::win
