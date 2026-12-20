// SPDX-License-Identifier: MIT
#include "processor.hpp"

#include <cmath>
#include <cstring>
#include <string>

#include "sb/win/ipc.hpp"  // windows.h first
#include "sb/win/sender_worker.hpp"

#include "ids.hpp"
#include "pluginterfaces/base/ibstream.h"
#include "pluginterfaces/vst/ivstprocesscontext.h"
#include "pluginterfaces/vst/ivstparameterchanges.h"
#include "sb/state.hpp"

using namespace Steinberg;
using namespace Steinberg::Vst;

namespace patientzero {

namespace {
std::uint64_t qpc() noexcept { return sb::win::qpc_now(); }

bool read_point(const void* ctx, std::int32_t index, double& value) noexcept {
    auto* q = static_cast<IParamValueQueue*>(const_cast<void*>(ctx));
    int32 offset = 0;
    ParamValue v = 0.0;
    if (q->getPoint(index, offset, v) != kResultOk) return false;
    value = v;
    return true;
}

// Reads exactly n bytes; false on a short read or stream error.
bool read_exact(IBStream* s, void* dst, int32 n) {
    int32 got = 0;
    return s && s->read(dst, n, &got) == kResultOk && got == n;
}

// Optional user-initiated diagnostics report (docs/02 "Diagnostic contract"): appended on
// deactivation when SB_SEND_REPORT_DIR names an existing directory. Never sample data.
std::wstring report_path() {
    wchar_t dir[1024]{};
    const DWORD n = ::GetEnvironmentVariableW(L"SB_SEND_REPORT_DIR", dir, 1024);
    if (n == 0 || n >= 1024) return {};
    const DWORD attr = ::GetFileAttributesW(dir);
    if (attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY)) return {};
    return std::wstring(dir) + L"\\patient-zero-" + std::to_wstring(::GetCurrentProcessId()) + L".jsonl";
}
}  // namespace

Processor::Processor() {
    setControllerClass(kControllerUID);
    // M8 (docs/12): AudioEffect answers IProcessContextRequirements from this field.
    processContextRequirements.needTransportState();
    // Non-sensitive instance token for diagnostic lines: QPC mixed with the PID (splitmix64).
    LARGE_INTEGER q{};
    ::QueryPerformanceCounter(&q);
    std::uint64_t z = static_cast<std::uint64_t>(q.QuadPart) ^ (std::uint64_t{::GetCurrentProcessId()} << 32);
    z += 0x9E3779B97F4A7C15ull;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    instance_token_ = z ^ (z >> 31);
}

Processor::~Processor() {
    if (worker_) worker_->stop();
}

tresult PLUGIN_API Processor::initialize(FUnknown* context) {
    const tresult r = AudioEffect::initialize(context);
    if (r != kResultOk) return r;
    // Buses only. No mapping, thread or dialog here: hosts (and OBS 33.1's VST3 scanner)
    // instantiate plug-ins during scans.
    addAudioInput(STR16("Stereo In"), SpeakerArr::kStereo);
    addAudioOutput(STR16("Stereo Out"), SpeakerArr::kStereo);
    return kResultOk;
}

tresult PLUGIN_API Processor::terminate() {
    // Idempotent; no thread may outlive the module.
    if (worker_) {
        worker_->stop();
        worker_.reset();
    }
    active_ = false;
    callback_.reset();
    queue_.reset();
    return AudioEffect::terminate();
}

tresult PLUGIN_API Processor::setBusArrangements(SpeakerArrangement* inputs, int32 numIns, SpeakerArrangement* outputs,
                                                 int32 numOuts) {
    // Exactly one stereo pair each way; anything else is rejected without changing state.
    if (numIns != 1 || numOuts != 1 || !inputs || !outputs) return kResultFalse;
    if (inputs[0] != SpeakerArr::kStereo || outputs[0] != SpeakerArr::kStereo) return kResultFalse;
    return AudioEffect::setBusArrangements(inputs, numIns, outputs, numOuts);
}

tresult PLUGIN_API Processor::canProcessSampleSize(int32 symbolicSampleSize) {
    return (symbolicSampleSize == kSample32 || symbolicSampleSize == kSample64) ? kResultTrue : kResultFalse;
}

