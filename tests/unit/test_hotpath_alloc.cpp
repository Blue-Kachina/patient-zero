// SPDX-License-Identifier: MIT
// T04: no allocator call on the warmed-up hot path. Replaces global operator new/delete
// in this executable and counts calls made by the instrumented thread inside a window.
#include <atomic>
#include <cstdlib>
#include <new>
#if defined(_MSC_VER)
#include <malloc.h>
#define SB_ALIGNED_ALLOC(n, a) _aligned_malloc((n), (a))
#define SB_ALIGNED_FREE(p) _aligned_free(p)
#else
#define SB_ALIGNED_ALLOC(n, a) std::aligned_alloc((a), (((n) + (a) - 1) / (a)) * (a))
#define SB_ALIGNED_FREE(p) std::free(p)
#endif
#include <thread>
#include <vector>

#include "sb/passthrough.hpp"
#include "sb/protocol.hpp"
#include "sb/sender.hpp"
#include "sb/spsc_queue.hpp"
#include "sb/state.hpp"
#include "sb/wire_ring.hpp"
#include "files.hpp"
#include "sbtest.hpp"

namespace {
thread_local bool t_counting = false;
std::atomic<std::uint64_t> g_allocs{0};
std::atomic<std::uint64_t> g_frees{0};

struct CountWindow {
    CountWindow() {
        g_allocs = 0;
        g_frees = 0;
        t_counting = true;
    }
    ~CountWindow() { t_counting = false; }
};
}  // namespace

