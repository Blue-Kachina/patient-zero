// SPDX-License-Identifier: MIT
// docs/09 T15 (fidelity at 44.1/48/96 kHz) and T16 (short events after suspension) through the float
// receiver harness: the real Playout + libsamplerate 0.2.2 sinc-medium, nominal ratio (feedback off)
// unless stated. No blanket bit-transparency claim: the converted path is measured, not compared
// bit-for-bit (docs/08 M5 exit).
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <vector>

#include "sb/playout.hpp"
#include "sb/src_converter.hpp"
#include "sbtest.hpp"

using namespace sb::rx;

namespace {

constexpr double kPi = 3.141592653589793;

using Gen = std::function<void(std::uint64_t frame, float& l, float& r)>;

struct Capture {
    std::vector<float> l, r;
};

// Feeds `seconds` of input at fs in per-tick batches (exact fs/100 frames) and collects output.
Capture run_signal(std::uint32_t fs, const Gen& gen, double seconds, bool feedback = false) {
    SrcConverter conv;
    Playout p;
    if (!conv.ok() || !p.configure(&conv, fs)) return {};
    p.set_feedback(feedback);
    Capture cap;
    std::vector<float> in, l(kQuantum), r(kQuantum);
    const std::uint32_t per_tick = fs / 100;
    const auto ticks = static_cast<std::uint64_t>(seconds * 100);
    std::uint64_t frame = 0;
    for (std::uint64_t t = 1; t <= ticks; ++t) {
        in.resize(std::size_t{per_tick} * 2);
        for (std::uint32_t i = 0; i < per_tick; ++i) gen(frame + i, in[std::size_t{i} * 2], in[std::size_t{i} * 2 + 1]);
        frame += per_tick;
        (void)p.push(in.data(), per_tick, t * kTickNs);
        const std::uint32_t got = p.render(l.data(), r.data(), true, t * kTickNs);
        if (p.stats().audio_blocks > 0) {
            cap.l.insert(cap.l.end(), l.begin(), l.begin() + got);
            cap.r.insert(cap.r.end(), r.begin(), r.begin() + got);
        }
    }
    return cap;
}

// Hann-windowed single-frequency amplitude over [from, from+n) at the 48 kHz output rate.
double amplitude(const std::vector<float>& x, std::size_t from, std::size_t n, double hz) {
    double re = 0, im = 0, wsum = 0;
    for (std::size_t i = 0; i < n; ++i) {
        const double w = 0.5 - 0.5 * std::cos(2 * kPi * static_cast<double>(i) / static_cast<double>(n - 1));
        const double ph = 2 * kPi * hz * static_cast<double>(from + i) / 48000.0;
        re += w * x[from + i] * std::cos(ph);
        im += w * x[from + i] * std::sin(ph);
        wsum += w;
    }
    return 2.0 * std::sqrt(re * re + im * im) / wsum;
}

double rms(const std::vector<float>& x, std::size_t from, std::size_t n) {
    double s = 0;
    for (std::size_t i = 0; i < n; ++i) s += double{x[from + i]} * x[from + i];
    return std::sqrt(s / static_cast<double>(n));
}

double db(double ratio) { return 20.0 * std::log10(std::max(ratio, 1e-30)); }

}  // namespace

