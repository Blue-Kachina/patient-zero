// SPDX-License-Identifier: MIT
#include "sb/win/ipc.hpp"

#include "sb/receiver_policy.hpp"
#include "sb/wire_ring.hpp"

#include <bcrypt.h>
#include <sddl.h>

#include <algorithm>
#include <memory>
#include <utility>
#include <vector>

namespace sb::win {

const char* to_string(Status s) noexcept {
    switch (s) {
        case Status::ok: return "ok";
        case Status::busy: return "busy";
        case Status::stale_name: return "stale_name";
        case Status::not_found: return "not_found";
        case Status::access_denied: return "access_denied";
        case Status::too_small: return "too_small";
        case Status::initializing: return "initializing";
        case Status::closing: return "closing";
        case Status::stale: return "stale";
        case Status::incompatible: return "incompatible";
        case Status::os_error: return "os_error";
    }
    return "?";
}

namespace {
Status from_error(DWORD e) noexcept {
    switch (e) {
        case ERROR_FILE_NOT_FOUND:
        case ERROR_PATH_NOT_FOUND: return Status::not_found;
        case ERROR_ACCESS_DENIED: return Status::access_denied;
        default: return Status::os_error;
    }
}
}  // namespace

// ---- identity -------------------------------------------------------------------------
Status logon_sid_string(std::wstring& out, DWORD& error) noexcept {
    error = 0;
    HANDLE raw = nullptr;
    if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &raw)) {
        error = ::GetLastError();
        return Status::os_error;
    }
    UniqueHandle token(raw);
    DWORD needed = 0;
    ::GetTokenInformation(token.get(), TokenGroups, nullptr, 0, &needed);
    if (needed == 0) {
        error = ::GetLastError();
        return Status::os_error;
    }
    std::vector<std::byte> buf(needed);
    if (!::GetTokenInformation(token.get(), TokenGroups, buf.data(), needed, &needed)) {
        error = ::GetLastError();
        return Status::os_error;
    }
    const auto* groups = reinterpret_cast<const TOKEN_GROUPS*>(buf.data());
    for (DWORD i = 0; i < groups->GroupCount; ++i) {
        const SID_AND_ATTRIBUTES& g = groups->Groups[i];
        if ((g.Attributes & SE_GROUP_LOGON_ID) == SE_GROUP_LOGON_ID && ::IsValidSid(g.Sid)) {
            LPWSTR text = nullptr;
            if (!::ConvertSidToStringSidW(g.Sid, &text)) {
                error = ::GetLastError();
                return Status::os_error;
            }
            out.assign(text);
            ::LocalFree(text);
            // Canonical logon SIDs look like S-1-5-5-X-Y. Fail closed on anything else.
            if (out.rfind(L"S-1-5-5-", 0) != 0) {
                out.clear();
                error = ERROR_INVALID_SID;
                return Status::os_error;
            }
            return Status::ok;
        }
    }
    error = ERROR_NOT_FOUND;
    return Status::os_error;
}

RouteNames make_route_names(std::wstring_view sid, std::uint32_t route, std::wstring_view test_tag) {
    std::wstring base = test_tag.empty() ? std::wstring(L"Local\\PatientZero.v1.")
                                         : std::wstring(L"Local\\PatientZeroTest.") + std::wstring(test_tag) + L".v1.";
    base += sid;
    base += L'.';
    base += std::to_wstring(route);  // decimal 1-8, no padding
    return RouteNames{base + L".Writer", base + L".Reader", base + L".Audio"};
}

bool parse_route_letter(std::string_view s, std::uint32_t& route) noexcept {
    if (s.size() != 1) return false;
    const char c = s[0];
    if (c >= 'A' && c <= 'H') { route = static_cast<std::uint32_t>(c - 'A' + 1); return true; }
    if (c >= 'a' && c <= 'h') { route = static_cast<std::uint32_t>(c - 'a' + 1); return true; }
    if (c >= '1' && c <= '8') { route = static_cast<std::uint32_t>(c - '0'); return true; }
    return false;
}

