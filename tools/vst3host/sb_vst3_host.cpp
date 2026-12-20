// SPDX-License-Identifier: MIT
// sb-vst3-host: TEST-ONLY real-time harness for Patient Zero built on the VST3 SDK hosting
// classes (docs/08 M3b: "If Cubase is unavailable, the SDK harness can prove callback logic").
// Loads the bundle by path (never from a system plug-in folder), runs the documented call
// sequence, paces blocks in real time, injects parameter/mode/state events on a timeline and
// null-tests every output block against its input. An independent sb-consume reads the route.
//
//   sb-vst3-host --plugin out/send/VST3/RelWithDebInfo/patient-zero.vst3 --route A
//                --seconds 10 --block 128 --sample-size 32 --signal counter
//                [--at MS:ACTION ...] [--checks] [--instances 2 --signal2 stereo-id] [--json]
//
// Actions: route=<Off|A..H>  route-ramp=<X,Y,Z> (several points in one block)  bypass=<0|1>
//          bypass-toggle (on,off in one block)  gain=<g>  mode=<realtime|prefetch|offline>
//          processing=<0|1>  flush=<Off|A..H> (zero-frame call, no buses)  restore=<route>[,<bypass>]
//          (setState from another thread)  reactivate  silence=<0|1>  block=<n>
//
// M4 recording drill (docs/09 T11) options:
//   --input-wav F    48 kHz stereo PCM16/float32 clip; silence until --start-file appears, then the
//                    clip plays once (unity gain) followed by silence
//   --start-file F / --stop-file F   triggers polled from the host loop
//   --save-state F / --load-state F  getState bytes after the run / setState bytes before setup
//                    (the "reopen the project" leg); --load-state replaces --route
#include <algorithm>
#include <atomic>
#include <fstream>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "sb/win/ipc.hpp"  // windows.h first

#include "common.hpp"
#include "pluginterfaces/base/funknown.h"
#include "pluginterfaces/base/smartpointer.h"
#include "pluginterfaces/gui/iplugview.h"
#include "pluginterfaces/gui/iplugviewcontentscalesupport.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivstcomponent.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/vst/ivstprefetchablesupport.h"
#include "pluginterfaces/vst/ivstprocesscontext.h"
#include "public.sdk/source/common/memorystream.h"
#include "public.sdk/source/vst/hosting/hostclasses.h"
#include "public.sdk/source/vst/hosting/module.h"
#include "public.sdk/source/vst/hosting/parameterchanges.h"
#include "public.sdk/source/vst/hosting/plugprovider.h"
#include "public.sdk/source/vst/hosting/processdata.h"
#include "sb/clock.hpp"
#include "sb/signals.hpp"
#include "sb/state.hpp"

using namespace Steinberg;
using namespace Steinberg::Vst;
using sbtool::JsonLine;

namespace {

bool g_no_output_params = false;
constexpr ParamID kRoute = 100, kBypass = 101, kStatus = 102;
constexpr int kStatusCount = 9;
const char* const kStatusNames[kStatusCount] = {"Inactive", "Off", "Rate not supported", "Connecting",
                                                "Waiting for old vector", "Connected", "Sending", "Vector in use",
                                                "Error, retrying"};

int usage(const char* why) {
    std::fprintf(stderr, "sb-vst3-host: %s\n", why);
    return 2;
}

bool parse_route(const std::string& s, std::uint8_t& r) {
    if (s == "Off" || s == "off" || s == "0") { r = 0; return true; }
    std::uint32_t v = 0;
    if (!sb::win::parse_route_letter(s, v)) return false;
    r = static_cast<std::uint8_t>(v);
    return true;
}

struct Clip {
    std::vector<float> l, r;
    std::int64_t start = -1;  // host frame at which the clip starts; -1 = not yet
    [[nodiscard]] bool loaded() const { return !l.empty(); }
    void at(std::uint64_t frame, float& ol, float& orr) const {
        ol = orr = 0.0f;
        if (start < 0 || static_cast<std::int64_t>(frame) < start) return;
        const auto i = static_cast<std::uint64_t>(static_cast<std::int64_t>(frame) - start);
        if (i < l.size()) { ol = l[i]; orr = r[i]; }
    }
};

bool read_u32(std::istream& f, std::uint32_t& v) { return static_cast<bool>(f.read(reinterpret_cast<char*>(&v), 4)); }

// Minimal RIFF/WAVE reader for the generator's output: 2 channels, 48 kHz, PCM16 or float32.
bool load_wav(const std::string& path, Clip& c, std::string& err) {
    std::ifstream f(path, std::ios::binary);
    char id[4];
    std::uint32_t sz = 0;
    if (!f.read(id, 4) || std::memcmp(id, "RIFF", 4) != 0 || !read_u32(f, sz) || !f.read(id, 4) ||
        std::memcmp(id, "WAVE", 4) != 0) { err = "not RIFF/WAVE"; return false; }
    std::uint16_t fmt = 0, ch = 0, bits = 0;
    std::uint32_t rate = 0;
    bool have_fmt = false;
    while (f.read(id, 4) && read_u32(f, sz)) {
        if (std::memcmp(id, "fmt ", 4) == 0) {
            std::vector<char> b(sz);
            if (sz < 16 || !f.read(b.data(), sz)) { err = "bad fmt"; return false; }
            std::memcpy(&fmt, b.data(), 2); std::memcpy(&ch, b.data() + 2, 2);
            std::memcpy(&rate, b.data() + 4, 4); std::memcpy(&bits, b.data() + 14, 2);
            have_fmt = true;
        } else if (std::memcmp(id, "data", 4) == 0) {
            if (!have_fmt || ch != 2 || rate != 48000 || !((fmt == 1 && bits == 16) || (fmt == 3 && bits == 32))) {
                err = "need 2-channel 48 kHz PCM16 or float32"; return false;
            }
            std::vector<char> b(sz);
            if (!f.read(b.data(), sz)) { err = "short data"; return false; }
            const std::size_t frames = sz / (bits / 8u * 2u);
            c.l.resize(frames); c.r.resize(frames);
            for (std::size_t i = 0; i < frames; ++i) {
                if (fmt == 1) {
                    std::int16_t x[2];
                    std::memcpy(x, b.data() + i * 4, 4);
                    c.l[i] = static_cast<float>(x[0]) / 32768.0f; c.r[i] = static_cast<float>(x[1]) / 32768.0f;
                } else {
                    std::memcpy(&c.l[i], b.data() + i * 8, 4); std::memcpy(&c.r[i], b.data() + i * 8 + 4, 4);
                }
            }
            return frames > 0;
        } else {
            f.seekg(sz + (sz & 1u), std::ios::cur);
        }
    }
    err = "no data chunk";
    return false;
}

bool exists(const std::string& p) { return !p.empty() && ::GetFileAttributesA(p.c_str()) != INVALID_FILE_ATTRIBUTES; }

struct Action {
    std::uint64_t at_ms = 0;
    std::string verb, arg;
    bool done = false;
};

struct Checks {
    int passed = 0, failed = 0;
    void check(bool ok, const std::string& what) {
        JsonLine(ok ? "check_ok" : "check_fail").str("what", what).emit();
        ok ? ++passed : ++failed;
    }
};

struct Instance {
    std::string label;
    IPtr<PlugProvider> provider;
    IPtr<IComponent> comp;
    IPtr<IEditController> ctrl;
    FUnknownPtr<IAudioProcessor> proc;
    HostProcessData data;
    ProcessContext context{};  // attached only with --transport (M8)
    ParameterChanges changes{8};
    ParameterChanges out_changes{4};  // processor -> host (read-only Status, M6)
    int status_last = -1;
    std::uint64_t status_updates = 0;
    std::uint32_t status_seen = 0;  // bit per status index
    ProcessSetup setup{};
    sb::signals::Kind signal = sb::signals::Kind::counter;
    const Clip* clip = nullptr;
    // Results
    std::uint64_t calls = 0, frames = 0, null_mismatch_samples = 0, silence_flag_errors = 0, process_errors = 0;
    std::uint64_t proc_max_ticks = 0, proc_over_1ms = 0, proc_ticks_1ms = 0;
    // T19/T20 attribution: CPU cycles this thread actually ran during process() (QueryThreadCycleTime).
    // A call that is slow on the wall clock but cheap in cycles was pre-empted, not busy.
    std::uint64_t cycles_max = 0, over1ms_cycles_max = 0;
    // M7 T19: per-call process() cost, one bucket per QPC tick (0.1 us at 10 MHz) up to
    // kCostBuckets - 1 ticks; the last bucket collects everything longer. Preallocated.
    static constexpr std::size_t kCostBuckets = 20001;
    std::vector<std::uint32_t> cost_hist = std::vector<std::uint32_t>(kCostBuckets, 0u);

