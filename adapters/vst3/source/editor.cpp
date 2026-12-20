// SPDX-License-Identifier: MIT
// Specimen editor (decision R4). See editor.hpp for the threading and ownership rules.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include "editor.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <map>
#include <numbers>
#include <string>
#include <tuple>
#include <vector>

#include "ids.hpp"
#include "vstgui/lib/cdrawcontext.h"
#include "vstgui/lib/cfont.h"
#include "vstgui/lib/cframe.h"
#include "vstgui/lib/cview.h"
#include "vstgui/lib/cvstguitimer.h"
#include "vstgui/lib/events.h"

using namespace Steinberg;
using namespace Steinberg::Vst;
using namespace VSTGUI;

namespace patientzero {
namespace {

constexpr int kListSteps = 8;  // ParamIDs 100 and 102: 9 entries each
constexpr uint32_t kTickMs = 33;
constexpr double kPulsePeriodS = 1.6;

// Windows app theme (read-only). Missing value: light, as designed.
bool windows_prefers_dark() {
    DWORD value = 1, size = sizeof value;
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                     L"AppsUseLightTheme", RRF_RT_REG_DWORD, nullptr, &value, &size) != ERROR_SUCCESS)
        return false;
    return value == 0;
}

// Windows "Animation effects" setting: off means no pulsing dot.
bool windows_animations_on() {
    BOOL on = TRUE;
    if (!SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &on, 0)) return true;
    return on != FALSE;
}

CColor col(ui::Rgba c, double alpha = 1.0) {
    return CColor(c.r, c.g, c.b, static_cast<uint8_t>(std::lround(c.a * std::clamp(alpha, 0.0, 1.0))));
}

}  // namespace

// One custom-drawn view for the whole editor. Coordinates are logical px; the frame's zoom
// applies the host's content scale.
class SpecimenView final : public CView {
public:
    SpecimenView(const CRect& size, EditController* controller, ui::SizeClass cls)
        : CView(size), controller_(controller), layout_(ui::layout_for(cls)), palette_(ui::palette(windows_prefers_dark())),
          animate_(windows_animations_on()) {
        setWantsFocus(true);
        timer_ = makeOwned<CVSTGUITimer>([this](CVSTGUITimer*) { tick(); }, kTickMs, false);
        read_params();
    }
    ~SpecimenView() noexcept override {
        if (timer_) timer_->stop();
    }

    void set_layout(ui::SizeClass cls, const CRect& size) {
        layout_ = ui::layout_for(cls);
        setViewSize(size);
        setMouseableArea(size);
        hover_ = pressed_ = ui::kHitNone;
        invalid();
    }

    bool attached(CView* parent) override {
        const bool r = CView::attached(parent);
        if (timer_) timer_->start();
        return r;
    }
    bool removed(CView* parent) override {
        if (timer_) timer_->stop();
        return CView::removed(parent);
    }
    void takeFocus() override {
        focused_ = true;
        invalid();
    }
    void looseFocus() override {
        focused_ = false;
        invalid();
    }

    void draw(CDrawContext* ctx) override;

    void onMouseDownEvent(MouseDownEvent& e) override {
        if (!e.buttonState.isLeft()) return;
        const CPoint p = local(e.mousePosition);
        pressed_ = ui::hit_test(layout_, p.x, p.y);
        if (pressed_ == ui::kHitNone) return;
        if (auto* f = getFrame()) f->setFocusView(this);
        e.consumed = true;
        invalid();
    }
    void onMouseMoveEvent(MouseMoveEvent& e) override {
        const CPoint p = local(e.mousePosition);
        const int h = ui::hit_test(layout_, p.x, p.y);
        if (h != hover_) {
            hover_ = h;
            invalid();
        }
        if (pressed_ != ui::kHitNone) e.consumed = true;
    }
    void onMouseUpEvent(MouseUpEvent& e) override {
        if (pressed_ == ui::kHitNone) return;
        const CPoint p = local(e.mousePosition);
        const int target = pressed_;
        pressed_ = ui::kHitNone;
        if (ui::hit_test(layout_, p.x, p.y) == target) activate(target);
        e.consumed = true;
        invalid();
    }
    void onMouseCancelEvent(MouseCancelEvent& e) override {
        pressed_ = ui::kHitNone;
        e.consumed = true;
        invalid();
    }
    void onMouseExitEvent(MouseExitEvent& e) override {
        hover_ = ui::kHitNone;
        invalid();
        CView::onMouseExitEvent(e);
    }
    // Arrow keys move the selection when the editor has focus (a radio group). Other keys
    // stay with the host (Space is Cubase's transport).
    void onKeyboardEvent(KeyboardEvent& e) override {
        if (e.type != EventType::KeyDown || !e.modifiers.empty()) return;
        int dx = 0, dy = 0;
        switch (e.virt) {
            case VirtualKey::Left: dx = -1; break;
            case VirtualKey::Right: dx = 1; break;
            case VirtualKey::Up: dy = -1; break;
            case VirtualKey::Down: dy = 1; break;
            default: return;
        }
        const int next = ui::next_vector(layout_, route_, dx, dy);
        if (next != route_) set_vector(next);
        e.consumed = true;
    }

private:
    CPoint local(CPoint p) const { return p - getViewSize().getTopLeft(); }
    CRect rect(const ui::Rect& r) const {
        CRect out(r.x, r.y, r.x + r.w, r.y + r.h);
        return out.offset(getViewSize().left, getViewSize().top);
    }
    SharedPointer<CFontDesc> font(bool mono, double pt, bool bold) {
        const auto key = std::make_tuple(mono, static_cast<int>(std::lround(pt * 4)), bold);
        auto& f = fonts_[key];
        if (!f) f = makeOwned<CFontDesc>(mono ? "Consolas" : "Segoe UI", pt, bold ? kBoldFace : kNormalFace);
        return f;
    }