SB_TEST(t15_stepped_sweep_gain_and_opposite_channel_leakage) {
    const double freqs[] = {50, 100, 200, 500, 997, 2000, 5000, 8000, 10000, 12000, 15000};
    double worst_gain = 0, worst_leak = -400;
    for (std::uint32_t fs : {44100u, 48000u, 96000u}) {
        for (int ch = 0; ch < 2; ++ch) {
            for (double f : freqs) {
                const float a = 0.5f;
                const auto cap = run_signal(fs, [&](std::uint64_t n, float& l, float& r) {
                    const auto v = a * static_cast<float>(std::sin(2 * kPi * f * static_cast<double>(n) / fs));
                    l = ch == 0 ? v : 0.0f;
                    r = ch == 1 ? v : 0.0f;
                }, 0.7);
                SB_REQUIRE(cap.l.size() > 24000);
                const auto& on = ch == 0 ? cap.l : cap.r;
                const auto& off = ch == 0 ? cap.r : cap.l;
                const std::size_t from = 4800, n = 19200;  // skip converter warm-up
                const double gain = db(amplitude(on, from, n, f) / a);
                const double leak = db(rms(off, from, n) / (a / std::sqrt(2.0)));
                worst_gain = std::max(worst_gain, std::fabs(gain));
                worst_leak = std::max(worst_leak, leak);
                if (std::fabs(gain) > 0.1 || leak > -80) {
                    std::printf("  FAIL fs=%u ch=%d f=%.0f gain=%.4f dB leak=%.1f dB\n", fs, ch, f, gain, leak);
                }
                SB_CHECK(std::fabs(gain) <= 0.1);
                SB_CHECK(leak < -80.0);
            }
        }
    }
    std::printf("  sweep 50 Hz-15 kHz at 44.1/48/96 kHz: worst |gain error| %.4f dB, worst opposite-channel %.1f dB\n",
                worst_gain, worst_leak);
}

SB_TEST(t15_channel_identity_polarity_and_mono_compatibility) {
    for (std::uint32_t fs : {44100u, 48000u, 96000u}) {
        // Independent tones: no swap.
        auto cap = run_signal(fs, [&](std::uint64_t n, float& l, float& r) {
            l = 0.1f * static_cast<float>(std::sin(2 * kPi * 997.0 * static_cast<double>(n) / fs));
            r = 0.1f * static_cast<float>(std::sin(2 * kPi * 1499.0 * static_cast<double>(n) / fs));
        }, 0.7);
        SB_REQUIRE(cap.l.size() > 24000);
        SB_CHECK(db(amplitude(cap.l, 4800, 19200, 997) / 0.1) > -0.1);
        SB_CHECK(db(amplitude(cap.l, 4800, 19200, 1499) / 0.1) < -80);
        SB_CHECK(db(amplitude(cap.r, 4800, 19200, 1499) / 0.1) > -0.1);
        SB_CHECK(db(amplitude(cap.r, 4800, 19200, 997) / 0.1) < -80);
        // Inverse polarity: R = -L in, R = -L out exactly (same filter state per channel).
        cap = run_signal(fs, [&](std::uint64_t n, float& l, float& r) {
            l = 0.5f * static_cast<float>(std::sin(2 * kPi * 997.0 * static_cast<double>(n) / fs));
            r = -l;
        }, 0.5);
        float worst = 0;
        for (std::size_t i = 0; i < cap.l.size(); ++i) worst = std::max(worst, std::fabs(cap.l[i] + cap.r[i]));
        SB_CHECK_EQ(worst, 0.0f);
        // Mono-compatible: identical channels stay identical (no independent-channel drift).
        cap = run_signal(fs, [&](std::uint64_t n, float& l, float& r) {
            l = r = 0.5f * static_cast<float>(std::sin(2 * kPi * 440.0 * static_cast<double>(n) / fs));
        }, 0.5, true);
        bool same = true;
        for (std::size_t i = 0; i < cap.l.size(); ++i) same = same && cap.l[i] == cap.r[i];
        SB_CHECK(same);
    }
}

