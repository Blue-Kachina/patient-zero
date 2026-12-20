// SPDX-License-Identifier: MIT
// Factory: processor and controller classes in one factory (docs/04 "Published identities").
// No work happens at module load (no DllMain logic, no threads, no mappings).
#include "controller.hpp"
#include "ids.hpp"
#include "processor.hpp"
#include "public.sdk/source/main/pluginfactory_constexpr.h"
#include "version.h"

#define stringPluginName "StreamBridge Send"

BEGIN_FACTORY_DEF(stringCompanyName, stringCompanyWeb, stringCompanyEmail, 2)

DEF_CLASS(streambridge::kProcessorUID, Steinberg::PClassInfo::kManyInstances, kVstAudioEffectClass, stringPluginName,
          Steinberg::Vst::kDistributable, "Fx", FULL_VERSION_STR, kVstVersionString,
          streambridge::Processor::createInstance, nullptr)

DEF_CLASS(streambridge::kControllerUID, Steinberg::PClassInfo::kManyInstances, kVstComponentControllerClass,
          stringPluginName " Controller", 0, "", FULL_VERSION_STR, kVstVersionString,
          streambridge::Controller::createInstance, nullptr)

END_FACTORY