void* operator new(std::size_t n) {
    if (t_counting) g_allocs.fetch_add(1, std::memory_order_relaxed);
    if (void* p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void* operator new[](std::size_t n) { return ::operator new(n); }
void* operator new(std::size_t n, std::align_val_t a) {
    if (t_counting) g_allocs.fetch_add(1, std::memory_order_relaxed);
    if (void* p = SB_ALIGNED_ALLOC(n ? n : 1, static_cast<std::size_t>(a))) return p;
    throw std::bad_alloc();
}
void* operator new[](std::size_t n, std::align_val_t a) { return ::operator new(n, a); }
void operator delete(void* p) noexcept {
    if (t_counting && p) g_frees.fetch_add(1, std::memory_order_relaxed);
    std::free(p);
}
void operator delete[](void* p) noexcept { ::operator delete(p); }
void operator delete(void* p, std::size_t) noexcept { ::operator delete(p); }
void operator delete[](void* p, std::size_t) noexcept { ::operator delete(p); }
void operator delete(void* p, std::align_val_t) noexcept {
    if (t_counting && p) g_frees.fetch_add(1, std::memory_order_relaxed);
    SB_ALIGNED_FREE(p);
}
void operator delete[](void* p, std::align_val_t a) noexcept { ::operator delete(p, a); }
void operator delete(void* p, std::size_t, std::align_val_t a) noexcept { ::operator delete(p, a); }
void operator delete[](void* p, std::size_t, std::align_val_t a) noexcept { ::operator delete(p, a); }

using namespace sb;

SB_TEST(instrumentation_detects_allocation) {
    // Positive control: the counter must see a deliberate allocation.
    {
        CountWindow w;
        auto* p = new int(3);
        delete p;
    }
    SB_CHECK_EQ(g_allocs.load(), 1ull);
    SB_CHECK_EQ(g_frees.load(), 1ull);
}

SB_TEST(warmed_hot_path_makes_no_allocations) {
    // Setup (non-RT): allocate and pre-touch everything.
    SpscRecordQueue q(256);
    CaptureFrontEnd cap(q, 8192);
    std::vector<float> fl(8192, 0.1f), fr(8192, -0.1f), ofl(8192), ofr(8192);
    std::vector<double> dl(8192, 0.2), dr(8192, -0.2), odl(8192), odr(8192);
    float* fin[2] = {fl.data(), fr.data()};
    float* fout[2] = {ofl.data(), ofr.data()};
    double* din[2] = {dl.data(), dr.data()};
    double* dout[2] = {odl.data(), odr.data()};
    std::atomic<std::uint64_t> config{ConfigWord::pack(1, false, 1)};
    std::atomic<std::uint64_t> desired{0};
    std::atomic<bool> processing{false};

    // Consumer thread drains concurrently (it is not instrumented; only the callback thread is).
    std::atomic<bool> stop{false};
    std::thread consumer([&] {
        while (!stop.load(std::memory_order_acquire)) {
            const auto n = q.available();
            if (n) q.release(n);
            else std::this_thread::yield();
        }
    });

    auto callback = [&](std::uint64_t i, std::int32_t n, bool dbl) {
        const std::uint64_t cfg = config.load(std::memory_order_acquire);
        const std::uint64_t token = PublicationToken::pack(ConfigWord::route(cfg), 0, 1 + i / 1000);
        desired.store(token, std::memory_order_release);
        if (dbl) {
            BusView<const double> in{din, 2, 0, true};
            BusView<double> out{dout, 2, 0, true};
            (void)pass_through(in, out, n);
            (void)cap.capture(in, n, {token, ConfigWord::revision(cfg), i});
        } else {
            BusView<const float> in{fin, 2, 0, true};
            BusView<float> out{fout, 2, 0, true};
            (void)pass_through(in, out, n);
            (void)cap.capture(in, n, {token, ConfigWord::revision(cfg), i});
        }
    };
    auto set_processing = [&](bool on) {
        // Model of setProcessing: small state change and token invalidation only.
        processing.store(on, std::memory_order_release);
        std::uint64_t cur = config.load(std::memory_order_acquire);
        (void)config.compare_exchange_strong(cur, ConfigWord::pack(ConfigWord::route(cur), ConfigWord::bypass(cur),
                                                                   ConfigWord::revision(cur) + 1));
    };

    // Warm up outside the window.
    for (std::uint64_t i = 0; i < 2000; ++i) callback(i, 128, i & 1);

    static const std::int32_t sizes[] = {0, 1, 64, 128, 256, 512, 513, 1024, 4096, 8192};
    {
        CountWindow w;
        for (std::uint64_t i = 0; i < 200000; ++i) {
            if (i % 5000 == 0) set_processing((i / 5000) % 2 == 0);
            callback(i, sizes[i % std::size(sizes)], (i / 3) & 1);
        }
        set_processing(true);
        set_processing(false);
        // State encode/decode and wire encode are also allocation-free.
        auto st = encode_state({3, true});
        PersistedSettings s{};
        (void)decode_state(st, s);
    }
    stop.store(true, std::memory_order_release);
    consumer.join();
    std::printf("  allocations_in_window=%llu frees_in_window=%llu captured=%llu dropped_full=%llu\n",
                static_cast<unsigned long long>(g_allocs.load()), static_cast<unsigned long long>(g_frees.load()),
                static_cast<unsigned long long>(cap.frames_captured()),
                static_cast<unsigned long long>(cap.frames_dropped_full()));
    SB_CHECK_EQ(g_allocs.load(), 0ull);
    SB_CHECK_EQ(g_frees.load(), 0ull);
    SB_CHECK(cap.frames_captured() > 0);
}

SB_TEST(wire_publish_and_consume_make_no_allocations) {
    sbtest::AlignedBytes map(wire::kMapBytes);
    wire::HeaderMetadata md{48000, 1, 42, {}, 10'000'000};
    md.generation[0] = std::byte{1};
    SB_REQUIRE(wire::encode_header(map.span(), md));
    wire::WireWriter<wire::AtomicRefWords> writer(map.span());
    wire::WireReader<wire::AtomicRefWords> reader(map.span());
    SB_REQUIRE(reader.attach_at_head());
    std::vector<float> payload(1024, 0.5f);
    std::array<std::byte, wire::kRecordStride> scratch{};
    {
        CountWindow w;
        std::uint64_t seq = 0, first = 0;
        for (int i = 0; i < 100000; ++i) {
            wire::RecordHeader h{0, 7, first, 1, 512, 0};
            (void)writer.publish(h, payload);
            first += 512;
            if (i % 3) {
                (void)reader.consume_one(scratch, seq);
                wire::RecordHeader out;
                (void)wire::decode_record(scratch, seq, 7, out);
            }
        }
    }
    SB_CHECK_EQ(g_allocs.load(), 0ull);
}

namespace {
std::uint64_t g_fake_qpc = 0;
std::uint64_t fake_qpc() noexcept { return ++g_fake_qpc; }
struct FixedPoints {
    double v[80];
    std::int32_t n;
    static bool get(const void* c, std::int32_t i, double& x) noexcept {
        auto* p = static_cast<const FixedPoints*>(c);
        if (i < 0 || i >= p->n) return false;
        x = p->v[i];
        return true;
    }
};
}  // namespace

SB_TEST(sender_callback_process_makes_no_allocations) {
    send::SenderShared shared;
    SpscRecordQueue q(256);
    send::SenderCallback cb(shared, q, 8192, &fake_qpc);
    cb.setup(48000.0);
    cb.set_processing(true);
    std::vector<float> fl(8192, 0.25f), fr(8192, -0.25f), ofl(8192), ofr(8192);
    std::vector<double> dl(8192, 0.5), dr(8192, -0.5), odl(8192), odr(8192);
    float* fin[2] = {fl.data(), fr.data()};
    float* fout[2] = {ofl.data(), ofr.data()};
    double* din[2] = {dl.data(), dr.data()};
    double* dout[2] = {odl.data(), odr.data()};
    FixedPoints route{{}, 1}, bypass{{}, 0}, many{{}, 80};
    route.v[0] = route_to_normalized(1);
    for (int i = 0; i < 80; ++i) many.v[i] = (i & 1) ? 1.0 : 0.0;
    std::atomic<bool> stop{false};
    std::thread consumer([&] {
        while (!stop.load(std::memory_order_acquire)) {
            const auto n = q.available();
            if (n) q.release(n);
            else std::this_thread::yield();
        }
    });
    static const std::int32_t sizes[] = {0, 1, 64, 128, 512, 513, 4096, 8192};
    const send::HostMode modes[] = {send::HostMode::realtime, send::HostMode::realtime, send::HostMode::prefetch,
                                    send::HostMode::offline};
    auto run = [&](std::uint64_t i) {
        send::BlockParams bp;
        if (i % 97 == 0) bp.route = {&route, route.n, &FixedPoints::get};
        if (i % 101 == 0) bp.bypass = {&many, many.n, &FixedPoints::get};  // overflow + toggles
        const std::int32_t n = sizes[i % std::size(sizes)];
        const send::HostMode m = modes[(i / 50) % std::size(modes)];
        // M8: the host transport toggles play/stop/no-context under the same audit.
        const send::TransportIn tr{(i % 13) != 0, ((i / 11) & 1) != 0};
        if ((i / 7) & 1) {
            send::BlockIO<double> io{n, {din, 2, 0, true}, {dout, 2, 0, true}, true};
            (void)cb.process(io, bp, m, tr);
        } else {
            send::BlockIO<float> io{n, {fin, 2, 0, true}, {fout, 2, 0, true}, true};
            (void)cb.process(io, bp, m, tr);
        }
        if (i % 1000 == 999) shared.restore(static_cast<std::uint8_t>(1 + i % 8), false);
    };
    for (std::uint64_t i = 0; i < 2000; ++i) run(i);
    {
        CountWindow w;
        for (std::uint64_t i = 0; i < 100000; ++i) {
            if (i % 4000 == 0) cb.set_processing((i / 4000) % 2 == 0);
            run(i);
        }
        cb.set_processing(true);
    }
    stop.store(true, std::memory_order_release);
    consumer.join();
    std::printf("  sender: allocations_in_window=%llu captured=%llu suppressed=%llu overflows=%llu\n",
                static_cast<unsigned long long>(g_allocs.load()),
                static_cast<unsigned long long>(cb.capture().frames_captured()),
                static_cast<unsigned long long>(shared.suppressed_blocks.load()),
                static_cast<unsigned long long>(shared.queue_overflows.load()));
    SB_CHECK_EQ(g_allocs.load(), 0ull);
    SB_CHECK_EQ(g_frees.load(), 0ull);
    SB_CHECK(cb.capture().frames_captured() > 0);
    SB_CHECK(shared.suppressed_blocks.load() > 0);
    SB_CHECK(wire::transport_count_of(shared.transport_state.load()) > 100);  // transport exercised
}
