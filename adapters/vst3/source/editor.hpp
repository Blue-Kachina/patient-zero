// SPDX-License-Identifier: MIT
// Specimen editor (decision R4). UI thread only. It talks to the plug-in only through the
// EditController: it reads ParamIDs 100-102 on a UI timer and edits 100 and 101 with
// begin/perform/endEdit. It never touches the processor, the worker or IPC.
#pragma once

#include "editor_model.hpp"
#include "pluginterfaces/gui/iplugviewcontentscalesupport.h"
#include "public.sdk/source/vst/vstguieditor.h"

namespace patientzero {

class SpecimenView;

class Editor final : public Steinberg::Vst::VSTGUIEditor, public Steinberg::IPlugViewContentScaleSupport {
public:
    // remembered: the controller's last editor size, so reopening keeps it (not persisted).
    Editor(Steinberg::Vst::EditController* controller, ui::SizeClass* remembered);

    bool PLUGIN_API open(void* parent, const VSTGUI::PlatformType& platformType) override;
    void PLUGIN_API close() override;

    Steinberg::tresult PLUGIN_API onSize(Steinberg::ViewRect* newSize) override;
    Steinberg::tresult PLUGIN_API canResize() override { return Steinberg::kResultTrue; }
    Steinberg::tresult PLUGIN_API checkSizeConstraint(Steinberg::ViewRect* rect) override;
    Steinberg::tresult PLUGIN_API setContentScaleFactor(ScaleFactor factor) override;

    Steinberg::tresult PLUGIN_API queryInterface(const Steinberg::TUID iid, void** obj) override;
    Steinberg::uint32 PLUGIN_API addRef() override { return VSTGUIEditor::addRef(); }
    Steinberg::uint32 PLUGIN_API release() override { return VSTGUIEditor::release(); }

private:
    ui::SizeClass* remembered_;
    ui::SizeClass size_class_;
    double scale_ = 1.0;
    SpecimenView* view_ = nullptr;  // owned by the frame
};

}  // namespace patientzero