SB_TEST(t15_impulses_full_scale_and_silence) {
    for (std::uint32_t fs : {44100u, 48000u, 96000u}) {
        // Opposite-polarity impulses at the same input frame: same output position, polarity kept.
        const std::uint64_t k = fs / 2;
        auto cap = run_signal(fs, [&](std::uint64_t n, float& l, float& r) {
            l = n == k ? 0.5f : 0.0f;
            r = n == k ? -0.5f : 0.0f;
        }, 1.0);
        std::size_t il = 0, ir = 0;
        for (std::size_t i = 0; i < cap.l.size(); ++i) {
            if (std::fabs(cap.l[i]) > std::fabs(cap.l[il])) il = i;
            if (std::fabs(cap.r[i]) > std::fabs(cap.r[ir])) ir = i;
        }
        SB_CHECK_EQ(il, ir);
        SB_CHECK(cap.l[il] > 0.2f && cap.r[ir] < -0.2f);
        // Near full scale: float path, no integer clipping, finite, gain within 0.1 dB.
        cap = run_signal(fs, [&](std::uint64_t n, float& l, float& r) {
            l = r = 0.99f * static_cast<float>(std::sin(2 * kPi * 997.0 * static_cast<double>(n) / fs));
        }, 0.6);
        float peak = 0;
        bool finite = true;
        for (float v : cap.l) {
            peak = std::max(peak, std::fabs(v));
            finite = finite && std::isfinite(v);
        }
        SB_CHECK(finite);
        SB_CHECK(peak > 0.98f && peak < 1.02f);
        SB_CHECK(std::fabs(db(amplitude(cap.l, 4800, 19200, 997) / 0.99)) <= 0.1);
        std::printf("  fs=%u impulse at output %zu (L %.3f, R %.3f), 0.99 FS peak %.5f\n", fs, il, cap.l.empty() ? 0.0f : 0.0f,
                    0.0f, static_cast<double>(peak));
        // Digital silence stays exactly zero.
        cap = run_signal(fs, [&](std::uint64_t, float& l, float& r) { l = r = 0.0f; }, 0.5);
        bool zero = !cap.l.empty();
        for (std::size_t i = 0; i < cap.l.size(); ++i) zero = zero && cap.l[i] == 0.0f && cap.r[i] == 0.0f;
        SB_CHECK(zero);
    }
}

SB_TEST(t15_modulation_under_active_correction) {
    // Correction active (feedback on) with the producer 250 ppm fast: the tone must stay clean.
    for (std::uint32_t fs : {44100u, 48000u}) {
        SrcConverter conv;
        Playout p;
        SB_REQUIRE(conv.ok() && p.configure(&conv, fs));
        std::vector<float> in, l(kQuantum), r(kQuantum), out;
        std::uint64_t sent = 0;
        for (std::uint64_t t = 1; t <= 6000; ++t) {
            const auto total = static_cast<std::uint64_t>(static_cast<double>(t) / 100.0 * fs * (1 + 250e-6));
            const auto n = static_cast<std::uint32_t>(total - sent);
            in.resize(std::size_t{n} * 2);
            for (std::uint32_t i = 0; i < n; ++i) {
                in[std::size_t{i} * 2] = in[std::size_t{i} * 2 + 1] =
                    0.5f * static_cast<float>(std::sin(2 * kPi * 997.0 * static_cast<double>(sent + i) / fs));
            }
            sent = total;
            (void)p.push(in.data(), n, t * kTickNs);
            p.render(l.data(), r.data(), true, t * kTickNs);
            if (t > 5000) out.insert(out.end(), l.begin(), l.end());
        }
        SB_CHECK_EQ(p.stats().starvations + p.stats().overruns + p.stats().suspected_starvations, 0ull);
        // The producer is 250 ppm fast, so the tone appears at 997 * (1 + 250e-6) Hz at 48 kHz.
        const double f = 997.0 * (1 + 250e-6);
        double worst_resid = -400.0;  // dB; any real residual is above this
        for (std::size_t from = 0; from + 4800 <= out.size(); from += 4800) {
            // Least-squares fit per 100 ms window of a tone with first-order amplitude and phase
            // terms (a + c t) cos + (b + d t) sin, so a sub-ppm frequency offset is not counted as
            // distortion; the residual is modulation sidebands, converter noise and glitches.
            const std::size_t N = 4800;
            double A[4][5] = {};
            for (std::size_t i = 0; i < N; ++i) {
                const double ph = 2 * kPi * f * static_cast<double>(i) / 48000.0;
                const double t = (static_cast<double>(i) - N / 2.0) / static_cast<double>(N);
                const double basis[4] = {std::cos(ph), std::sin(ph), t * std::cos(ph), t * std::sin(ph)};
                for (int r0 = 0; r0 < 4; ++r0) {
                    for (int c0 = 0; c0 < 4; ++c0) A[r0][c0] += basis[r0] * basis[c0];
                    A[r0][4] += basis[r0] * out[from + i];
                }
            }
            for (int k = 0; k < 4; ++k) {  // Gaussian elimination (well conditioned: near-orthogonal basis)
                for (int r0 = k + 1; r0 < 4; ++r0) {
                    const double m = A[r0][k] / A[k][k];
                    for (int c0 = k; c0 < 5; ++c0) A[r0][c0] -= m * A[k][c0];
                }
            }
            double x[4];
            for (int k = 3; k >= 0; --k) {
                double v = A[k][4];
                for (int c0 = k + 1; c0 < 4; ++c0) v -= A[k][c0] * x[c0];
                x[k] = v / A[k][k];
            }
            double e = 0, sig = 0;
            for (std::size_t i = 0; i < N; ++i) {
                const double ph = 2 * kPi * f * static_cast<double>(i) / 48000.0;
                const double t = (static_cast<double>(i) - N / 2.0) / static_cast<double>(N);
                const double fit = (x[0] + x[2] * t) * std::cos(ph) + (x[1] + x[3] * t) * std::sin(ph);
                e += (out[from + i] - fit) * (out[from + i] - fit);
                sig += fit * fit;
            }
            const double rr = db(std::sqrt(e / sig));
            worst_resid = std::max(worst_resid, rr);
        }
        std::printf("  fs=%u correction %.1f ppm, worst residual vs fitted tone %.1f dB\n", fs,
                    p.controller().correction_ppm(), worst_resid);
        SB_CHECK(worst_resid < -90.0);  // measured about -115 dB; anything near -60 means real modulation
        SB_CHECK(std::fabs(p.controller().correction_ppm() - 250.0) < 25.0);
    }
}