tresult PLUGIN_API Processor::setupProcessing(ProcessSetup& setup) {
    if (active_) return kResultFalse;  // the SDK contract: only while inactive
    // Validate before the base class stores the setup: a rejected setup changes nothing.
    if (!std::isfinite(setup.sampleRate) || setup.sampleRate <= 0.0 || setup.maxSamplesPerBlock <= 0) {
        return kInvalidArgument;
    }
    const tresult r = AudioEffect::setupProcessing(setup);
    if (r != kResultOk) return r;
    rate_ = setup.sampleRate;
    const auto bound = static_cast<std::uint32_t>(
        setup.maxSamplesPerBlock < static_cast<int32>(sb::kMaxCaptureFrames) ? setup.maxSamplesPerBlock
                                                                              : static_cast<int32>(sb::kMaxCaptureFrames));
    try {
        if (!queue_) queue_ = std::make_unique<sb::SpscRecordQueue>(256);  // pre-touched by its constructor
        callback_ = std::make_unique<sb::send::SenderCallback>(shared_, *queue_, bound, &qpc);
    } catch (...) {
        callback_.reset();
        return kOutOfMemory;
    }
    callback_->setup(rate_);  // unsupported rates stay transparent with capture disabled
    return kResultOk;
}

tresult PLUGIN_API Processor::setActive(TBool state) {
    if (state) {
        if (!active_ && callback_ && queue_) {
            // Drop anything a previous activation left in the private queue.
            const std::size_t n = queue_->available();
            if (n) queue_->release(n);
            sb::win::SenderWorker::Config c;
            c.sample_rate = rate_;
            c.report_path = report_path();
            c.instance_token = instance_token_;
            reported_status_ = UINT64_MAX;  // report the current status on the first block
            try {
                worker_ = std::make_unique<sb::win::SenderWorker>(shared_, *queue_, callback_->capture(), c);
                if (!worker_->start()) worker_.reset();  // capture disabled; pass-through still works
            } catch (...) {
                worker_.reset();
            }
        }
        active_ = true;
    } else {
        // Processing has ceased: signal, wake, join; the worker retires and releases its lease.
        if (worker_) {
            worker_->stop();
            worker_.reset();
        }
        active_ = false;
    }
    return AudioEffect::setActive(state);
}

tresult PLUGIN_API Processor::setProcessing(TBool state) {
    // May run on the audio thread: small state only.
    if (callback_) callback_->set_processing(state != 0);
    return kResultOk;
}

tresult PLUGIN_API Processor::getPrefetchableSupport(PrefetchableSupport& prefetchable) {
    prefetchable = kIsNeverPrefetchable;
    return kResultOk;
}

template <typename T>
tresult Processor::process_typed(ProcessData& data, const sb::send::BlockParams& params, sb::send::HostMode mode,
                                 sb::send::TransportIn transport) {
    sb::send::BlockIO<T> io;
    io.frames = data.numSamples;
    const auto pick = [](AudioBusBuffers& b) -> T** {
        if constexpr (std::is_same_v<T, double>) return reinterpret_cast<T**>(b.channelBuffers64);
        else return reinterpret_cast<T**>(b.channelBuffers32);
    };
    AudioBus* in_bus = getAudioInput(0);
    AudioBus* out_bus = getAudioOutput(0);
    if (data.numInputs > 0 && data.inputs) {
        AudioBusBuffers& b = data.inputs[0];
        io.in = sb::BusView<const T>{const_cast<const T* const*>(pick(b)), b.numChannels, b.silenceFlags,
                                     in_bus == nullptr || in_bus->isActive()};
    } else {
        io.in = sb::BusView<const T>{nullptr, 0, 0, false};
    }
    if (data.numOutputs > 0 && data.outputs) {
        AudioBusBuffers& b = data.outputs[0];
        io.out = sb::BusView<T>{pick(b), b.numChannels, 0, out_bus == nullptr || out_bus->isActive()};
    } else {
        io.has_out_bus = false;
    }
    if (!callback_) {
        // No capture state (setupProcessing failed or was skipped by the host): the monitor path
        // still runs. Identity pass-through only; parameter queues and capture are ignored.
        if (io.frames < 0) return kInvalidArgument;
        if (io.frames == 0 || !io.has_out_bus) return kResultOk;
        sb::BusView<T> out = io.out;
        const sb::PassStatus p = sb::pass_through(io.in, out, io.frames);
        if ((p == sb::PassStatus::ok || p == sb::PassStatus::input_missing) && data.outputs) {
            data.outputs[0].silenceFlags = out.silence_flags;
        }
        return p == sb::PassStatus::malformed ? kInvalidArgument : kResultOk;
    }
    const sb::send::BlockOutcome o = callback_->process(io, params, mode, transport);
    if ((o.pass == sb::PassStatus::ok || o.pass == sb::PassStatus::input_missing) && data.outputs) {
        data.outputs[0].silenceFlags = o.out_silence;
    }
    return o.pass == sb::PassStatus::malformed ? kInvalidArgument : kResultOk;
}