    bool load(const VST3::Hosting::Module::Ptr& module) {
        for (const auto& ci : module->getFactory().classInfos()) {
            if (ci.category() == kVstAudioEffectClass) {
                provider = owned(new PlugProvider(module->getFactory(), ci, true));
                break;
            }
        }
        if (!provider) return false;
        comp = owned(provider->getComponent());  // creates, initializes and connects both parts
        ctrl = owned(provider->getController());
        if (!comp || !ctrl) return false;
        proc = FUnknownPtr<IAudioProcessor>(comp);
        return static_cast<bool>(proc);
    }

    bool set_state(std::uint8_t route, bool bypass) {
        const auto bytes = sb::encode_state({route, bypass});
        return set_state_bytes(bytes.data(), bytes.size());
    }

    bool set_state_bytes(const void* bytes, std::size_t size) {
        MemoryStream a, b;
        int32 w = 0;
        a.write(const_cast<void*>(bytes), static_cast<int32>(size), &w);
        b.write(const_cast<void*>(bytes), static_cast<int32>(size), &w);
        a.seek(0, IBStream::kIBSeekSet, nullptr);
        b.seek(0, IBStream::kIBSeekSet, nullptr);
        const bool ok = comp->setState(&a) == kResultOk;
        return ctrl->setComponentState(&b) == kResultOk && ok;
    }

    std::vector<std::uint8_t> get_state() {
        MemoryStream s;
        if (comp->getState(&s) != kResultOk) return {};
        std::vector<std::uint8_t> out(static_cast<std::size_t>(s.getSize()));
        std::memcpy(out.data(), s.getData(), out.size());
        return out;
    }

