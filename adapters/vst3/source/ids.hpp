// SPDX-License-Identifier: MIT
// Published identities (docs/04 "Published identities"). Persisted interfaces: never change.
#pragma once

#include "pluginterfaces/base/funknown.h"
#include "pluginterfaces/vst/vsttypes.h"

namespace streambridge {

static DECLARE_UID(kProcessorUID, 0xB1D65FF0, 0x074444FA, 0xA72CEF6E, 0xF031DF59);
static DECLARE_UID(kControllerUID, 0x632FEA21, 0x368D4BBC, 0xB4C68B2A, 0xC3BD78B0);

constexpr Steinberg::Vst::ParamID kRouteParam = 100;
constexpr Steinberg::Vst::ParamID kBypassParam = 101;
// M6 (decision R2): read-only status for the host's generic editor; never saved in state.
// Index = sb::win::TxStatus value (stopped .. fault).
constexpr Steinberg::Vst::ParamID kStatusParam = 102;
constexpr int kStatusCount = 9;

}  // namespace streambridge
