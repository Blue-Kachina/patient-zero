// SPDX-License-Identifier: MIT
// docs/09 T13: fake-clock model, all 60 combinations (44.1/48/96 kHz x 64/128/256/512-frame blocks x
// -250/-100/0/+100/+250 ppm) and a fixed-rate negative control, repeated with the actual converter.
//  - linear reference converter, 180 s per case (the reference "ideal model" duration)
//  - libsamplerate 0.2.2 sinc-medium, 120 s per case (the reference native duration)
// Pass: no normal underflow or over-100 ms backlog; last-30-s mean correction within 20 ppm of the
// injected drift; negative control (feedback off, 48 kHz/128/-250 ppm, 360 s) starves.
// Set SB_M5_OUT to a directory to write per-case JSON lines and a time series (one sample/second).
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "clock_sim.hpp"
#include "sb/src_converter.hpp"
#include "sbtest.hpp"

namespace {

std::vector<sbsim::Config> all_cases(std::uint32_t seconds) {
    std::vector<sbsim::Config> v;
    for (std::uint32_t fs : {44100u, 48000u, 96000u}) {
        for (std::uint32_t b : {64u, 128u, 256u, 512u}) {
            for (double d : {-250.0, -100.0, 0.0, 100.0, 250.0}) {
                sbsim::Config c;
                c.fs = fs;
                c.block = b;
                c.ppm = d;
                c.seconds = seconds;
                c.series_every = 100;
                v.push_back(c);
            }
        }
    }
    return v;
}

template <typename MakeConv>
std::vector<sbsim::Result> run_parallel(const std::vector<sbsim::Config>& cases, MakeConv make) {
    std::vector<sbsim::Result> out(cases.size());
    std::atomic<std::size_t> next{0};
    const unsigned n = std::max(1u, std::min(16u, std::thread::hardware_concurrency()));
    std::vector<std::thread> pool;
    for (unsigned t = 0; t < n; ++t) {
        pool.emplace_back([&] {
            for (std::size_t i = next++; i < cases.size(); i = next++) {
                auto conv = make();
                out[i] = sbsim::run(cases[i], conv.get());
            }
        });
    }
    for (auto& th : pool) th.join();
    return out;
}

std::string env(const char* name) {
#ifdef _MSC_VER
    char* v = nullptr;
    std::size_t n = 0;
    std::string out;
    if (_dupenv_s(&v, &n, name) == 0 && v) out = v;
    std::free(v);
    return out;
#else
    const char* v = std::getenv(name);
    return v ? v : "";
#endif
}

void write_out(const char* file, const std::vector<sbsim::Result>& rs, const char* engine) {
    const std::string dir = env("SB_M5_OUT");
    if (dir.empty()) return;
    std::ofstream f(std::string(dir) + "/" + file, std::ios::trunc);
    std::ofstream ts(std::string(dir) + "/series-" + file, std::ios::trunc);
    for (const auto& r : rs) {
        f << sbsim::to_json(r, engine) << '\n';
        for (const auto& s : r.series) {
            char b[200];
            std::snprintf(b, sizeof b, "{\"hz\":%u,\"block\":%u,\"ppm\":%.0f,\"t\":%.2f,\"depth\":%u,\"u\":%.3f,\"e\":%.2f}",
                          r.cfg.fs, r.cfg.block, r.cfg.ppm, static_cast<double>(s.tick) / 100.0, s.depth, s.u, s.e);
            ts << b << '\n';
        }
    }
}

void check_cases(const std::vector<sbsim::Result>& rs, const char* engine) {
    double worst = 0;
    std::uint32_t lo = 0xFFFFFFFFu, hi = 0;
    int pass = 0;
    for (const auto& r : rs) {
        const double err = std::fabs(r.mean_last30_ppm - r.cfg.ppm);
        const bool ok = r.reached_streaming && r.faults == 0 && !r.any_nonfinite && err < 20.0 && r.depth_min >= 480 &&
                        r.depth_max <= 4800;
        if (!ok) std::printf("  FAIL %s\n", sbsim::to_json(r, engine).c_str());
        SB_CHECK(ok);
        pass += ok ? 1 : 0;
        worst = std::max(worst, err);
        lo = std::min(lo, r.depth_min);
        hi = std::max(hi, r.depth_max);
    }
    std::printf("  %s: %d/%zu passed, pre-pop depth %u..%u, worst |mean_last30 - injected| = %.2f ppm\n", engine, pass,
                rs.size(), lo, hi, worst);
}

}  // namespace

SB_TEST(t13_linear_reference_60_cases_180s) {
    const auto rs = run_parallel(all_cases(180), [] { return std::make_unique<sb::rx::LinearConverter>(); });
    check_cases(rs, "linear-reference");
    write_out("t13-linear.jsonl", rs, "linear-reference");
}

SB_TEST(t13_libsamplerate_60_cases_120s) {
    std::printf("  libsamplerate %s\n", sb::rx::SrcConverter::library_version());
    const auto rs = run_parallel(all_cases(120), [] {
        auto c = std::make_unique<sb::rx::SrcConverter>();
        if (!c->ok()) std::abort();
        return c;
    });
    check_cases(rs, "libsamplerate-0.2.2-sinc-medium");
    write_out("t13-libsamplerate.jsonl", rs, "libsamplerate-0.2.2-sinc-medium");
}

SB_TEST(t13_negative_control_feedback_off_starves) {
    sbsim::Config c;
    c.fs = 48000;
    c.block = 128;
    c.ppm = -250;
    c.seconds = 360;
    c.feedback = false;
    sb::rx::LinearConverter lin;
    sb::rx::SrcConverter src;
    SB_REQUIRE(src.ok());
    for (sb::rx::Converter* conv : {static_cast<sb::rx::Converter*>(&lin), static_cast<sb::rx::Converter*>(&src)}) {
        const auto r = sbsim::run(c, conv);
        std::printf("  negative control %s: %s\n", conv->name(), sbsim::to_json(r, conv->name()).c_str());
        SB_CHECK(r.reached_streaming);
        SB_CHECK(r.stats.starvations + r.stats.suspected_starvations >= 1);  // expected to run dry
        SB_CHECK_EQ(r.u_max, 0.0);
        SB_CHECK(r.depth_min < 480 + 480);
    }
}