    bool prepare(double rate, int32 max_block, int32 sample_size) {
        SpeakerArrangement in = SpeakerArr::kStereo, out = SpeakerArr::kStereo;
        if (proc->setBusArrangements(&in, 1, &out, 1) != kResultOk) return false;
        setup = {kRealtime, sample_size, max_block, rate};
        if (proc->setupProcessing(setup) != kResultOk) return false;
        comp->activateBus(kAudio, kInput, 0, true);
        comp->activateBus(kAudio, kOutput, 0, true);
        if (!data.prepare(*comp, max_block, sample_size)) return false;
        data.inputParameterChanges = &changes;
        data.outputParameterChanges = g_no_output_params ? nullptr : &out_changes;
        return comp->setActive(true) == kResultOk;
    }
};

std::string hex(const std::vector<std::uint8_t>& v) {
    static const char* d = "0123456789abcdef";
    std::string s;
    for (auto b : v) { s += d[b >> 4]; s += d[b & 15]; }
    return s;
}

// Fills input buffers for one block and processes it. Returns process() result.
template <typename T>
tresult run_block(Instance& in, std::int32_t n, std::uint64_t first, double rate, double gain, bool silent,
                  ProcessModes mode) {
    ProcessData& d = in.data;
    T** inp = reinterpret_cast<T**>(sizeof(T) == 8 ? reinterpret_cast<void**>(d.inputs[0].channelBuffers64)
                                                   : reinterpret_cast<void**>(d.inputs[0].channelBuffers32));
    T** outp = reinterpret_cast<T**>(sizeof(T) == 8 ? reinterpret_cast<void**>(d.outputs[0].channelBuffers64)
                                                    : reinterpret_cast<void**>(d.outputs[0].channelBuffers32));
    for (std::int32_t i = 0; i < n; ++i) {
        float l = 0, r = 0;
        if (in.clip) in.clip->at(first + static_cast<std::uint64_t>(i), l, r);
        else sb::signals::frame(in.signal, first + static_cast<std::uint64_t>(i), static_cast<std::uint32_t>(rate), l, r);
        inp[0][i] = silent ? T(0) : static_cast<T>(static_cast<double>(l) * gain);
        inp[1][i] = silent ? T(0) : static_cast<T>(static_cast<double>(r) * gain);
        outp[0][i] = T(12345);  // stale garbage the plug-in must overwrite
        outp[1][i] = T(12345);
    }
    d.inputs[0].silenceFlags = silent ? 0b11 : 0;
    d.outputs[0].silenceFlags = 0;
    d.numSamples = n;
    d.processMode = mode;
    in.out_changes.clearQueue();
    ULONG64 cyc0 = 0, cyc1 = 0;
    QueryThreadCycleTime(GetCurrentThread(), &cyc0);
    const std::uint64_t q0 = sb::win::qpc_now();
    const tresult r = in.proc->process(d);
    const std::uint64_t dt = sb::win::qpc_now() - q0;
    QueryThreadCycleTime(GetCurrentThread(), &cyc1);
    const std::uint64_t cyc = static_cast<std::uint64_t>(cyc1 - cyc0);
    in.cycles_max = std::max(in.cycles_max, cyc);
    // Like a host: forward processor output parameters to the controller.
    for (int32 i = 0; i < in.out_changes.getParameterCount(); ++i) {
        IParamValueQueue* q = in.out_changes.getParameterData(i);
        if (!q || q->getParameterId() != kStatus || q->getPointCount() <= 0) continue;
        int32 off = 0;
        ParamValue v = 0;
        if (q->getPoint(q->getPointCount() - 1, off, v) != kResultOk) continue;
        const int idx = static_cast<int>(v * (kStatusCount - 1) + 0.5);
        if (idx < 0 || idx >= kStatusCount) continue;
        in.ctrl->setParamNormalized(kStatus, v);
        in.status_last = idx;
        in.status_seen |= 1u << idx;
        ++in.status_updates;
    }
    in.proc_max_ticks = std::max(in.proc_max_ticks, dt);
    ++in.cost_hist[static_cast<std::size_t>(std::min<std::uint64_t>(dt, Instance::kCostBuckets - 1))];
    if (dt > in.proc_ticks_1ms) {
        ++in.proc_over_1ms;
        in.over1ms_cycles_max = std::max(in.over1ms_cycles_max, cyc);
    }
    ++in.calls;
    in.frames += static_cast<std::uint64_t>(n);
    if (r != kResultOk) ++in.process_errors;
    for (int c = 0; c < 2; ++c) {
        if (std::memcmp(inp[c], outp[c], sizeof(T) * static_cast<std::size_t>(n)) != 0) {
            for (std::int32_t i = 0; i < n; ++i)
                if (std::memcmp(&inp[c][i], &outp[c][i], sizeof(T)) != 0) ++in.null_mismatch_samples;
        }
    }
    if (d.outputs[0].silenceFlags != d.inputs[0].silenceFlags) ++in.silence_flag_errors;
    return r;
}

tresult flush(Instance& in, ParameterChanges& ch) {
    ProcessData z{};
    z.processMode = kRealtime;
    z.symbolicSampleSize = in.setup.symbolicSampleSize;
    z.numSamples = 0;
    z.inputParameterChanges = &ch;
    ++in.calls;
    return in.proc->process(z);
}

void add_point(ParameterChanges& ch, ParamID id, ParamValue v, int32 offset = 0) {
    int32 idx = 0, pidx = 0;
    if (IParamValueQueue* q = ch.addParameterData(id, idx)) q->addPoint(offset, v, pidx);
}

void contract_checks(Instance& in, Checks& c) {
    // Parameters (docs/04 "Published identities").
    c.check(in.ctrl->getParameterCount() == 3, "controller exposes exactly 3 parameters (Route, Bypass, Status)");
    ParameterInfo pi{};
    bool route_ok = false, bypass_ok = false, status_ok = false;
    for (int32 i = 0; i < in.ctrl->getParameterCount(); ++i) {
        if (in.ctrl->getParameterInfo(i, pi) != kResultOk) continue;
        if (pi.id == kRoute) {
            route_ok = pi.stepCount == 8 && (pi.flags & ParameterInfo::kIsList) && !(pi.flags & ParameterInfo::kCanAutomate) &&
                       pi.defaultNormalizedValue == 0.0;
            String128 s{};
            in.ctrl->getParamStringByValue(kRoute, 1.0 / 8.0, s);
            route_ok = route_ok && s[0] == 'A' && s[1] == 0;
            in.ctrl->getParamStringByValue(kRoute, 0.0, s);
            route_ok = route_ok && s[0] == 'O';
            static const char16_t kTitle[] = u"Output vector";  // R3 user-facing name
            for (std::size_t k = 0; k < std::size(kTitle); ++k) route_ok = route_ok && pi.title[k] == kTitle[k];
        }
        if (pi.id == kStatus) {
            status_ok = pi.stepCount == kStatusCount - 1 && (pi.flags & ParameterInfo::kIsReadOnly) &&
                        (pi.flags & ParameterInfo::kIsList) && !(pi.flags & ParameterInfo::kCanAutomate) &&
                        !(pi.flags & ParameterInfo::kIsBypass);
            String128 s{};
            in.ctrl->getParamStringByValue(kStatus, 7.0 / 8.0, s);
            status_ok = status_ok && s[0] == 'V' && s[1] == 'e';  // "Vector in use"
        }
        if (pi.id == kBypass) {
            bypass_ok = pi.stepCount == 1 && (pi.flags & ParameterInfo::kIsBypass) &&
                        (pi.flags & ParameterInfo::kCanAutomate) && pi.defaultNormalizedValue == 0.0;
        }
    }
    c.check(route_ok, "Output vector: ParamID 100, list Off,A..H, 8 steps, kIsList, not automatable, default Off");
    c.check(bypass_ok, "Bypass: ParamID 101, 1 step, kIsBypass|kCanAutomate, default 0");
    c.check(status_ok, "Status: ParamID 102, read-only list of 9, not automatable, not bypass");
    c.check(in.proc->getLatencySamples() == 0, "latency 0 samples");
    c.check(in.proc->getTailSamples() == kNoTail, "tail kNoTail");
    FUnknownPtr<IPrefetchableSupport> pf(in.comp);
    PrefetchableSupport ps = kIsYetPrefetchable;
    c.check(pf && pf->getPrefetchableSupport(ps) == kResultOk && ps == kIsNeverPrefetchable,
            "IPrefetchableSupport -> kIsNeverPrefetchable");
    // M8 (docs/12): the processor asks for the transport state only.
    FUnknownPtr<IProcessContextRequirements> pcr(in.comp);
    c.check(pcr && pcr->getProcessContextRequirements() == IProcessContextRequirements::kNeedTransportState,
            "IProcessContextRequirements -> kNeedTransportState");
    c.check(in.proc->canProcessSampleSize(kSample32) == kResultTrue && in.proc->canProcessSampleSize(kSample64) == kResultTrue,
            "accepts kSample32 and kSample64");
    SpeakerArrangement mono = SpeakerArr::kMono, st = SpeakerArr::kStereo, s51 = SpeakerArr::k51;
    c.check(in.proc->setBusArrangements(&mono, 1, &mono, 1) != kResultOk, "rejects mono");
    c.check(in.proc->setBusArrangements(&s51, 1, &s51, 1) != kResultOk, "rejects 5.1");
    SpeakerArrangement got = 0;
    c.check(in.proc->getBusArrangement(kInput, 0, got) == kResultOk && got == SpeakerArr::kStereo,
            "rejected layouts leave the stereo arrangement");
    c.check(in.proc->setBusArrangements(&st, 1, &st, 1) == kResultOk, "accepts stereo/stereo");
    BusInfo bi{};
    c.check(in.comp->getBusCount(kAudio, kInput) == 1 && in.comp->getBusCount(kAudio, kOutput) == 1 &&
                in.comp->getBusCount(kEvent, kInput) == 0 && in.comp->getBusInfo(kAudio, kInput, 0, bi) == kResultOk &&
                bi.channelCount == 2 && bi.busType == kMain,
            "one main stereo input and output, no event buses");
    // State: new instance Off; exact 16 bytes; invalid input keeps prior settings.
    const auto s0 = in.get_state();
    c.check(s0.size() == 16 && hex(s0) == "53425354010010000000000000000000", "new instance state is SBST v1, route Off");
    c.check(in.set_state(3, true), "valid state accepted by processor and controller");
    c.check(hex(in.get_state()) == "53425354010010000301000000000000", "state round-trip route C, bypass on");
    c.check(in.ctrl->getParamNormalized(kRoute) == 3.0 / 8.0 && in.ctrl->getParamNormalized(kBypass) == 1.0,
            "controller mirrors restored state");
    std::uint8_t bad[16] = {'S', 'B', 'S', 'T', 2, 0, 16, 0, 1, 0, 0, 0, 0, 0, 0, 0};  // version 2
    MemoryStream ms;
    int32 w = 0;
    ms.write(bad, 16, &w);
    ms.seek(0, IBStream::kIBSeekSet, nullptr);
    c.check(in.comp->setState(&ms) != kResultOk && hex(in.get_state()) == "53425354010010000301000000000000",
            "unsupported version rejected, prior settings kept");
    MemoryStream shortst;
    shortst.write(bad, 10, &w);
    shortst.seek(0, IBStream::kIBSeekSet, nullptr);
    c.check(in.comp->setState(&shortst) != kResultOk, "truncated state rejected");
    // Scan rule: a loaded, initialized, never-activated instance with route A selected creates
    // no mapping, thread-owned lease or dialog (docs/04 "initialize").
    c.check(in.set_state(1, false), "route A restored on an inactive instance");
    std::wstring sid;
    DWORD e = 0;
    bool absent = false;
    if (sb::win::logon_sid_string(sid, e) == sb::win::Status::ok) {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        const auto snap = sb::win::observe_route(sid, 1, L"", sb::win::qpc_frequency());
        absent = snap.open != sb::win::Status::ok && !snap.writer_lease_object;
    }
    c.check(absent, "inactive instance creates no mapping or writer lease (scan-inert)");
    c.check(in.set_state(0, false), "state reset to Off");
    // Monitor path without capture state: before setupProcessing no sender callback exists, yet
    // process must still copy the input bit-exactly over stale output (CLAUDE.md first rule).
    {
        constexpr int32 n = 64;
        float l_in[n], r_in[n], l_out[n], r_out[n];
        for (int32 i = 0; i < n; ++i) {
            l_in[i] = 0.25f * static_cast<float>(i) - 3.0f;
            r_in[i] = -0.125f * static_cast<float>(i) + 1.0f;
            l_out[i] = r_out[i] = 12345.0f;  // stale garbage
        }
        float* ins[2] = {l_in, r_in};
        float* outs[2] = {l_out, r_out};
        AudioBusBuffers ib{}, ob{};
        ib.numChannels = 2;
        ib.channelBuffers32 = ins;
        ob.numChannels = 2;
        ob.channelBuffers32 = outs;
        ProcessData d{};
        d.processMode = kRealtime;
        d.symbolicSampleSize = kSample32;
        d.numSamples = n;
        d.numInputs = 1;
        d.numOutputs = 1;
        d.inputs = &ib;
        d.outputs = &ob;
        in.comp->activateBus(kAudio, kInput, 0, true);
        in.comp->activateBus(kAudio, kOutput, 0, true);
        const tresult r = in.proc->process(d);
        c.check(r == kResultOk && std::memcmp(l_in, l_out, sizeof l_in) == 0 && std::memcmp(r_in, r_out, sizeof r_in) == 0,
                "process without setupProcessing passes audio through bit-exact (no capture state)");
        ProcessSetup bad{kRealtime, kSample32, 512, std::numeric_limits<double>::quiet_NaN()};
        c.check(in.proc->setupProcessing(bad) == kInvalidArgument, "setupProcessing rejects a non-finite rate");
    }
}

// Copies the window's composed pixels (PW_RENDERFULLCONTENT) to a 32-bit top-down BMP.
bool snapshot_bmp(HWND wnd, int width, int height, const std::string& path) {
    HDC screen = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(screen);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = width;
    bi.bmiHeader.biHeight = -height;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    bool ok = false;
    if (bmp && bits) {
        HGDIOBJ old = SelectObject(mem, bmp);
        ok = PrintWindow(wnd, mem, 2 /* PW_RENDERFULLCONTENT */) != FALSE;
        GdiFlush();
        if (ok) {
            const DWORD bytes = static_cast<DWORD>(width) * static_cast<DWORD>(height) * 4u;
            BITMAPFILEHEADER fh{};
            fh.bfType = 0x4D42;
            fh.bfOffBits = sizeof fh + sizeof(BITMAPINFOHEADER);
            fh.bfSize = fh.bfOffBits + bytes;
            std::ofstream f(path, std::ios::binary);
            f.write(reinterpret_cast<const char*>(&fh), sizeof fh);
            f.write(reinterpret_cast<const char*>(&bi.bmiHeader), sizeof bi.bmiHeader);
            f.write(static_cast<const char*>(bits), bytes);
            ok = static_cast<bool>(f);
        }
        SelectObject(mem, old);
        DeleteObject(bmp);
    }
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
    return ok;
}

void pump_messages(int ms) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    MSG msg;
    while (std::chrono::steady_clock::now() < end) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
}