// ---- security ---------------------------------------------------------------------------
SecurityAttributes::~SecurityAttributes() {
    if (sd_) ::LocalFree(sd_);
}

Status SecurityAttributes::init_from_sddl(std::wstring_view sddl, DWORD& error) noexcept {
    error = 0;
    if (sd_) { ::LocalFree(sd_); sd_ = nullptr; }
    std::wstring text(sddl);
    if (!::ConvertStringSecurityDescriptorToSecurityDescriptorW(text.c_str(), SDDL_REVISION_1, &sd_, nullptr)) {
        error = ::GetLastError();
        sd_ = nullptr;
        return Status::os_error;
    }
    sa_.nLength = sizeof(sa_);
    sa_.lpSecurityDescriptor = sd_;
    sa_.bInheritHandle = FALSE;
    return Status::ok;
}

Status SecurityAttributes::init_for_sid(std::wstring_view sid, DWORD& error) noexcept {
    if (sid.empty() || sid.find_first_of(L"();:") != std::wstring_view::npos) {
        error = ERROR_INVALID_SID;
        return Status::os_error;  // fail closed: never build a descriptor from unvalidated text
    }
    std::wstring sddl = L"D:P(A;;GA;;;";
    sddl += sid;
    sddl += L")";
    return init_from_sddl(sddl, error);
}

// ---- lease ------------------------------------------------------------------------------
Lease::Lease(Lease&& o) noexcept
    : h_(std::move(o.h_)), owner_thread_(o.owner_thread_), owned_(o.owned_), abandoned_(o.abandoned_) {
    o.owned_ = false;
}
Lease& Lease::operator=(Lease&& o) noexcept {
    release();
    h_ = std::move(o.h_);
    owner_thread_ = o.owner_thread_;
    owned_ = o.owned_;
    abandoned_ = o.abandoned_;
    o.owned_ = false;
    return *this;
}

Status Lease::acquire(const std::wstring& name, SECURITY_ATTRIBUTES* sa, DWORD& error) noexcept {
    error = 0;
    if (owned_) return Status::ok;  // never re-acquire an owned (recursive) Windows mutex
    if (!h_) {
        HANDLE m = ::CreateMutexW(sa, FALSE, name.c_str());
        if (!m) {
            error = ::GetLastError();
            return from_error(error);
        }
        h_.reset(m);
    }
    const DWORD w = ::WaitForSingleObject(h_.get(), 0);
    switch (w) {
        case WAIT_OBJECT_0:
            owned_ = true;
            abandoned_ = false;
            break;
        case WAIT_ABANDONED:
            owned_ = true;  // previous owner died: acquired, caller revalidates everything
            abandoned_ = true;
            break;
        case WAIT_TIMEOUT: return Status::busy;
        default:
            error = ::GetLastError();
            return Status::os_error;
    }
    owner_thread_ = ::GetCurrentThreadId();
    return Status::ok;
}

bool Lease::release() noexcept {
    if (!owned_) {
        h_.reset();
        return true;
    }
    if (::GetCurrentThreadId() != owner_thread_) return false;  // ownership is per thread
    ::ReleaseMutex(h_.get());
    owned_ = false;
    h_.reset();
    return true;
}

bool random_u64(std::uint64_t& out) noexcept {
    do {
        if (!BCRYPT_SUCCESS(::BCryptGenRandom(nullptr, reinterpret_cast<PUCHAR>(&out), sizeof out,
                                              BCRYPT_USE_SYSTEM_PREFERRED_RNG))) {
            return false;
        }
    } while (out == 0);
    return true;
}

// ---- waiter -----------------------------------------------------------------------------
HANDLE create_wait_timer() noexcept {
    if (HANDLE t = ::CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS)) {
        return t;
    }
    // Older Windows rejects the high-resolution flag: a coarser timer still works (capture is
    // never silently disabled for want of it).
    return ::CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_ALL_ACCESS);
}

Waiter::Waiter() noexcept {
    timer_.reset(create_wait_timer());
    stop_.reset(::CreateEventW(nullptr, TRUE, FALSE, nullptr));
}

