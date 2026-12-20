// SPDX-License-Identifier: MIT
// Core headers expose no host or OS types (CLAUDE.md: core builds without SDKs).
#include "sb/bytes.hpp"
#include "sb/clock.hpp"
#include "sb/passthrough.hpp"
#include "sb/protocol.hpp"
#include "sb/spsc_queue.hpp"
#include "sb/state.hpp"
#include "sb/wire_ring.hpp"
#include "sbtest.hpp"

#if defined(_WINDOWS_) || defined(_WINDEF_) || defined(_INC_WINDOWS)
#error "sb-core headers must not include Windows headers"
#endif
#if defined(__pluginterfaces_vst_ivstaudioprocessor__) || defined(SMTG_OS_WINDOWS) || defined(LIBOBS_API_MAJOR_VER)
#error "sb-core headers must not include host SDK headers"
#endif

SB_TEST(core_headers_are_host_free) {
    // Compile-time checks above; runtime check that the build is x64 with lock-free 64-bit atomics.
    static_assert(sizeof(void*) == 8, "x64 required");
    static_assert(std::atomic<std::uint64_t>::is_always_lock_free);
    static_assert(sizeof(float) == 4);
    SB_CHECK(std::atomic<std::uint64_t>{}.is_lock_free());
}
