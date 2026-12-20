// SPDX-License-Identifier: MIT
// Specimen editor model (decision R4). No VSTGUI, no host.
#include <limits>
#include <string>

#include "editor_model.hpp"
#include "sbtest.hpp"

using namespace patientzero::ui;

SB_TEST(status_table_follows_param_102_order) {
    // Same order as the controller's Status list (ParamID 102) and sb::win::TxStatus.
    const char* const labels[kStatusCount] = {"INACTIVE",  "OFF",     "RATE NOT SUPPORTED", "CONNECTING", "WAITING FOR OLD VECTOR",
                                              "CONNECTED", "SENDING", "VECTOR IN USE",      "ERROR, RETRYING"};
    for (int i = 0; i < kStatusCount; ++i) SB_CHECK_MSG(status_text(i).label == labels[i], std::to_string(i));
    SB_CHECK(status_text(kStatusSending).tone == Tone::red && status_text(kStatusSending).pulse);
    SB_CHECK(status_text(kStatusInUse).tone == Tone::red && status_text(kStatusInUse).tag == "IN USE");
    SB_CHECK(status_text(2).tag == "PASS-THROUGH" && status_text(2).tone == Tone::amber);
    SB_CHECK(status_text(-5).label == "INACTIVE" && status_text(99).label == "ERROR, RETRYING");
}

SB_TEST(only_sending_is_red_and_pulsing_red) {
    // Red means OBS can hear the track (and the in-use warning); nothing else uses it.
    for (int i = 0; i < kStatusCount; ++i) {
        if (i == kStatusSending || i == kStatusInUse) continue;
        SB_CHECK_MSG(status_text(i).tone != Tone::red, std::to_string(i));
    }
}

SB_TEST(messages_substitute_the_vector_letter) {
    SB_CHECK_EQ(status_message(kStatusSending, 2, false), std::string("OBS can hear this track on vector B."));
    SB_CHECK_EQ(status_message(kStatusInUse, 8, false),
                std::string("Another Patient Zero already sends on H. Pick a free vector."));
    SB_CHECK_EQ(status_message(3, 0, false), std::string("Opening vector \u2013."));
    SB_CHECK(status_message(kStatusSending, 1, false).find("{v}") == std::string::npos);
}

SB_TEST(connected_while_bypassed_explains_the_silence) {
    SB_CHECK(status_message(5, 1, true).rfind("Bypassed.", 0) == 0);
    SB_CHECK_EQ(status_message(5, 1, false), std::string("Ready. Sends to OBS when playback runs."));
    SB_CHECK_EQ(status_message(kStatusSending, 1, true), std::string("OBS can hear this track on vector A."));
}

SB_TEST(list_normalization_round_trips) {
    for (int i = 0; i <= 8; ++i) SB_CHECK_EQ(index_from_normalized(normalized_from_index(i, 8), 8), i);
    SB_CHECK_EQ(index_from_normalized(1.0 / 8.0 + 0.01, 8), 1);
    SB_CHECK_EQ(index_from_normalized(-1.0, 8), 0);
    SB_CHECK_EQ(index_from_normalized(2.0, 8), 8);
    SB_CHECK_EQ(index_from_normalized(std::numeric_limits<double>::quiet_NaN(), 8), 0);
    SB_CHECK_EQ(vector_label(0), std::string_view("Off"));
    SB_CHECK_EQ(vector_label(8), std::string_view("H"));
}

SB_TEST(size_snaps_to_two_classes) {
    SB_CHECK(size_class_for_width(720) == SizeClass::large);
    SB_CHECK(size_class_for_width(600) == SizeClass::large);
    SB_CHECK(size_class_for_width(599.5) == SizeClass::compact);
    SB_CHECK(size_class_for_width(100) == SizeClass::compact);
    SB_CHECK(size_for(SizeClass::large).w == 720 && size_for(SizeClass::large).h == 420);
    SB_CHECK(size_for(SizeClass::compact).w == 480 && size_for(SizeClass::compact).h == 300);
}