    void activate(int target) {
        if (target == ui::kHitBypass) {
            const double v = bypass_ ? 0.0 : 1.0;
            edit(kBypassParam, v);
            bypass_ = !bypass_;
        } else if (target >= 0 && target < ui::kVectorCount && target != route_) {
            set_vector(target);
        }
    }
    void set_vector(int index) {
        edit(kRouteParam, ui::normalized_from_index(index, kListSteps));
        route_ = index;
        invalid();
    }
    void edit(ParamID id, double normalized) {
        if (!controller_) return;
        controller_->beginEdit(id);
        controller_->setParamNormalized(id, normalized);
        controller_->performEdit(id, normalized);
        controller_->endEdit(id);
    }

    bool read_params() {
        if (!controller_) return false;
        const int route = ui::index_from_normalized(controller_->getParamNormalized(kRouteParam), kListSteps);
        const bool bypass = controller_->getParamNormalized(kBypassParam) >= 0.5;
        const int status = ui::index_from_normalized(controller_->getParamNormalized(kStatusParam), kStatusCount - 1);
        const bool changed = route != route_ || bypass != bypass_ || status != status_;
        route_ = route, bypass_ = bypass, status_ = status;
        return changed;
    }
    void tick() {
        if (read_params()) {
            invalid();
            return;
        }
        if (animate_ && ui::status_text(status_).pulse) invalidRect(rect(layout_.status_dot).extend(2, 2));
    }
    double pulse_alpha() const {
        if (!animate_ || !ui::status_text(status_).pulse) return 1.0;
        const double t = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
        const double phase = std::fmod(t, kPulsePeriodS) / kPulsePeriodS;
        return 0.35 + 0.65 * (0.5 + 0.5 * std::cos(2.0 * std::numbers::pi * phase));
    }

    void text(CDrawContext* ctx, std::string_view s, const CRect& r, CHoriTxtAlign align) {
        const std::string str(s);
        ctx->drawString(str.c_str(), r, align, true);
    }
    std::vector<std::string> wrap(CDrawContext* ctx, const std::string& s, double width) {
        std::vector<std::string> lines;
        std::string line;
        std::size_t i = 0;
        while (i < s.size()) {
            const std::size_t sp = s.find(' ', i);
            const std::string word = s.substr(i, sp == std::string::npos ? std::string::npos : sp - i);
            const std::string trial = line.empty() ? word : line + ' ' + word;
            if (!line.empty() && ctx->getStringWidth(trial.c_str()) > width) {
                lines.push_back(line);
                line = word;
            } else {
                line = trial;
            }
            if (sp == std::string::npos) break;
            i = sp + 1;
        }
        if (!line.empty()) lines.push_back(line);
        return lines;
    }

    EditController* controller_;
    ui::Layout layout_;
    ui::Palette palette_;
    bool animate_;
    bool focused_ = false;
    int route_ = 0, status_ = ui::kStatusInactive;
    bool bypass_ = false;
    int hover_ = ui::kHitNone, pressed_ = ui::kHitNone;
    SharedPointer<CVSTGUITimer> timer_;
    std::map<std::tuple<bool, int, bool>, SharedPointer<CFontDesc>> fonts_;
};

