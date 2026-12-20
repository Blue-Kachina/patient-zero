// SPDX-License-Identifier: MIT
// Patient Zero edit controller: Output vector, Bypass, read-only Status (docs/04) and the
// Specimen editor (decision R4).
#pragma once

#include "editor_model.hpp"
#include "public.sdk/source/vst/vsteditcontroller.h"

namespace patientzero {

class Controller final : public Steinberg::Vst::EditController {
public:
    static Steinberg::FUnknown* createInstance(void*) {
        return static_cast<Steinberg::Vst::IEditController*>(new Controller());
    }
    Steinberg::tresult PLUGIN_API initialize(Steinberg::FUnknown* context) override;
    Steinberg::tresult PLUGIN_API setComponentState(Steinberg::IBStream* state) override;
    Steinberg::IPlugView* PLUGIN_API createView(Steinberg::FIDString name) override;

private:
    ui::SizeClass editor_size_ = ui::SizeClass::large;  // UI only; never saved
};

}  // namespace patientzero