// ---- T16: short events after suspension --------------------------------------------------------
namespace {

struct Session {
    SrcConverter conv;
    Playout p;
    std::uint32_t fs;
    std::uint64_t t = 0;
    std::vector<float> l = std::vector<float>(kQuantum), r = std::vector<float>(kQuantum);
    std::vector<float> outl;  // all rendered left samples (silence included)
    explicit Session(std::uint32_t rate) : fs(rate) { (void)p.configure(&conv, fs); }
    // One 10 ms tick: push `in` (may be empty = no records), render.
    void tick(const std::vector<float>& in) {
        ++t;
        const auto n = static_cast<std::uint32_t>(in.size() / 2);
        if (n) (void)p.push(in.data(), n, t * kTickNs);
        p.render(l.data(), r.data(), n > 0, t * kTickNs);
        outl.insert(outl.end(), l.begin(), l.end());
    }
    std::vector<float> block(std::uint32_t n, const std::function<float(std::uint32_t)>& f) const {
        std::vector<float> v(std::size_t{n} * 2);
        for (std::uint32_t i = 0; i < n; ++i) v[std::size_t{i} * 2] = v[std::size_t{i} * 2 + 1] = f(i);
        return v;
    }
};

double energy(const std::vector<float>& x, std::size_t from, std::size_t to) {
    double e = 0;
    for (std::size_t i = from; i < to && i < x.size(); ++i) e += double{x[i]} * x[i];
    return e;
}
float peak(const std::vector<float>& x, std::size_t from, std::size_t to) {
    float p = 0;
    for (std::size_t i = from; i < to && i < x.size(); ++i) p = std::max(p, std::fabs(x[i]));
    return p;
}

void t16_sequence(std::uint32_t fs, bool zero_blocks) {
    Session s(fs);
    const std::uint32_t per = fs / 100;
    const double ratio = 48000.0 / fs;
    auto quiet = [&](int ticks) {
        for (int i = 0; i < ticks; ++i) s.tick(zero_blocks ? s.block(per, [](std::uint32_t) { return 0.0f; }) : std::vector<float>{});
    };
    // 1 s of a 440 Hz tone at -20 dBFS ending with a final +0.5 impulse in the last input sample.
    std::uint64_t ph = 0;
    for (int i = 0; i < 100; ++i) {
        s.tick(s.block(per, [&](std::uint32_t k) {
            const bool last = i == 99 && k == per - 1;
            return last ? 0.5f : 0.1f * static_cast<float>(std::sin(2 * kPi * 440.0 * static_cast<double>(ph + k) / fs));
        }));
        ph += per;
    }
    const std::size_t end_tone = s.outl.size();
    quiet(500);  // 5 s suspended callbacks (or continuous zero blocks)
    // The final impulse must have been delivered after the tone (tail not stuck).
    {
        std::size_t at = 0;
        float best = 0;
        for (std::size_t i = end_tone - 2000; i < s.outl.size(); ++i)
            if (std::fabs(s.outl[i]) > best) { best = std::fabs(s.outl[i]); at = i; }
        std::printf("  final impulse: peak %.4f at output %+lld relative to the end of tone input\n", static_cast<double>(best),
                    static_cast<long long>(at) - static_cast<long long>(end_tone));
    }
    // A one-sample impulse is band-limited by the converter; downsampling 96 -> 48 kHz halves it.
    const float want = 0.3f * static_cast<float>(std::min(1.0, 48000.0 / fs));
    SB_CHECK(peak(s.outl, end_tone - 4 * kQuantum, end_tone + 10 * kQuantum) > want);
    SB_CHECK(peak(s.outl, s.outl.size() - 400 * kQuantum, s.outl.size()) == 0.0f);  // then exact silence
    if (!zero_blocks) {
        SB_CHECK(s.p.mode() == PlayMode::priming && s.p.buffered() == 0);
        SB_CHECK(s.p.stats().tail_pads >= 1);
    } else {
        SB_CHECK(s.p.mode() == PlayMode::streaming);
        SB_CHECK_EQ(s.p.stats().tail_pads, 0ull);
    }
    // 1 ms pulse (1 kHz, -20 dBFS) in one host block, then no new input.
    const std::uint32_t pulse = fs / 1000;
    const std::size_t before_pulse = s.outl.size();
    s.tick(s.block(per, [&](std::uint32_t k) {
        return k < pulse ? 0.1f * static_cast<float>(std::sin(2 * kPi * 1000.0 * k / fs)) : 0.0f;
    }));
    quiet(30);
    const double e_in_pulse = [&] {
        double e = 0;
        for (std::uint32_t k = 0; k < pulse; ++k) e += std::pow(0.1 * std::sin(2 * kPi * 1000.0 * k / fs), 2);
        return e * ratio;
    }();
    const double e_pulse = energy(s.outl, before_pulse, s.outl.size());
    SB_CHECK(std::fabs(db(std::sqrt(e_pulse / e_in_pulse))) < 1.0);  // transient delivered once, not lost
    SB_CHECK(peak(s.outl, before_pulse, s.outl.size()) > 0.08f);
    SB_CHECK(peak(s.outl, s.outl.size() - 20 * kQuantum, s.outl.size()) == 0.0f);  // no replay
    // Isolated 20 ms burst then no new input.
    const std::uint32_t burst = fs / 50;
    const std::size_t before_burst = s.outl.size();
    for (std::uint32_t done = 0; done < burst; done += per) {
        const std::uint32_t n = std::min(per, burst - done);
        s.tick(s.block(n, [&](std::uint32_t k) {
            return 0.1f * static_cast<float>(std::sin(2 * kPi * 1000.0 * (done + k) / fs));
        }));
    }
    quiet(30);
    double e_in_burst = 0;
    for (std::uint32_t k = 0; k < burst; ++k) e_in_burst += std::pow(0.1 * std::sin(2 * kPi * 1000.0 * k / fs), 2);
    const double e_burst = energy(s.outl, before_burst, s.outl.size());
    SB_CHECK(std::fabs(db(std::sqrt(e_burst / (e_in_burst * ratio)))) < 0.5);
    if (!zero_blocks) SB_CHECK(s.p.mode() == PlayMode::priming && s.p.buffered() == 0);
    // Restart: continuous audio resumes and streams; nothing from the burst is replayed.
    const std::size_t before_restart = s.outl.size();
    for (int i = 0; i < 100; ++i) {
        s.tick(s.block(per, [&](std::uint32_t k) {
            return 0.05f * static_cast<float>(std::sin(2 * kPi * 300.0 * static_cast<double>(i * per + k) / fs));
        }));
    }
    SB_CHECK(s.p.mode() == PlayMode::streaming);
    SB_CHECK(peak(s.outl, before_restart, s.outl.size()) < 0.06f);  // only the 0.05 restart tone
    std::printf("  T16 fs=%u %s: pulse %.2f dB, burst %.2f dB, tail_pads %llu, quiet_drains %llu, rejoins %llu, "
                "starvations %llu\n",
                fs, zero_blocks ? "zero-blocks" : "suspended", db(std::sqrt(e_pulse / e_in_pulse)),
                db(std::sqrt(e_burst / (e_in_burst * ratio))), static_cast<unsigned long long>(s.p.stats().tail_pads),
                static_cast<unsigned long long>(s.p.stats().quiet_drains),
                static_cast<unsigned long long>(s.p.stats().tail_rejoins),
                static_cast<unsigned long long>(s.p.stats().starvations));
    if (zero_blocks) {
        SB_CHECK_EQ(s.p.stats().quiet_drains + s.p.stats().suspected_starvations + s.p.stats().starvations, 0ull);
    }
}

}  // namespace