void SpecimenView::draw(CDrawContext* ctx) {
    const ui::Layout& L = layout_;
    const ui::Palette& P = palette_;
    const ui::StatusText st = ui::status_text(status_);
    const bool large = L.size_class == ui::SizeClass::large;
    const bool off = route_ == 0 || status_ == ui::kStatusOff;
    const CRect all = getViewSize();

    ctx->setDrawMode(kAntiAliasing | kNonIntegralMode);
    ctx->setLineWidth(1);
    ctx->setFillColor(col(P.bg));
    ctx->drawRect(all, kDrawFilled);

    // Header: mark, name, guarantees.
    {
        const CRect m = rect(L.logo);
        const double k = m.getWidth() / 22.0;
        auto dot = [&](double cx, double cy, double r, ui::Rgba c) {
            ctx->setFillColor(col(c));
            ctx->drawEllipse(CRect(m.left + (cx - r) * k, m.top + (cy - r) * k, m.left + (cx + r) * k, m.top + (cy + r) * k),
                             kDrawFilled);
        };
        dot(11, 11, 4, P.red);
        static constexpr double kSat[6][2] = {{11, 2.5}, {18.4, 6.8}, {18.4, 15.2}, {11, 19.5}, {3.6, 15.2}, {3.6, 6.8}};
        for (const auto& s : kSat) dot(s[0], s[1], 1.6, P.ink);
    }
    ctx->setFont(font(true, L.title_pt, true));
    ctx->setFontColor(col(P.ink));
    text(ctx, "PATIENT ZERO", rect(L.title), kLeftText);
    ctx->setFont(font(true, L.meta_pt, false));
    ctx->setFontColor(col(P.mute));
    text(ctx, large ? "LATENCY 0 SMP \xC2\xB7 BIT-EXACT" : "0 SMP \xC2\xB7 BIT-EXACT", rect(L.meta), kRightText);
    ctx->setFillColor(col(P.ink));
    ctx->drawRect(rect(L.header_rule), kDrawFilled);

    // OUTPUT VECTOR label and its state tag.
    const ui::Rgba tone = ui::tone_color(P, st.tone);
    {
        ctx->setFont(font(true, L.label_pt, false));
        ctx->setFontColor(col(P.mute));
        const CRect lr = rect(L.vector_label);
        text(ctx, "OUTPUT VECTOR", lr, kLeftText);
        if (!st.tag.empty()) {
            const double lw = ctx->getStringWidth("OUTPUT VECTOR");
            ctx->setFont(font(true, 10, false));
            const std::string tag(st.tag);
            const double tw = ctx->getStringWidth(tag.c_str());
            const double cy = (lr.top + lr.bottom) / 2;
            const CRect tr(lr.left + lw + 8, cy - 8, lr.left + lw + 8 + tw + 12, cy + 8);
            ctx->setFrameColor(col(tone));
            ctx->drawRect(CRect(tr).inset(0.5, 0.5), kDrawStroked);
            ctx->setFontColor(col(tone));
            text(ctx, tag, tr, kCenterText);
        }
    }

    // The vector, large.
    {
        const ui::Rgba c = off || status_ == ui::kStatusInUse ? P.mute : (status_ == ui::kStatusSending ? P.red : P.ink);
        ctx->setFont(font(false, L.big_pt, true));
        ctx->setFontColor(col(c));
        const std::string letter = off ? "\xE2\x80\x93" : std::string(ui::vector_label(route_));
        const CRect br = rect(L.big_letter);
        text(ctx, letter, br, kLeftText);
        if (!off && status_ == ui::kStatusInUse) {
            const double w = ctx->getStringWidth(letter.c_str());
            const double y = (br.top + br.bottom) / 2;
            ctx->setFillColor(col(c));
            ctx->drawRect(CRect(br.left - 4, y - L.big_pt / 50, br.left + w + 4, y + L.big_pt / 50), kDrawFilled);
        }
    }

    // Message, wrapped to its box.
    {
        ctx->setFont(font(false, L.message_pt, false));
        ctx->setFontColor(col(P.help));
        const CRect mr = rect(L.message);
        const auto lines = wrap(ctx, ui::status_message(status_, route_, bypass_), mr.getWidth());
        const auto max_lines = static_cast<std::size_t>(std::max(1.0, std::floor(mr.getHeight() / L.message_line)));
        for (std::size_t i = 0; i < lines.size() && i < max_lines; ++i) {
            const double top = mr.top + static_cast<double>(i) * L.message_line;
            text(ctx, lines[i], CRect(mr.left, top, mr.right, top + L.message_line), kLeftText);
        }
    }

    // Picker: Off, A..H.
    ctx->setFont(font(false, L.vector_pt, false));
    for (int i = 0; i < ui::kVectorCount; ++i) {
        const CRect r = rect(L.vectors[static_cast<std::size_t>(i)]);
        const bool sel = i == route_;
        if (sel || i == hover_ || i == pressed_) {
            ctx->setFillColor(col(sel ? P.ink : P.line));
            ctx->drawRect(r, kDrawFilled);
        }
        ctx->setFrameColor(col(P.ink));
        ctx->drawRect(CRect(r).inset(0.5, 0.5), kDrawStroked);
        ctx->setFontColor(col(sel ? P.bg : P.ink));
        text(ctx, ui::vector_label(i), r, kCenterText);
        if (focused_ && sel) {
            ctx->setLineWidth(2);
            ctx->setFrameColor(col(P.red));
            ctx->drawRect(CRect(r).extend(6, 6), kDrawStroked);
            ctx->setLineWidth(1);
        }
    }

    // Footer: status and Bypass.
    if (L.footer_rule.w > 0) {
        ctx->setFillColor(col(P.line));
        ctx->drawRect(rect(L.footer_rule), kDrawFilled);
    }
    ctx->setFillColor(col(tone, pulse_alpha()));
    ctx->drawEllipse(rect(L.status_dot), kDrawFilled);
    ctx->setFont(font(true, L.status_pt, false));
    ctx->setFontColor(col(st.tone == ui::Tone::mute ? P.mute : tone));
    text(ctx, st.label, rect(L.status_label), kLeftText);
    {
        const CRect b = rect(L.bypass);
        if (bypass_ || hover_ == ui::kHitBypass || pressed_ == ui::kHitBypass) {
            ctx->setFillColor(col(bypass_ ? P.ink : P.line));
            ctx->drawRect(b, kDrawFilled);
        }
        ctx->setFrameColor(col(P.ink));
        ctx->drawRect(CRect(b).inset(0.5, 0.5), kDrawStroked);
        ctx->setFont(font(true, large ? 12 : 11, false));
        ctx->setFontColor(col(bypass_ ? P.bg : P.ink));
        text(ctx, "BYPASS", b, kCenterText);
    }
}