bool Waiter::wait_ns(std::uint64_t ns) noexcept {
    if (stop_requested()) return false;
    if (ns == 0) return true;
    LARGE_INTEGER due;
    const std::uint64_t hundreds = (ns + 99) / 100;  // ceiling division to 100 ns units
    due.QuadPart = -static_cast<LONGLONG>(hundreds > 0x7FFFFFFFFFFFull ? 0x7FFFFFFFFFFFull : hundreds);
    if (!::SetWaitableTimer(timer_.get(), &due, 0, nullptr, nullptr, FALSE)) {
        // Never spin: wait on the stop event with a millisecond timeout rounded up.
        const std::uint64_t ms = (ns + 999'999) / 1'000'000;
        return ::WaitForSingleObject(stop_.get(), ms > 0xFFFFFFFEull ? 0xFFFFFFFEu : static_cast<DWORD>(ms)) != WAIT_OBJECT_0;
    }
    HANDLE hs[2] = {stop_.get(), timer_.get()};
    const DWORD w = ::WaitForMultipleObjects(2, hs, FALSE, INFINITE);
    return w != WAIT_OBJECT_0;
}

// ---- writer -----------------------------------------------------------------------------
Status WriterEndpoint::init(DWORD& error) noexcept {
    if (!wire::route_valid_for_ipc(cfg_.route)) {
        error = ERROR_INVALID_PARAMETER;
        return Status::os_error;
    }
    Status s = logon_sid_string(sid_, error);
    if (s != Status::ok) return s;
    names_ = make_route_names(sid_, cfg_.route, cfg_.test_tag);
    return sa_.init_for_sid(sid_, error);
}

Status WriterEndpoint::claim_lease(DWORD& error) noexcept { return lease_.acquire(names_.writer, sa_.get(), error); }

Status WriterEndpoint::create_generation(std::uint32_t rate_hz, std::uint64_t run_word, DWORD& error) noexcept {
    error = 0;
    if (!lease_.held() || view_.valid()) {
        error = ERROR_INVALID_STATE;
        return Status::os_error;
    }
    HANDLE h = ::CreateFileMappingW(INVALID_HANDLE_VALUE, sa_.get(), PAGE_READWRITE, 0,
                                    static_cast<DWORD>(wire::kMapBytes), names_.audio.c_str());
    const DWORD last = ::GetLastError();  // inspect immediately
    if (!h) {
        error = last;
        return from_error(last);
    }
    if (last == ERROR_ALREADY_EXISTS) {
        ::CloseHandle(h);  // never map or modify an existing (possibly dead writer's) object
        return Status::stale_name;
    }
    UniqueHandle mapping(h);
    void* p = ::MapViewOfFile(mapping.get(), FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, wire::kMapBytes);
    if (!p) {
        error = ::GetLastError();
        return Status::os_error;
    }
    MappedView view(p, wire::kMapBytes);
    if (!wire::mutable_words_aligned(static_cast<std::byte*>(p))) {
        error = ERROR_INVALID_DATA;
        return Status::os_error;
    }
    wire::HeaderMetadata md{};
    md.rate_hz = rate_hz;
    md.route = cfg_.route;
    md.pid = ::GetCurrentProcessId();
    md.qpc_freq = qpc_frequency();
    do {
        if (!BCRYPT_SUCCESS(::BCryptGenRandom(nullptr, reinterpret_cast<PUCHAR>(md.generation.data()),
                                              static_cast<ULONG>(md.generation.size()),
                                              BCRYPT_USE_SYSTEM_PREFERRED_RNG))) {
            error = ERROR_INTERNAL_ERROR;
            return Status::os_error;
        }
    } while (std::all_of(md.generation.begin(), md.generation.end(), [](std::byte b) { return b == std::byte{0}; }));
    // Fresh pagefile-backed bytes are zero: lifecycle stays 0 (initializing) until the end.
    if (!wire::encode_header(view.bytes(), md)) {
        error = ERROR_INVALID_PARAMETER;
        return Status::os_error;
    }
    std::byte* base = view.bytes().data();
    InterlockedWords::store(base + wire::off::run, run_word);
    InterlockedWords::store(base + wire::off::heartbeat, qpc_now());
    InterlockedWords::store(base + wire::off::lifecycle, static_cast<std::uint64_t>(wire::Lifecycle::ready));  // last
    mapping_ = std::move(mapping);
    view_ = std::move(view);
    md_ = md;
    return Status::ok;
}

void WriterEndpoint::heartbeat(std::uint64_t now) noexcept {
    if (view_.valid()) InterlockedWords::store(view_.bytes().data() + wire::off::heartbeat, now);
}
void WriterEndpoint::set_run(std::uint64_t run_word) noexcept {
    if (view_.valid()) InterlockedWords::store(view_.bytes().data() + wire::off::run, run_word);
}
void WriterEndpoint::set_transport(std::uint64_t word, std::uint64_t qpc) noexcept {
    if (!view_.valid()) return;
    InterlockedWords::store(view_.bytes().data() + wire::off::transport_qpc, qpc);
    InterlockedWords::store(view_.bytes().data() + wire::off::transport, word);
}
void WriterEndpoint::retire() noexcept {
    if (view_.valid()) {
        InterlockedWords::store(view_.bytes().data() + wire::off::lifecycle,
                                static_cast<std::uint64_t>(wire::Lifecycle::closing));
    }
    view_.reset();
    mapping_.reset();
}

// ---- reader -----------------------------------------------------------------------------
Status ReaderEndpoint::init(DWORD& error) noexcept {
    if (!wire::route_valid_for_ipc(cfg_.route)) {
        error = ERROR_INVALID_PARAMETER;
        return Status::os_error;
    }
    Status s = logon_sid_string(sid_, error);
    if (s != Status::ok) return s;
    names_ = make_route_names(sid_, cfg_.route, cfg_.test_tag);
    return sa_.init_for_sid(sid_, error);
}

Status ReaderEndpoint::claim_lease(DWORD& error) noexcept { return lease_.acquire(names_.reader, sa_.get(), error); }

namespace {
// Maps exactly kMapBytes and verifies the committed region really covers it.
Status map_exact(HANDLE mapping, MappedView& out, DWORD& error) noexcept {
    void* p = ::MapViewOfFile(mapping, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, wire::kMapBytes);
    if (!p) {
        error = ::GetLastError();
        // A view larger than the section fails here: treat as a short mapping.
        return (error == ERROR_ACCESS_DENIED || error == ERROR_INVALID_PARAMETER || error == ERROR_NOT_ENOUGH_MEMORY)
                   ? Status::too_small : from_error(error);
    }
    MappedView view(p, wire::kMapBytes);
    MEMORY_BASIC_INFORMATION mbi{};
    if (::VirtualQuery(p, &mbi, sizeof mbi) != sizeof mbi || mbi.RegionSize < wire::kMapBytes) {
        error = ERROR_INVALID_DATA;
        return Status::too_small;
    }
    if (!wire::mutable_words_aligned(static_cast<std::byte*>(p))) {
        error = ERROR_INVALID_DATA;
        return Status::os_error;
    }
    out = std::move(view);
    return Status::ok;
}
}  // namespace

Status ReaderEndpoint::open_view(std::uint64_t local_qpc_freq, DWORD& error) noexcept {
    error = 0;
    close_view();
    if (!lease_.held()) {
        error = ERROR_INVALID_STATE;
        return Status::os_error;
    }
    HANDLE h = ::OpenFileMappingW(FILE_MAP_READ | FILE_MAP_WRITE, FALSE, names_.audio.c_str());
    if (!h) {
        error = ::GetLastError();
        return from_error(error);
    }
    UniqueHandle mapping(h);
    MappedView view;
    if (Status s = map_exact(mapping.get(), view, error); s != Status::ok) return s;
    std::byte* base = view.bytes().data();
    const std::uint64_t lc = InterlockedWords::load(base + wire::off::lifecycle);
    if (lc == static_cast<std::uint64_t>(wire::Lifecycle::initializing)) return Status::initializing;
    if (lc == static_cast<std::uint64_t>(wire::Lifecycle::closing)) return Status::closing;
    if (lc != static_cast<std::uint64_t>(wire::Lifecycle::ready)) return Status::incompatible;
    // Immutable fields are final once ready was observed; copy them privately.
    std::vector<std::byte> copy(view.bytes().begin(), view.bytes().begin() + wire::kHeaderBytes);
    copy.resize(wire::kMapBytes);  // decode_header requires the full extent; records unused
    wire::HeaderMetadata md{};
    if (wire::decode_header(copy, cfg_.route, local_qpc_freq, md) != wire::HeaderStatus::ok) {
        return Status::incompatible;
    }
    if (InterlockedWords::load(base + wire::off::lifecycle) != static_cast<std::uint64_t>(wire::Lifecycle::ready)) {
        return Status::closing;
    }
    if (!wire::run_word_valid(InterlockedWords::load(base + wire::off::run))) return Status::incompatible;
    // "Accept only a ready, fresh, compatible mapping" (docs/03): a dead or hung writer's view
    // stays ready; without this check the reader would attach/detach in a tight loop.
    const std::uint64_t hb = InterlockedWords::load(base + wire::off::heartbeat);
    if (rx::check_heartbeat(hb, qpc_now(), local_qpc_freq) != rx::Liveness::alive) return Status::stale;
    mapping_ = std::move(mapping);
    view_ = std::move(view);
    md_ = md;
    return Status::ok;
}

// ---- observer ----------------------------------------------------------------------------
RouteSnapshot observe_route(const std::wstring& sid, std::uint32_t route, std::wstring_view test_tag,
                            std::uint64_t local_qpc_freq) noexcept {
    RouteSnapshot s;
    s.route = route;
    const RouteNames n = make_route_names(sid, route, test_tag);
    if (HANDLE m = ::OpenMutexW(SYNCHRONIZE, FALSE, n.writer.c_str())) { s.writer_lease_object = true; ::CloseHandle(m); }
    if (HANDLE m = ::OpenMutexW(SYNCHRONIZE, FALSE, n.reader.c_str())) { s.reader_lease_object = true; ::CloseHandle(m); }
    HANDLE h = ::OpenFileMappingW(FILE_MAP_READ | FILE_MAP_WRITE, FALSE, n.audio.c_str());
    if (!h) {
        s.open = from_error(::GetLastError());
        return s;
    }
    UniqueHandle mapping(h);
    MappedView view;
    DWORD err = 0;
    s.open = map_exact(mapping.get(), view, err);
    if (s.open != Status::ok) return s;
    std::byte* base = view.bytes().data();
    s.lifecycle = InterlockedWords::load(base + wire::off::lifecycle);
    if (s.lifecycle == static_cast<std::uint64_t>(wire::Lifecycle::ready) ||
        s.lifecycle == static_cast<std::uint64_t>(wire::Lifecycle::closing)) {
        std::vector<std::byte> copy(view.bytes().begin(), view.bytes().begin() + wire::kHeaderBytes);
        copy.resize(wire::kMapBytes);
        s.header = wire::decode_header(copy, route, local_qpc_freq, s.md);
    }
    s.run = InterlockedWords::load(base + wire::off::run);
    s.heartbeat = InterlockedWords::load(base + wire::off::heartbeat);
    s.rt_drops = InterlockedWords::load(base + wire::off::rt_drops);
    s.ipc_drops = InterlockedWords::load(base + wire::off::ipc_drops);
    s.stale_drops = InterlockedWords::load(base + wire::off::stale_drops);
    s.transient = true;
    for (int attempt = 0; attempt < 8; ++attempt) {  // sample R, W, R; bounded retries
        const std::uint64_t r1 = InterlockedWords::load(base + wire::off::read_cursor);
        const std::uint64_t w = InterlockedWords::load(base + wire::off::write_cursor);
        const std::uint64_t r2 = InterlockedWords::load(base + wire::off::read_cursor);
        if (r1 == r2 && r1 <= w && w - r1 <= wire::kCapacity) {
            s.r = r1;
            s.w = w;
            s.transient = false;
            break;
        }
    }
    s.now = qpc_now();
    return s;
}

}  // namespace sb::win
