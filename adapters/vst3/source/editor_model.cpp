// SPDX-License-Identifier: MIT
#include "editor_model.hpp"

#include <algorithm>
#include <cmath>

namespace patientzero::ui {
namespace {

constexpr std::array<StatusText, kStatusCount> kStatus{{
    {"INACTIVE", "Cubase hasn\u2019t started processing this track yet.", Tone::mute, false, ""},
    {"OFF", "Choose an output vector to start spreading.", Tone::mute, false, ""},
    {"RATE NOT SUPPORTED", "This sample rate can\u2019t be captured. Your audio passes through untouched.", Tone::amber,
     false, "PASS-THROUGH"},
    {"CONNECTING", "Opening vector {v}.", Tone::ink, true, ""},
    {"WAITING FOR OLD VECTOR", "OBS still holds the previous vector. Retrying.", Tone::ink, true, ""},
    {"CONNECTED", "Ready. Sends to OBS when playback runs.", Tone::ink, false, ""},
    {"SENDING", "OBS can hear this track on vector {v}.", Tone::red, true, ""},
    {"VECTOR IN USE", "Another Patient Zero already sends on {v}. Pick a free vector.", Tone::red, false, "IN USE"},
    {"ERROR, RETRYING", "Couldn\u2019t open the vector. Retrying every second.", Tone::amber, false, ""},
}};

constexpr std::array<std::string_view, kVectorCount> kVectorLabels{"Off", "A", "B", "C", "D", "E", "F", "G", "H"};

constexpr Rgba rgb(std::uint32_t hex) noexcept {
    return {static_cast<std::uint8_t>(hex >> 16), static_cast<std::uint8_t>(hex >> 8), static_cast<std::uint8_t>(hex),
            255};
}

}  // namespace

StatusText status_text(int status_index) noexcept {
    return kStatus[static_cast<std::size_t>(std::clamp(status_index, 0, kStatusCount - 1))];
}

std::string_view vector_label(int route_index) noexcept {
    return kVectorLabels[static_cast<std::size_t>(std::clamp(route_index, 0, kVectorCount - 1))];
}

std::string status_message(int status_index, int route_index, bool bypass) {
    if (bypass && status_index == 5) return "Bypassed. OBS hears nothing until you turn Bypass off.";
    std::string out(status_text(status_index).message);
    const std::string_view letter = route_index >= 1 && route_index < kVectorCount ? vector_label(route_index)
                                                                                    : std::string_view{"\u2013"};
    for (std::size_t at = out.find("{v}"); at != std::string::npos; at = out.find("{v}", at + letter.size()))
        out.replace(at, 3, letter);
    return out;
}

int index_from_normalized(double normalized, int step_count) noexcept {
    if (step_count <= 0 || !(normalized == normalized)) return 0;  // NaN -> first entry
    const double v = std::clamp(normalized, 0.0, 1.0) * step_count;
    return std::clamp(static_cast<int>(std::lround(v)), 0, step_count);
}

double normalized_from_index(int index, int step_count) noexcept {
    if (step_count <= 0) return 0.0;
    return static_cast<double>(std::clamp(index, 0, step_count)) / step_count;
}

Palette palette(bool dark) noexcept {
    if (dark)
        return {rgb(0x141413), rgb(0xEDECE6), rgb(0xA3A29A), rgb(0xC4C3BB), rgb(0x3A3A36), rgb(0xFF5A4E), rgb(0xF0B357)};
    return {rgb(0xF2F1EC), rgb(0x141414), rgb(0x55554F), rgb(0x45453F), rgb(0xCFCEC6), rgb(0xC8261D), rgb(0x8F5400)};
}

Rgba tone_color(const Palette& p, Tone t) noexcept {
    switch (t) {
        case Tone::ink: return p.ink;
        case Tone::red: return p.red;
        case Tone::amber: return p.amber;
        case Tone::mute: break;
    }
    return p.mute;
}

SizeClass size_class_for_width(double logical_width) noexcept {
    return logical_width < kCompactBelowWidth ? SizeClass::compact : SizeClass::large;
}

Size size_for(SizeClass c) noexcept { return c == SizeClass::compact ? kCompactSize : kLargeSize; }

Layout layout_for(SizeClass c) noexcept {
    Layout l{};
    l.size_class = c;
    l.size = size_for(c);
    if (c == SizeClass::large) {
        // 720 x 420, padding 28 / 32 (design board "01 · Specimen").
        l.logo = {32, 28, 22, 22};
        l.title = {64, 28, 320, 22};
        l.meta = {368, 28, 320, 22};
        l.header_rule = {32, 70, 656, 1};
        l.vector_label = {32, 91, 250, 16};
        l.big_letter = {32, 106, 250, 148};
        l.message = {32, 258, 250, 57};
        l.vector_columns = 3;
        for (int i = 0; i < kVectorCount; ++i)
            l.vectors[static_cast<std::size_t>(i)] = {318.0 + (i % 3) * 126.0, 91.0 + (i / 3) * 72.0, 118, 64};
        l.footer_rule = {32, 335, 656, 1};
        l.status_dot = {32, 366, 8, 8};
        l.status_label = {50, 358, 420, 24};
        l.bypass = {584, 348, 104, 44};
        l.title_pt = 13, l.meta_pt = 12, l.label_pt = 11, l.big_pt = 150, l.message_pt = 13, l.message_line = 19;
        l.vector_pt = 20, l.status_pt = 12;
    } else {
        // 480 x 300, padding 20 / 24 (design board "Specimen · compact").
        l.logo = {24, 22, 18, 18};
        l.title = {50, 20, 220, 22};
        l.meta = {236, 20, 220, 22};
        l.header_rule = {24, 54, 432, 1};
        l.big_letter = {24, 64, 76, 80};
        l.status_dot = {116, 79, 8, 8};
        l.status_label = {132, 72, 324, 22};
        l.message = {116, 98, 340, 40};
        l.vector_columns = kVectorCount;
        constexpr double cell = (432.0 - 4.0 * (kVectorCount - 1)) / kVectorCount;
        for (int i = 0; i < kVectorCount; ++i) l.vectors[static_cast<std::size_t>(i)] = {24.0 + i * (cell + 4.0), 152, cell, 44};
        l.footer_rule = {};
        l.vector_label = {24, 224, 220, 20};
        l.bypass = {360, 212, 96, 44};
        l.title_pt = 12, l.meta_pt = 11, l.label_pt = 11, l.big_pt = 76, l.message_pt = 13, l.message_line = 18;
        l.vector_pt = 16, l.status_pt = 11;
    }
    return l;
}

int hit_test(const Layout& l, double x, double y) noexcept {
    for (int i = 0; i < kVectorCount; ++i)
        if (l.vectors[static_cast<std::size_t>(i)].contains(x, y)) return i;
    if (l.bypass.contains(x, y)) return kHitBypass;
    return kHitNone;
}

int next_vector(const Layout& l, int current, int dx, int dy) noexcept {
    const int cols = std::max(1, l.vector_columns);
    const int cur = std::clamp(current, 0, kVectorCount - 1);
    const int rows = (kVectorCount + cols - 1) / cols;
    const int col = std::clamp(cur % cols + std::clamp(dx, -1, 1), 0, cols - 1);
    const int row = std::clamp(cur / cols + std::clamp(dy, -1, 1), 0, rows - 1);
    const int next = row * cols + col;
    return next < kVectorCount ? next : cur;
}

}  // namespace patientzero::ui