tresult PLUGIN_API Processor::process(ProcessData& data) {
    // Real-time: bounded work only. No allocation, locks, waits, logs, IPC or host messaging.
    sb::send::BlockParams params;
    if (IParameterChanges* changes = data.inputParameterChanges) {
        const int32 count = changes->getParameterCount();
        const int32 bounded = count < 4096 ? count : 4096;
        for (int32 i = 0; i < bounded; ++i) {
            IParamValueQueue* q = changes->getParameterData(i);
            if (!q) continue;
            const ParamID id = q->getParameterId();
            if (id == kRouteParam) params.route = {q, q->getPointCount(), &read_point};
            else if (id == kBypassParam) params.bypass = {q, q->getPointCount(), &read_point};
            // unknown IDs ignored
        }
    }
    sb::send::HostMode mode = sb::send::HostMode::unknown;
    switch (data.processMode) {
        case kRealtime: mode = sb::send::HostMode::realtime; break;
        case kPrefetch: mode = sb::send::HostMode::prefetch; break;
        case kOffline: mode = sb::send::HostMode::offline; break;
        default: break;
    }
    // Transport (M8, docs/12): one read of host-provided memory. Never gates publication.
    sb::send::TransportIn transport;
    if (const ProcessContext* ctx = data.processContext) {
        transport.known = true;
        transport.playing = (ctx->state & ProcessContext::kPlaying) != 0;
    }
    // A missing callback is handled inside process_typed: the monitor path never depends on it.
    tresult r = kInvalidArgument;
    if (data.symbolicSampleSize == kSample64) r = process_typed<double>(data, params, mode, transport);
    else if (data.symbolicSampleSize == kSample32) r = process_typed<float>(data, params, mode, transport);
    // Forward a changed worker status to the read-only Status parameter: one relaxed atomic load
    // and the documented output parameter queue, at most one point per block.
    if (IParameterChanges* out = data.outputParameterChanges) {
        const std::uint64_t st = shared_.tx_status.load(std::memory_order_relaxed);
        if (st != reported_status_ && st < static_cast<std::uint64_t>(kStatusCount)) {
            int32 qi = 0;
            if (IParamValueQueue* q = out->addParameterData(kStatusParam, qi)) {
                int32 pi = 0;
                if (q->addPoint(0, static_cast<ParamValue>(st) / (kStatusCount - 1), pi) == kResultOk) {
                    reported_status_ = st;
                }
            }
        }
    }
    return r;
}

tresult PLUGIN_API Processor::setState(IBStream* state) {
    std::array<std::byte, sb::kStateBytes> buf{};
    if (!read_exact(state, buf.data(), static_cast<int32>(buf.size()))) return kResultFalse;
    sb::PersistedSettings s{};
    if (sb::decode_state(buf, s) != sb::StateStatus::ok) return kResultFalse;  // prior settings kept
    shared_.restore(s.route, s.bypass);  // commits atomically with a new revision
    return kResultOk;
}

tresult PLUGIN_API Processor::getState(IBStream* state) {
    if (!state) return kInvalidArgument;
    const auto bytes = sb::encode_state(shared_.snapshot());  // one snapshot
    int32 written = 0;
    if (state->write(const_cast<std::byte*>(bytes.data()), static_cast<int32>(bytes.size()), &written) != kResultOk ||
        written != static_cast<int32>(bytes.size())) {
        return kResultFalse;
    }
    return kResultOk;
}

}  // namespace patientzero