// ---- Editor -----------------------------------------------------------------------------------

Editor::Editor(EditController* controller, ui::SizeClass* remembered)
    : VSTGUIEditor(controller), remembered_(remembered), size_class_(remembered ? *remembered : ui::SizeClass::large) {
    const ui::Size s = ui::size_for(size_class_);
    ViewRect r(0, 0, s.w, s.h);
    setRect(r);
}

bool PLUGIN_API Editor::open(void* parent, const PlatformType& platformType) {
    if (frame) return false;
    const ui::Size s = ui::size_for(size_class_);
    const CRect logical(0, 0, s.w, s.h);
    frame = new CFrame(logical, this);
    view_ = new SpecimenView(logical, getController(), size_class_);
    frame->addView(view_);
    if (scale_ != 1.0) frame->setZoom(scale_);
    if (!frame->open(parent, platformType)) {
        frame->forget();
        frame = nullptr;
        view_ = nullptr;
        return false;
    }
    return true;
}

void PLUGIN_API Editor::close() {
    view_ = nullptr;
    if (frame) {
        frame->forget();
        frame = nullptr;
    }
}

tresult PLUGIN_API Editor::onSize(ViewRect* newSize) {
    if (!newSize) return kInvalidArgument;
    const tresult r = VSTGUIEditor::onSize(newSize);
    const double w = newSize->getWidth() / scale_, h = newSize->getHeight() / scale_;
    size_class_ = ui::size_class_for_width(w);
    if (remembered_) *remembered_ = size_class_;
    if (view_) view_->set_layout(size_class_, CRect(0, 0, w, h));
    return r;
}

tresult PLUGIN_API Editor::checkSizeConstraint(ViewRect* rect) {
    if (!rect) return kInvalidArgument;
    const ui::Size s = ui::size_for(ui::size_class_for_width(rect->getWidth() / scale_));
    rect->right = rect->left + static_cast<int32>(std::lround(s.w * scale_));
    rect->bottom = rect->top + static_cast<int32>(std::lround(s.h * scale_));
    return kResultTrue;
}

tresult PLUGIN_API Editor::setContentScaleFactor(ScaleFactor factor) {
    if (!(factor > 0.0f) || factor > 8.0f) return kInvalidArgument;
    if (static_cast<double>(factor) == scale_) return kResultTrue;
    scale_ = factor;
    const ui::Size s = ui::size_for(size_class_);
    ViewRect vr(0, 0, static_cast<int32>(std::lround(s.w * scale_)), static_cast<int32>(std::lround(s.h * scale_)));
    if (frame) frame->setZoom(scale_);
    if (frame && plugFrame) {
        plugFrame->resizeView(this, &vr);  // the host answers with onSize
    } else {
        setRect(vr);
    }
    return kResultTrue;
}

tresult PLUGIN_API Editor::queryInterface(const TUID iid, void** obj) {
    QUERY_INTERFACE(iid, obj, IPlugViewContentScaleSupport::iid, IPlugViewContentScaleSupport)
    return VSTGUIEditor::queryInterface(iid, obj);
}

}  // namespace patientzero
