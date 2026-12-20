// SPDX-License-Identifier: MIT
// Specimen editor model (decision R4): status wording, palette, layout and hit-testing.
// Plain C++ with no Steinberg or VSTGUI headers, so it is unit-tested on its own
// (adapters/vst3/tests/test_editor_model.cpp). UI thread only; never used by process().
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <string_view>

namespace patientzero::ui {

inline constexpr int kVectorCount = 9;  // Off, A..H: ParamID 100 list order
inline constexpr int kStatusCount = 9;  // ParamID 102 list order (sb::win::TxStatus)

enum class Tone : std::uint8_t { mute, ink, red, amber };

struct StatusText {
    std::string_view label;    // upper case, as drawn
    std::string_view message;  // "{v}" is replaced by the vector letter
    Tone tone;
    bool pulse;                // work in progress, or sending
    std::string_view tag;      // small chip beside OUTPUT VECTOR; empty for none
};

// Index in ParamID 102 order: Inactive, Off, Rate not supported, Connecting, Waiting for old vector,
// Connected, Sending, Vector in use, Error retrying. Out-of-range indices clamp.
StatusText status_text(int status_index) noexcept;
// Connected while bypassed gets its own message, so the user sees why OBS is silent.
std::string status_message(int status_index, int route_index, bool bypass);
std::string_view vector_label(int route_index) noexcept;  // "Off", "A".."H"

inline constexpr int kStatusInactive = 0;
inline constexpr int kStatusOff = 1;
inline constexpr int kStatusSending = 6;
inline constexpr int kStatusInUse = 7;

// List parameter <-> index. step_count is the parameter's stepCount (8 for both lists).
int index_from_normalized(double normalized, int step_count) noexcept;
double normalized_from_index(int index, int step_count) noexcept;

struct Rgba {
    std::uint8_t r, g, b, a;
    friend bool operator==(const Rgba&, const Rgba&) = default;
};
struct Palette {
    Rgba bg, ink, mute, help, line, red, amber;
};
Palette palette(bool dark) noexcept;
Rgba tone_color(const Palette& p, Tone t) noexcept;

struct Rect {
    double x = 0, y = 0, w = 0, h = 0;
    bool contains(double px, double py) const noexcept { return px >= x && py >= y && px < x + w && py < y + h; }
    double right() const noexcept { return x + w; }
    double bottom() const noexcept { return y + h; }
};

enum class SizeClass : std::uint8_t { compact, large };
struct Size {
    int w, h;
};
inline constexpr Size kLargeSize{720, 420};
inline constexpr Size kCompactSize{480, 300};
inline constexpr double kCompactBelowWidth = 600.0;  // logical px

SizeClass size_class_for_width(double logical_width) noexcept;
Size size_for(SizeClass c) noexcept;

struct Layout {
    SizeClass size_class;
    Size size;
    Rect logo, title, meta, header_rule;
    Rect vector_label;  // "OUTPUT VECTOR"; the tag is drawn right after its measured text
    Rect big_letter, message;
    std::array<Rect, kVectorCount> vectors;
    int vector_columns;
    Rect footer_rule;  // zero size in compact
    Rect status_dot, status_label, bypass;
    double title_pt, meta_pt, label_pt, big_pt, message_pt, message_line, vector_pt, status_pt;
};
Layout layout_for(SizeClass c) noexcept;

inline constexpr int kHitNone = -1;
inline constexpr int kHitBypass = 100;
// Returns a vector index (0 = Off), kHitBypass or kHitNone, in logical coordinates.
int hit_test(const Layout& l, double x, double y) noexcept;

// Arrow keys over the picker: dx/dy in {-1, 0, 1}. Stops at the edges; never wraps.
int next_vector(const Layout& l, int current, int dx, int dy) noexcept;

}  // namespace patientzero::ui