// Specimen editor (decision R4). The window is an off-screen tool window that never takes
// focus, so the drawing code runs without showing anything on the user's desktop.
void editor_checks(Instance& in, Checks& c, const std::string& snapshot_dir) {
    c.check(in.ctrl->createView("not-an-editor") == nullptr, "createView rejects unknown view types");
    c.check(in.set_state(2, false), "route B restored for the editor checks");  // main() sets the run's route later
    IPtr<IPlugView> view = owned(in.ctrl->createView(ViewType::kEditor));
    c.check(view != nullptr, "createView(editor) returns the Specimen editor");
    if (!view) return;
    ViewRect r{};
    c.check(view->getSize(&r) == kResultOk && r.getWidth() == 720 && r.getHeight() == 420, "editor opens at 720x420");
    c.check(view->isPlatformTypeSupported(kPlatformTypeHWND) == kResultTrue && view->canResize() == kResultTrue,
            "editor supports HWND and is resizable");
    ViewRect small(0, 0, 500, 350), big(0, 0, 900, 700);
    c.check(view->checkSizeConstraint(&small) == kResultTrue && small.getWidth() == 480 && small.getHeight() == 300 &&
                view->checkSizeConstraint(&big) == kResultTrue && big.getWidth() == 720 && big.getHeight() == 420,
            "editor size snaps to 480x300 below 600 px, else 720x420");
    FUnknownPtr<IPlugViewContentScaleSupport> scale(view);
    const bool scaled = scale && scale->setContentScaleFactor(1.5f) == kResultOk && view->getSize(&r) == kResultOk &&
                        r.getWidth() == 1080 && r.getHeight() == 630;
    c.check(scaled, "editor follows content scale 1.5 (1080x630)");
    if (scale) scale->setContentScaleFactor(1.0f);

    HWND wnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"STATIC", L"patient-zero-editor-check", WS_POPUP,
                               -32000, -32000, 720, 420, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    bool attached = false, resized = false, removed = false, shots = true;
    if (wnd) {
        ShowWindow(wnd, SW_SHOWNOACTIVATE);
        attached = view->attached(wnd, kPlatformTypeHWND) == kResultOk;
        pump_messages(250);
        if (attached && !snapshot_dir.empty()) shots = snapshot_bmp(wnd, 720, 420, snapshot_dir + "/editor-large.bmp");
        ViewRect compact(0, 0, 480, 300);
        resized = attached && view->onSize(&compact) == kResultOk && view->getSize(&r) == kResultOk && r.getWidth() == 480;
        SetWindowPos(wnd, nullptr, 0, 0, 480, 300, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
        pump_messages(250);
        if (attached && !snapshot_dir.empty()) shots = snapshot_bmp(wnd, 480, 300, snapshot_dir + "/editor-compact.bmp") && shots;
        removed = attached && view->removed() == kResultOk;
        DestroyWindow(wnd);
    }
    c.check(attached && resized && removed, "editor attaches to a window, draws, resizes to compact and detaches");
    if (!snapshot_dir.empty()) c.check(shots, "editor snapshots written");
    IPtr<IPlugView> again = owned(in.ctrl->createView(ViewType::kEditor));
    ViewRect r2{};
    c.check(again && again->getSize(&r2) == kResultOk && r2.getWidth() == 480 && r2.getHeight() == 300,
            "a reopened editor keeps the compact size");
    ViewRect large(0, 0, 720, 420);
    if (again) again->onSize(&large);  // leave the controller at the default size
}

}  // namespace