namespace {
bool inside(const Rect& r, const Size& s) { return r.x >= 0 && r.y >= 0 && r.right() <= s.w && r.bottom() <= s.h; }
bool overlap(const Rect& a, const Rect& b) {
    return a.x < b.right() && b.x < a.right() && a.y < b.bottom() && b.y < a.bottom();
}
}  // namespace

SB_TEST(layouts_fit_their_frames_without_overlap) {
    for (SizeClass c : {SizeClass::large, SizeClass::compact}) {
        const Layout l = layout_for(c);
        const char* name = c == SizeClass::large ? "large" : "compact";
        const Rect boxes[] = {l.logo, l.title, l.meta, l.header_rule, l.vector_label, l.big_letter, l.message,
                              l.status_dot, l.status_label, l.bypass};
        for (const Rect& r : boxes) SB_CHECK_MSG(inside(r, l.size), name);
        for (const Rect& v : l.vectors) {
            SB_CHECK_MSG(inside(v, l.size), name);
            SB_CHECK_MSG(v.w >= 44 && v.h >= 44, name);  // touch target
            SB_CHECK_MSG(!overlap(v, l.bypass) && !overlap(v, l.message) && !overlap(v, l.big_letter), name);
        }
        for (int i = 0; i < kVectorCount; ++i)
            for (int j = i + 1; j < kVectorCount; ++j)
                SB_CHECK_MSG(!overlap(l.vectors[static_cast<std::size_t>(i)], l.vectors[static_cast<std::size_t>(j)]), name);
        SB_CHECK_MSG(l.bypass.w >= 44 && l.bypass.h >= 44, name);
        SB_CHECK_MSG(!overlap(l.message, l.big_letter) && !overlap(l.status_label, l.bypass), name);
        SB_CHECK_MSG(l.message.h >= 2 * l.message_line, name);  // two lines of help at least
    }
}

SB_TEST(hit_test_finds_each_control) {
    for (SizeClass c : {SizeClass::large, SizeClass::compact}) {
        const Layout l = layout_for(c);
        for (int i = 0; i < kVectorCount; ++i) {
            const Rect& r = l.vectors[static_cast<std::size_t>(i)];
            SB_CHECK_EQ(hit_test(l, r.x + r.w / 2, r.y + r.h / 2), i);
        }
        SB_CHECK_EQ(hit_test(l, l.bypass.x + 2, l.bypass.y + 2), kHitBypass);
        SB_CHECK_EQ(hit_test(l, l.big_letter.x + 2, l.big_letter.y + 2), kHitNone);
        SB_CHECK_EQ(hit_test(l, -1, -1), kHitNone);
    }
}

SB_TEST(arrow_keys_move_in_the_grid_and_stop_at_edges) {
    const Layout big = layout_for(SizeClass::large);  // 3 x 3: Off A B / C D E / F G H
    SB_CHECK_EQ(next_vector(big, 0, 1, 0), 1);
    SB_CHECK_EQ(next_vector(big, 0, 0, 1), 3);
    SB_CHECK_EQ(next_vector(big, 2, 1, 0), 2);
    SB_CHECK_EQ(next_vector(big, 0, -1, 0), 0);
    SB_CHECK_EQ(next_vector(big, 8, 0, 1), 8);
    SB_CHECK_EQ(next_vector(big, 4, 0, -1), 1);
    const Layout small = layout_for(SizeClass::compact);  // one row
    SB_CHECK_EQ(next_vector(small, 3, 1, 0), 4);
    SB_CHECK_EQ(next_vector(small, 3, 0, 1), 3);
    SB_CHECK_EQ(next_vector(small, 8, 1, 0), 8);
}

SB_TEST(palettes_differ_and_keep_red_for_sending) {
    const Palette light = palette(false), dark = palette(true);
    SB_CHECK(!(light.bg == dark.bg) && !(light.ink == dark.ink));
    SB_CHECK(tone_color(light, Tone::red) == light.red && tone_color(dark, Tone::amber) == dark.amber);
    SB_CHECK(tone_color(light, Tone::mute) == light.mute);
}