SB_TEST(t16_suspended_callbacks_then_short_events) {
    for (std::uint32_t fs : {44100u, 48000u, 96000u}) t16_sequence(fs, false);
}

SB_TEST(t16_same_events_inside_continuous_zero_blocks) {
    for (std::uint32_t fs : {44100u, 48000u, 96000u}) t16_sequence(fs, true);
}

SB_TEST(t16_new_input_during_tail_drain_is_kept_in_order) {
    Session s(48000);
    for (int i = 0; i < 30; ++i) s.tick(s.block(480, [](std::uint32_t) { return 0.0f; }));
    // Burst A, stop; burst B arrives while A's tail drains.
    s.tick(s.block(480, [](std::uint32_t k) { return 0.2f * static_cast<float>(std::sin(2 * kPi * k / 48.0)); }));
    for (int i = 0; i < 3; ++i) s.tick({});
    const auto pads_before = s.p.stats().tail_pads;
    s.tick(s.block(480, [](std::uint32_t k) { return 0.4f * static_cast<float>(std::sin(2 * kPi * k / 48.0)); }));
    for (int i = 0; i < 10; ++i) s.tick({});
    SB_CHECK(pads_before >= 1);
    // Both bursts appear, A (0.2) before B (0.4).
    std::size_t first_a = 0, first_b = 0;
    for (std::size_t i = 0; i < s.outl.size(); ++i) {
        if (!first_a && std::fabs(s.outl[i]) > 0.15f) first_a = i;
        if (!first_b && std::fabs(s.outl[i]) > 0.3f) first_b = i;
    }
    SB_CHECK(first_a > 0 && first_b > first_a);
    SB_CHECK(s.p.stats().tail_rejoins + s.p.stats().quiet_drains >= 1);
    std::printf("  rejoin case: tail_pads %llu, rejoins %llu, A at %zu, B at %zu\n",
                static_cast<unsigned long long>(s.p.stats().tail_pads),
                static_cast<unsigned long long>(s.p.stats().tail_rejoins), first_a, first_b);
}