// Percentile (0..1) of a tick histogram, in microseconds. The overflow bucket reports its lower bound.
double cost_percentile_us(const std::vector<std::uint32_t>& h, double q, std::uint64_t freq) {
    std::uint64_t total = 0;
    for (auto v : h) total += v;
    if (total == 0) return 0.0;
    const auto want = static_cast<std::uint64_t>(std::ceil(q * static_cast<double>(total)));
    std::uint64_t acc = 0;
    for (std::size_t i = 0; i < h.size(); ++i) {
        acc += h[i];
        if (acc >= want) return static_cast<double>(i) * 1e6 / static_cast<double>(freq);
    }
    return static_cast<double>(h.size() - 1) * 1e6 / static_cast<double>(freq);
}

int main(int argc, char** argv) {
    sbtool::Args a(argc, argv);
    std::string plugin, s;
    if (!a.value("--plugin", plugin)) return usage("--plugin <bundle> required");
    double seconds = 10.0, rate = 48000.0;
    std::uint64_t block = 128, sample_size = 32, instances = 1, stagger_ms = 0;
    std::uint8_t route = 0, route2 = 0;
    if (a.value("--route", s) && !parse_route(s, route)) return usage("bad --route");
    if (a.value("--route2", s) && !parse_route(s, route2)) return usage("bad --route2");
    if (!a.dbl("--seconds", seconds) || !a.dbl("--rate", rate) || !a.u64("--block", block) ||
        !a.u64("--sample-size", sample_size) || !a.u64("--instances", instances) || !a.u64("--stagger-ms", stagger_ms)) {
        return usage("bad number");
    }
    if (sample_size != 32 && sample_size != 64) return usage("--sample-size 32|64");
    if (instances < 1 || instances > 2) return usage("--instances 1|2");
    sb::signals::Kind sig = sb::signals::Kind::counter, sig2 = sb::signals::Kind::stereo_id;
    if (a.value("--signal", s) && !sb::signals::parse_kind(s, sig)) return usage("bad --signal");
    if (a.value("--signal2", s) && !sb::signals::parse_kind(s, sig2)) return usage("bad --signal2");
    std::vector<std::int32_t> blocks;
    if (a.value("--blocks", s)) {
        std::size_t p = 0;
        while (p < s.size()) {
            const std::size_t q = s.find(',', p);
            blocks.push_back(std::atoi(s.substr(p, q == std::string::npos ? std::string::npos : q - p).c_str()));
            if (q == std::string::npos) break;
            p = q + 1;
        }
    }
    if (blocks.empty()) blocks.push_back(static_cast<std::int32_t>(block));
    std::int32_t max_block = 0;
    for (auto b : blocks) max_block = std::max(max_block, b);
    std::vector<Action> actions;
    while (a.value("--at", s)) {
        const auto colon = s.find(':');
        const auto eq = s.find('=');
        if (colon == std::string::npos) return usage("--at MS:ACTION");
        Action act;
        act.at_ms = std::strtoull(s.substr(0, colon).c_str(), nullptr, 10);
        act.verb = s.substr(colon + 1, eq == std::string::npos ? std::string::npos : eq - colon - 1);
        if (eq != std::string::npos) act.arg = s.substr(eq + 1);
        if (act.verb == "block") max_block = std::max(max_block, std::atoi(act.arg.c_str()));
        actions.push_back(act);
    }
    const bool checks = a.flag("--checks");
    sbtool::TransportSchedule transport;  // M8: scripted ProcessContext kPlaying
    if (a.value("--transport", s) && !transport.parse(s)) return usage("bad --transport (play@2s,stop@6s,none@7s)");
    std::string editor_snapshot;  // with --checks: write editor-large.bmp and editor-compact.bmp here
    (void)a.value("--editor-snapshot", editor_snapshot);
    g_no_output_params = a.flag("--no-output-params");  // A/B: a host that ignores output parameters
    std::string input_wav, start_file, stop_file, save_state, load_state;
    (void)a.value("--input-wav", input_wav);
    (void)a.value("--start-file", start_file);
    (void)a.value("--stop-file", stop_file);
    (void)a.value("--save-state", save_state);
    (void)a.value("--load-state", load_state);
    Clip clip;
    if (!input_wav.empty()) {
        std::string e;
        if (!load_wav(input_wav, clip, e)) return usage(("--input-wav: " + e).c_str());
        if (start_file.empty()) clip.start = 0;
    }
    (void)a.flag("--json");  // output is always JSON lines
    if (a.leftovers(s)) return usage(("unknown argument " + s).c_str());

    // Host context, module, instances.
    IPtr<HostApplication> host = owned(new HostApplication());
    PluginContextFactory::instance().setPluginContext(static_cast<IHostApplication*>(host.get()));
    std::string err;
    auto module = VST3::Hosting::Module::create(plugin, err);
    if (!module) {
        JsonLine("error").str("stage", "load").str("detail", err).emit();
        return 4;
    }
    std::vector<std::unique_ptr<Instance>> ins;
    for (std::uint64_t i = 0; i < instances; ++i) {
        auto x = std::make_unique<Instance>();
        x->label = i == 0 ? "one" : "two";
        x->signal = i == 0 ? sig : sig2;
        if (!x->load(module)) {
            JsonLine("error").str("stage", "instantiate").emit();
            return 4;
        }
        ins.push_back(std::move(x));
    }
    Checks c;
    if (checks) {
        contract_checks(*ins[0], c);
        editor_checks(*ins[0], c, editor_snapshot);
    }
    // Settings as a project would restore them, before setup.
    if (!load_state.empty()) {
        std::ifstream f(load_state, std::ios::binary);
        std::vector<char> b((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        if (!ins[0]->set_state_bytes(b.data(), b.size())) return usage("--load-state: setState rejected");
        JsonLine("state_loaded").str("hex", hex(ins[0]->get_state())).emit();
    } else if (!ins[0]->set_state(route, false)) {
        return usage("setState failed");
    }
    if (clip.loaded()) ins[0]->clip = &clip;
    if (instances == 2 && !ins[1]->set_state(route2, false)) return usage("setState failed (two)");
    for (auto& x : ins) {
        // Optional delay before activating the second instance ("duplicate a sending track").
        if (x.get() != ins[0].get() && stagger_ms) std::this_thread::sleep_for(std::chrono::milliseconds(stagger_ms));
        if (!x->prepare(rate, max_block, sample_size == 64 ? kSample64 : kSample32)) {
            JsonLine("error").str("stage", "prepare").str("who", x->label).emit();
            return 4;
        }
    }
    for (auto& x : ins) x->proc->setProcessing(true);
    JsonLine("ready").u("pid", ::GetCurrentProcessId()).u("route", route).u("instances", instances)
        .u("sample_size", sample_size).f("rate", rate).u("max_block", static_cast<std::uint64_t>(max_block)).emit();

    sb::win::Waiter waiter;
    sbtool::install_ctrl_handler(waiter);
    const std::uint64_t freq = sb::win::qpc_frequency();
    for (auto& x : ins) x->proc_ticks_1ms = freq / 1000;
    // Timing-probe overhead: median of back-to-back QPC pairs (subtract from the cost percentiles).
    double probe_overhead_us = 0.0;
    {
        std::vector<std::uint64_t> d(2001);
        for (auto& v : d) {
            const std::uint64_t a0 = sb::win::qpc_now();
            v = sb::win::qpc_now() - a0;
        }
        std::nth_element(d.begin(), d.begin() + 1000, d.end());
        probe_overhead_us = static_cast<double>(d[1000]) * 1e6 / static_cast<double>(freq);
    }
    // Thread cycles per microsecond while busy (50 ms spin), to express cycle counts as busy time.
    double cycles_per_us = 0.0;
    {
        ULONG64 c0 = 0, c1 = 0;
        QueryThreadCycleTime(GetCurrentThread(), &c0);
        const std::uint64_t t0 = sb::win::qpc_now();
        while (sb::win::qpc_now() - t0 < freq / 20) {
        }
        QueryThreadCycleTime(GetCurrentThread(), &c1);
        const double us = static_cast<double>(sb::win::qpc_now() - t0) * 1e6 / static_cast<double>(freq);
        cycles_per_us = us > 0 ? static_cast<double>(c1 - c0) / us : 0.0;
    }
    std::uint64_t late_blocks = 0;
    bool clip_end_reported = false;
    const std::uint64_t t0 = sb::win::qpc_now();
    double next = static_cast<double>(t0);
    std::uint64_t frame = 0, k = 0;
    double gain = 1.0;
    bool silent = false, processing = true;
    ProcessModes mode = kRealtime;
    std::vector<std::thread> restorers;
    std::map<std::string, std::uint64_t> mode_calls;
    std::int32_t forced_block = 0;

    while (!waiter.stop_requested()) {
        const std::uint64_t now = sb::win::qpc_now();
        const std::uint64_t ms = sb::ticks_to_ns(now - t0, freq) / 1'000'000;
        if (static_cast<double>(ms) >= seconds * 1000.0) break;
        if ((k & 15u) == 0) {
            if (exists(stop_file)) { JsonLine("stop_file").u("ms", ms).u("frame", frame).emit(); break; }
            if (clip.loaded() && clip.start < 0 && exists(start_file)) {
                clip.start = static_cast<std::int64_t>(frame);
                JsonLine("clip_start").u("ms", ms).u("frame", frame).u("clip_frames", clip.l.size()).emit();
            }
        }
        if (clip.loaded() && !clip_end_reported && clip.start >= 0 &&
            frame >= static_cast<std::uint64_t>(clip.start) + clip.l.size()) {
            clip_end_reported = true;
            JsonLine("clip_end").u("ms", ms).u("frame", frame).emit();
        }
        for (auto& x : ins) x->changes.clearQueue();
        for (auto& act : actions) {
            if (act.done || act.at_ms > ms) continue;
            act.done = true;
            JsonLine("action").u("ms", ms).str("verb", act.verb).str("arg", act.arg).u("frame", frame).emit();
            Instance& i0 = *ins[0];
            std::uint8_t r = 0;
            if (act.verb == "route" && parse_route(act.arg, r)) add_point(i0.changes, kRoute, r / 8.0);
            else if (act.verb == "route-ramp") {
                int32 off = 0;
                std::size_t p = 0;
                while (p <= act.arg.size()) {
                    const auto q = act.arg.find(',', p);
                    if (parse_route(act.arg.substr(p, q == std::string::npos ? std::string::npos : q - p), r)) {
                        int32 idx = 0, pidx = 0;
                        if (IParamValueQueue* qq = i0.changes.addParameterData(kRoute, idx)) qq->addPoint(off, r / 8.0, pidx);
                        off += 16;
                    }
                    if (q == std::string::npos) break;
                    p = q + 1;
                }
            } else if (act.verb == "bypass") add_point(i0.changes, kBypass, act.arg == "1" ? 1.0 : 0.0);
            else if (act.verb == "bypass-toggle") {
                int32 idx = 0, p1 = 0, p2 = 0;
                if (IParamValueQueue* q = i0.changes.addParameterData(kBypass, idx)) {
                    q->addPoint(10, 1.0, p1);
                    q->addPoint(40, 0.0, p2);
                }
            } else if (act.verb == "gain") gain = std::atof(act.arg.c_str());
            else if (act.verb == "silence") silent = act.arg == "1";
            else if (act.verb == "block") forced_block = std::atoi(act.arg.c_str());
            else if (act.verb == "mode") mode = act.arg == "prefetch" ? kPrefetch : act.arg == "offline" ? kOffline : kRealtime;
            else if (act.verb == "processing") {
                processing = act.arg == "1";
                i0.proc->setProcessing(processing);
            } else if (act.verb == "flush" && parse_route(act.arg, r)) {
                ParameterChanges fc(4);
                add_point(fc, kRoute, r / 8.0);
                JsonLine("flush").u("result", static_cast<std::uint64_t>(flush(i0, fc) == kResultOk)).emit();
            } else if (act.verb == "restore") {
                std::uint8_t rr = 0;
                const auto comma = act.arg.find(',');
                if (parse_route(act.arg.substr(0, comma), rr)) {
                    const bool by = comma != std::string::npos && act.arg.substr(comma + 1) == "1";
                    Instance* ip = &i0;
                    restorers.emplace_back([ip, rr, by] { (void)ip->set_state(rr, by); });  // concurrent restore
                }
            } else if (act.verb == "reactivate") {
                i0.proc->setProcessing(false);
                i0.comp->setActive(false);
                i0.comp->setActive(true);
                i0.proc->setProcessing(true);
            }
        }
        std::int32_t n = forced_block ? forced_block : blocks[k % blocks.size()];
        n = std::min(n, max_block);
        if (processing) {
            mode_calls[mode == kRealtime ? "realtime" : mode == kPrefetch ? "prefetch" : "offline"] +=
                static_cast<std::uint64_t>(n);
            if (!transport.empty()) {
                bool known = false, playing = false;
                transport.at(static_cast<double>(frame) / rate, known, playing);
                for (auto& x : ins) {
                    x->context.state = playing ? ProcessContext::kPlaying : 0;
                    x->context.sampleRate = rate;
                    x->context.projectTimeSamples = static_cast<TSamples>(frame);
                    x->data.processContext = known ? &x->context : nullptr;
                }
            }
            for (auto& x : ins) {
                const double g = x.get() == ins[0].get() ? gain : 1.0;
                if (sample_size == 64) (void)run_block<double>(*x, n, frame, rate, g, silent && x.get() == ins[0].get(), mode);
                else (void)run_block<float>(*x, n, frame, rate, g, silent && x.get() == ins[0].get(), mode);
            }
            frame += static_cast<std::uint64_t>(n);
        }
        ++k;
        next += static_cast<double>(n) * static_cast<double>(freq) / rate;
        const std::uint64_t t = sb::win::qpc_now();
        const auto target = static_cast<std::uint64_t>(next);
        if (target > t) waiter.wait_ns(sb::ticks_to_ns(target - t, freq));
        else {
            if (t - target > static_cast<std::uint64_t>(static_cast<double>(n) * static_cast<double>(freq) / rate)) ++late_blocks;
            if (t - target > freq / 10) next = static_cast<double>(t);  // resync after a long stall
        }
    }
    for (auto& th : restorers) th.join();
    const auto final_state = ins[0]->get_state();
    for (auto& x : ins) {
        x->proc->setProcessing(false);
        const std::uint64_t q0 = sb::win::qpc_now();
        x->comp->setActive(false);
        const double deact_ms = static_cast<double>(sb::ticks_to_ns(sb::win::qpc_now() - q0, freq)) / 1e6;
        JsonLine("instance").str("who", x->label).u("calls", x->calls).u("frames", x->frames)
            .u("null_mismatch_samples", x->null_mismatch_samples).u("silence_flag_errors", x->silence_flag_errors)
            .u("process_errors", x->process_errors).f("deactivate_ms", deact_ms)
            .f("process_max_us", static_cast<double>(x->proc_max_ticks) * 1e6 / static_cast<double>(freq))
            .u("process_over_1ms", x->proc_over_1ms)
            .f("cost_p50_us", cost_percentile_us(x->cost_hist, 0.5, freq))
            .f("cost_p99_us", cost_percentile_us(x->cost_hist, 0.99, freq))
            .f("cost_p999_us", cost_percentile_us(x->cost_hist, 0.999, freq))
            .f("probe_overhead_us", probe_overhead_us)
            .f("cycles_per_us", cycles_per_us)
            .f("busy_max_us", cycles_per_us > 0 ? static_cast<double>(x->cycles_max) / cycles_per_us : 0.0)
            .f("over_1ms_busy_max_us",
               cycles_per_us > 0 ? static_cast<double>(x->over1ms_cycles_max) / cycles_per_us : 0.0)
            .emit();
        x->data.unprepare();
    }
    std::uint64_t mismatches = 0, errors = 0;
    for (auto& x : ins) { mismatches += x->null_mismatch_samples + x->silence_flag_errors; errors += x->process_errors; }
    if (!save_state.empty()) {
        std::ofstream f(save_state, std::ios::binary | std::ios::trunc);
        f.write(reinterpret_cast<const char*>(final_state.data()), static_cast<std::streamsize>(final_state.size()));
    }
    std::uint64_t over = 0;
    double pmax = 0;
    for (auto& x : ins) {
        over += x->proc_over_1ms;
        pmax = std::max(pmax, static_cast<double>(x->proc_max_ticks) * 1e6 / static_cast<double>(freq));
    }
    for (std::size_t i = 0; i < ins.size(); ++i) {
        std::string seen;
        for (int b = 0; b < kStatusCount; ++b)
            if (ins[i]->status_seen & (1u << b)) seen += std::string(seen.empty() ? "" : "|") + kStatusNames[b];
        JsonLine("status_param").u("instance", i).str("last", ins[i]->status_last >= 0 ? kStatusNames[ins[i]->status_last] : "")
            .u("updates", ins[i]->status_updates).str("seen", seen).emit();
    }
    JsonLine("summary").u("frames", frame).f("process_max_us", pmax).u("process_over_1ms", over)
        .u("late_blocks", late_blocks).u("clip_started", clip.start >= 0 ? 1u : 0u).u("clip_complete", clip_end_reported ? 1u : 0u).u("blocks", k).u("realtime_frames", mode_calls["realtime"])
        .u("prefetch_frames", mode_calls["prefetch"]).u("offline_frames", mode_calls["offline"])
        .u("null_mismatch", mismatches).u("process_errors", errors).str("final_state", hex(final_state))
        .u("checks_passed", static_cast<std::uint64_t>(c.passed)).u("checks_failed", static_cast<std::uint64_t>(c.failed))
        .emit();
    ins.clear();
    module.reset();
    return (mismatches == 0 && errors == 0 && c.failed == 0) ? 0 : 1;
}
