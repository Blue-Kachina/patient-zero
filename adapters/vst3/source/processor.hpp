// SPDX-License-Identifier: MIT
// Patient Zero audio component (docs/04 "Call sequence", "Block rules").
#pragma once

#include <memory>

#include "pluginterfaces/vst/ivstprefetchablesupport.h"
#include "public.sdk/source/vst/vstaudioeffect.h"
#include "sb/sender.hpp"
#include "sb/spsc_queue.hpp"

namespace sb::win {
class SenderWorker;
}

namespace patientzero {

// IProcessContextRequirements comes from AudioEffect; the constructor asks for the transport state
// only (M8, docs/12).
class Processor final : public Steinberg::Vst::AudioEffect, public Steinberg::Vst::IPrefetchableSupport {
public:
    Processor();
    ~Processor() override;

    static Steinberg::FUnknown* createInstance(void*) {
        return static_cast<Steinberg::Vst::IAudioProcessor*>(new Processor());
    }

    // IComponent / IPluginBase
    Steinberg::tresult PLUGIN_API initialize(Steinberg::FUnknown* context) override;
    Steinberg::tresult PLUGIN_API terminate() override;
    Steinberg::tresult PLUGIN_API setActive(Steinberg::TBool state) override;
    Steinberg::tresult PLUGIN_API setState(Steinberg::IBStream* state) override;
    Steinberg::tresult PLUGIN_API getState(Steinberg::IBStream* state) override;

    // IAudioProcessor
    Steinberg::tresult PLUGIN_API setBusArrangements(Steinberg::Vst::SpeakerArrangement* inputs, Steinberg::int32 numIns,
                                                     Steinberg::Vst::SpeakerArrangement* outputs,
                                                     Steinberg::int32 numOuts) override;
    Steinberg::tresult PLUGIN_API canProcessSampleSize(Steinberg::int32 symbolicSampleSize) override;
    Steinberg::tresult PLUGIN_API setupProcessing(Steinberg::Vst::ProcessSetup& setup) override;
    Steinberg::tresult PLUGIN_API setProcessing(Steinberg::TBool state) override;
    Steinberg::tresult PLUGIN_API process(Steinberg::Vst::ProcessData& data) override;
    Steinberg::uint32 PLUGIN_API getLatencySamples() override { return 0; }
    Steinberg::uint32 PLUGIN_API getTailSamples() override { return Steinberg::Vst::kNoTail; }

    // IPrefetchableSupport
    Steinberg::tresult PLUGIN_API getPrefetchableSupport(Steinberg::Vst::PrefetchableSupport& prefetchable) override;

    OBJ_METHODS(Processor, AudioEffect)
    DEFINE_INTERFACES
        DEF_INTERFACE(Steinberg::Vst::IPrefetchableSupport)
    END_DEFINE_INTERFACES(AudioEffect)
    REFCOUNT_METHODS(AudioEffect)

private:
    template <typename T>
    Steinberg::tresult process_typed(Steinberg::Vst::ProcessData& data, const sb::send::BlockParams& params,
                                     sb::send::HostMode mode, sb::send::TransportIn transport);

    // Settings live for the whole instance (state can be restored before setup).
    sb::send::SenderShared shared_;
    // Prepared in setupProcessing (non-RT); used by process; drained by the worker.
    std::unique_ptr<sb::SpscRecordQueue> queue_;
    std::unique_ptr<sb::send::SenderCallback> callback_;
    std::unique_ptr<sb::win::SenderWorker> worker_;
    double rate_ = 0.0;
    bool active_ = false;
    std::uint64_t reported_status_ = UINT64_MAX;  // last Status value sent (audio thread only)
    std::uint64_t instance_token_ = 0;
};

}  // namespace patientzero
