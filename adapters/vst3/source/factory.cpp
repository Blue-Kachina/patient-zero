// SPDX-License-Identifier: MIT
// Factory: processor and controller classes in one factory (docs/04 "Published identities").
// No work happens at module load (no DllMain logic, no threads, no mappings).
#include "controller.hpp"
#include "ids.hpp"
#include "processor.hpp"
#include "public.sdk/source/main/pluginfactory_constexpr.h"
#include "version.h"

#define stringPluginName "Patient Zero"

BEGIN_FACTORY_DEF(stringCompanyName, stringCompanyWeb, stringCompanyEmail, 2)

DEF_CLASS(patientzero::kProcessorUID, Steinberg::PClassInfo::kManyInstances, kVstAudioEffectClass, stringPluginName,
          Steinberg::Vst::kDistributable, "Fx", FULL_VERSION_STR, kVstVersionString,
          patientzero::Processor::createInstance, nullptr)

DEF_CLASS(patientzero::kControllerUID, Steinberg::PClassInfo::kManyInstances, kVstComponentControllerClass,
          stringPluginName " Controller", 0, "", FULL_VERSION_STR, kVstVersionString,
          patientzero::Controller::createInstance, nullptr)

END_FACTORY
