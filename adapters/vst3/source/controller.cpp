// SPDX-License-Identifier: MIT
#include "controller.hpp"

#include <array>
#include <cstring>

#include "editor.hpp"
#include "ids.hpp"
#include "pluginterfaces/base/ibstream.h"
#include "sb/state.hpp"

using namespace Steinberg;
using namespace Steinberg::Vst;

namespace patientzero {

tresult PLUGIN_API Controller::initialize(FUnknown* context) {
    const tresult r = EditController::initialize(context);
    if (r != kResultOk) return r;
    // Route: persisted setup choice. String list, list flag, no automation flag. Default Off.
    auto* route = new StringListParameter(STR16("Output vector"), kRouteParam, nullptr, ParameterInfo::kIsList);
    route->appendString(STR16("Off"));
    static const char16_t* const letters[] = {u"A", u"B", u"C", u"D", u"E", u"F", u"G", u"H"};
    for (const char16_t* l : letters) route->appendString(reinterpret_cast<const TChar*>(l));
    parameters.addParameter(route);  // 9 entries -> stepCount 8
    // Bypass: 1 step, default false, kIsBypass | kCanAutomate.
    parameters.addParameter(STR16("Bypass"), nullptr, 1, 0.0, ParameterInfo::kCanAutomate | ParameterInfo::kIsBypass,
                            kBypassParam);
    // Status: read-only, reported by the processor through output parameter changes (decision R2).
    // Shows a lost route ("Vector in use") on the sender itself; OBS can only see the winner.
    auto* status = new StringListParameter(STR16("Status"), kStatusParam, nullptr,
                                           ParameterInfo::kIsReadOnly | ParameterInfo::kIsList);
    static const char16_t* const states[kStatusCount] = {
        u"Inactive",      u"Off",       u"Rate not supported", u"Connecting",     u"Waiting for old vector",
        u"Connected",     u"Sending",   u"Vector in use",       u"Error, retrying"};
    for (const char16_t* t : states) status->appendString(reinterpret_cast<const TChar*>(t));
    parameters.addParameter(status);
    return kResultOk;
}

tresult PLUGIN_API Controller::setComponentState(IBStream* state) {
    // Same decoder as the processor; invalid input changes nothing.
    std::array<std::byte, sb::kStateBytes> buf{};
    int32 got = 0;
    if (!state || state->read(buf.data(), static_cast<int32>(buf.size()), &got) != kResultOk ||
        got != static_cast<int32>(buf.size())) {
        return kResultFalse;
    }
    sb::PersistedSettings s{};
    if (sb::decode_state(buf, s) != sb::StateStatus::ok) return kResultFalse;
    // Mirror without an edit gesture (no beginEdit/performEdit).
    setParamNormalized(kRouteParam, sb::route_to_normalized(s.route));
    setParamNormalized(kBypassParam, s.bypass ? 1.0 : 0.0);
    return kResultOk;
}

IPlugView* PLUGIN_API Controller::createView(FIDString name) {
    // Specimen editor (decision R4). UI thread only; it uses this controller's parameters.
    if (name && std::strcmp(name, ViewType::kEditor) == 0) return new Editor(this, &editor_size_);
    return nullptr;
}

}  // namespace patientzero
