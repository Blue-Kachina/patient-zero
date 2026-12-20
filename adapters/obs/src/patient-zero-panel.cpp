/*
Patient Zero Panel for OBS (Otitis Media)
SPDX-License-Identifier: GPL-2.0-or-later

This program is free software; you can redistribute it and/or modify it under the terms of the
GNU General Public License as published by the Free Software Foundation; either version 2 of the
License, or (at your option) any later version. See LICENSE.

Optional dock module (docs/13, decision R7). Shows a Patient Zero source in the Specimen look and
writes its two settings. It reads only public interfaces: the source's patient_zero_status and
patient_zero_transport procs, the companion's patient_zero_follow_present / _state procs and the
frontend recording state. It writes "route" and "follow_transport" through obs_source_update,
the path the Properties dialog uses. patient-zero-obs never links Qt; this module does.

Threads: everything runs on the OBS UI thread (module load, frontend events, a 250 ms QTimer).
No source pointer is kept between ticks: the selected source is held by UUID and looked up again.
The dock is removed on OBS_FRONTEND_EVENT_EXIT, after OBS has saved the dock layout and before the
frontend API goes away (OBSBasic::closeEvent in OBS 31.1.1).
*/
#include <media-io/audio-io.h>
#include <obs-frontend-api.h>
#include <obs-module.h>
#include <util/config-file.h>

#include <QBoxLayout>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QElapsedTimer>
#include <QFontMetrics>
#include <QGridLayout>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QResizeEvent>
#include <QShowEvent>
#include <QTimer>
#include <QWidget>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <exception>
#include <string>
#include <vector>

#include "patient-zero-source.hpp"
#include "sb/panel_model.hpp"

OBS_DECLARE_MODULE()

namespace {

constexpr const char* kTag = "[patient-zero-panel]";
constexpr int kPollMs = 250;
constexpr int kWideAt = 520;  // px: letter beside the grid from here, above it below

// Isolated-host trial only (tools/scripts/Invoke-M9PanelTrial.ps1): with SB_PANEL_TRIAL set the
// dock is shown at load, vector C is clicked after 5 s and the follow switch after 8 s, and each
// view change is logged. Never set by an installer; without it none of this runs.
bool trial_mode() {
    static const bool on = qEnvironmentVariableIsSet("SB_PANEL_TRIAL");
    return on;
}

using sb::panel::PanelInput;
using sb::panel::PanelView;
using sb::panel::Tone;

// Specimen colours (design canvas). Dark follows OBS's default theme; light its light themes.
struct Colors {
    const char *bg, *ink, *mute, *help, *line, *red, *amber;
};
constexpr Colors kDark{"#141413", "#EDECE6", "#A3A29A", "#C4C3BB", "#3A3A36", "#FF5A4E", "#F0B357"};
constexpr Colors kLight{"#F2F1EC", "#141414", "#55554F", "#45453F", "#CFCEC6", "#C8261D", "#8F5400"};

const char* tone_color(const Colors& c, Tone t) {
    switch (t) {
        case Tone::ink: return c.ink;
        case Tone::red: return c.red;
        case Tone::amber: return c.amber;
        case Tone::mute: break;
    }
    return c.mute;
}

// Per-widget style sheets win over the OBS theme's application style sheet.
QString css(const char* color, int px, bool mono, int weight = 400, double spacing_em = 0.0) {
    return QStringLiteral("color:%1;background:transparent;border:0;font-family:%2;font-size:%3px;"
                          "font-weight:%4;letter-spacing:%5px;")
        .arg(QLatin1String(color))
        .arg(mono ? QStringLiteral("'IBM Plex Mono','Cascadia Mono',Consolas,monospace")
                  : QStringLiteral("Inter,'Segoe UI',sans-serif"))
        .arg(px)
        .arg(weight)
        .arg(spacing_em * px, 0, 'f', 1);
}

void set_css(QWidget* w, const QString& s) {
    if (w->styleSheet() != s) w->setStyleSheet(s);
}

QString q(const std::string& s) { return QString::fromUtf8(s.data(), static_cast<int>(s.size())); }

// Decorative status dot.
class Dot final : public QWidget {
public:
    explicit Dot(QWidget* parent) : QWidget(parent) {
        setFixedSize(8, 8);
        setAttribute(Qt::WA_TransparentForMouseEvents);
    }
    void set(const QColor& c) {
        if (c != color_) {
            color_ = c;
            update();
        }
    }

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        p.setBrush(color_);
        p.drawEllipse(rect());
    }

private:
    QColor color_;
};

// The follow switch: a check box painted as a track and knob, with its label wrapping beside it.
// Stays a QCheckBox so keyboard and screen readers treat it as one.
class Switch final : public QCheckBox {
public:
    explicit Switch(const QString& text, QWidget* parent) : QCheckBox(text, parent) {
        QSizePolicy sp(QSizePolicy::Preferred, QSizePolicy::Preferred);
        sp.setHeightForWidth(true);
        setSizePolicy(sp);
        setCursor(Qt::PointingHandCursor);
    }
    void set_colors(const Colors& c) {
        colors_ = &c;
        update();
    }
    bool hasHeightForWidth() const override { return true; }
    int heightForWidth(int w) const override {
        const QFontMetrics fm(font());
        const int text_h = fm.boundingRect(QRect(0, 0, std::max(1, w - kTextX), 10000), Qt::TextWordWrap, text()).height();
        return std::max(44, text_h + 12);
    }
    QSize sizeHint() const override {
        const QFontMetrics fm(font());
        return {kTextX + fm.horizontalAdvance(text()), 44};
    }
    QSize minimumSizeHint() const override { return {kTextX + 120, 44}; }

protected:
    bool hitButton(const QPoint& pos) const override { return rect().contains(pos); }
    void paintEvent(QPaintEvent*) override {
        const Colors& c = *colors_;
        const bool on = isChecked();
        const bool enabled = isEnabled();
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QRectF track(0.5, (height() - 20) / 2.0 + 0.5, 35, 19);
        if (hasFocus()) {
            p.setPen(QPen(QColor(c.red), 2));
            p.setBrush(Qt::NoBrush);
            p.drawRoundedRect(track.adjusted(-3, -3, 3, 3), 12, 12);
        }
        const QColor line = on ? QColor(c.red) : QColor(enabled ? c.mute : c.line);
        p.setPen(QPen(line, 1));
        p.setBrush(on ? QColor(c.red) : QColor(Qt::transparent));
        p.drawRoundedRect(track, 9.5, 9.5);
        p.setPen(Qt::NoPen);
        p.setBrush(on ? QColor(c.bg) : line);
        const qreal kx = on ? track.right() - 3 - 12 : track.left() + 3;
        p.drawEllipse(QRectF(kx, track.center().y() - 6, 12, 12));
        p.setPen(QColor(enabled ? c.ink : c.mute));
        p.drawText(QRect(kTextX, 0, width() - kTextX, height()), Qt::AlignVCenter | Qt::AlignLeft | Qt::TextWordWrap,
                   text());
    }

private:
    static constexpr int kTextX = 48;
    const Colors* colors_ = &kDark;
};

class Panel final : public QWidget {
public:
    Panel() {
        setObjectName(QStringLiteral("pzPanel"));
        setAttribute(Qt::WA_StyledBackground);
        setMinimumWidth(280);

        auto* root = new QVBoxLayout(this);
        root->setContentsMargins(20, 18, 20, 16);
        root->setSpacing(14);

        // Header: mark, product name, source picker (only with two or more sources).
        auto* header = new QHBoxLayout();
        header->setSpacing(10);
        mark_ = new QLabel(this);
        mark_->setTextFormat(Qt::PlainText);
        mark_->setText(QStringLiteral("\u25CF"));
        name_ = new QLabel(QStringLiteral("PATIENT ZERO"), this);
        kind_ = new QLabel(QStringLiteral("OBS AUDIO SOURCE"), this);
        sources_ = new QComboBox(this);
        sources_->setAccessibleName(QStringLiteral("Patient Zero source"));
        sources_->hide();
        header->addWidget(mark_);
        header->addWidget(name_);
        header->addStretch(1);
        header->addWidget(kind_);
        header->addWidget(sources_);
        root->addLayout(header);

        rule_ = new QWidget(this);
        rule_->setFixedHeight(1);
        rule_->setAttribute(Qt::WA_StyledBackground);
        root->addWidget(rule_);

        // Body: letter and message beside (wide) or above (narrow) the 3x3 grid.
        body_ = new QBoxLayout(QBoxLayout::TopToBottom);
        body_->setSpacing(18);
        auto* left = new QVBoxLayout();
        left->setSpacing(6);
        auto* listen = new QHBoxLayout();
        listen->setSpacing(8);
        listening_ = new QLabel(QStringLiteral("LISTENING ON"), this);
        tag_ = new QLabel(this);
        listen->addWidget(listening_);
        listen->addWidget(tag_);
        listen->addStretch(1);
        left->addLayout(listen);
        big_ = new QLabel(this);
        big_->setAccessibleName(QStringLiteral("Output vector"));
        left->addWidget(big_);
        message_ = new QLabel(this);
        message_->setWordWrap(true);
        message_->setTextFormat(Qt::PlainText);
        left->addWidget(message_);
        left->addStretch(1);
        body_->addLayout(left, 0);

        auto* grid = new QGridLayout();
        grid->setSpacing(8);
        for (int i = 0; i < 9; ++i) {
            auto* b = new QPushButton(QString::fromLatin1(sb::panel::vector_name(static_cast<std::uint32_t>(i))), this);
            b->setCheckable(true);
            b->setMinimumHeight(48);
            b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
            b->setAccessibleName(i == 0 ? QStringLiteral("Off") : QStringLiteral("Output vector %1").arg(b->text()));
            connect(b, &QPushButton::clicked, this, [this, i] { write_route(static_cast<std::uint32_t>(i)); });
            grid->addWidget(b, i / 3, i % 3);
            buttons_[static_cast<std::size_t>(i)] = b;
        }
        body_->addLayout(grid, 1);
        root->addLayout(body_, 1);

        // Follow strip (M8 transport follow).
        follow_rule_ = new QWidget(this);
        follow_rule_->setFixedHeight(1);
        follow_rule_->setAttribute(Qt::WA_StyledBackground);
        root->addWidget(follow_rule_);
        switch_ = new Switch(QStringLiteral("Start and stop OBS recording with the Cubase transport"), this);
        connect(switch_, &QCheckBox::clicked, this, [this](bool on) { write_follow(on); });
        root->addWidget(switch_);
        // R8: under the follow switch, indented to its label.
        split_box_ = new QBoxLayout(QBoxLayout::TopToBottom);
        split_box_->setContentsMargins(48, 0, 0, 0);
        split_box_->setSpacing(4);
        split_ = new Switch(QStringLiteral("New file each time Cubase plays"), this);
        connect(split_, &QCheckBox::clicked, this, [this](bool on) { write_split(on); });
        split_note_ = new QLabel(this);
        split_note_->setWordWrap(true);
        split_box_->addWidget(split_);
        split_box_->addWidget(split_note_);
        root->addLayout(split_box_);
        readouts_ = new QBoxLayout(QBoxLayout::TopToBottom);
        readouts_->setContentsMargins(48, 0, 0, 0);
        readouts_->setSpacing(6);
        hint_ = new QLabel(this);
        hint_->setWordWrap(true);
        cubase_key_ = new QLabel(QStringLiteral("CUBASE"), this);
        cubase_ = new QLabel(this);
        obs_key_ = new QLabel(QStringLiteral("OBS"), this);
        rec_dot_ = new Dot(this);
        rec_ = new QLabel(this);
        rec_->setWordWrap(true);
        auto* cubase_row = new QHBoxLayout();
        cubase_row->setSpacing(8);
        cubase_row->addWidget(cubase_key_);
        cubase_row->addWidget(cubase_);
        cubase_row->addStretch(1);
        auto* obs_row = new QHBoxLayout();
        obs_row->setSpacing(8);
        obs_row->addWidget(obs_key_);
        obs_row->addWidget(rec_dot_);
        obs_row->addWidget(rec_, 1);
        readouts_->addWidget(hint_);
        readouts_->addLayout(cubase_row);
        readouts_->addLayout(obs_row, 2);
        root->addLayout(readouts_);

        // Status line.
        status_rule_ = new QWidget(this);
        status_rule_->setFixedHeight(1);
        status_rule_->setAttribute(Qt::WA_StyledBackground);
        root->addWidget(status_rule_);
        status_box_ = new QBoxLayout(QBoxLayout::TopToBottom);
        status_box_->setSpacing(6);
        auto* status = new QHBoxLayout();
        status->setSpacing(10);
        status_dot_ = new Dot(this);
        status_ = new QLabel(this);
        status_->setAccessibleName(QStringLiteral("Status"));
        stats_ = new QLabel(this);
        stats_->setWordWrap(true);
        status->addWidget(status_dot_);
        status->addWidget(status_);
        status->addStretch(1);
        status_box_->addLayout(status);
        status_box_->addWidget(stats_, 1);
        root->addLayout(status_box_);

        connect(sources_, &QComboBox::activated, this, [this](int index) {
            uuid_ = sources_->itemData(index).toString().toStdString();
            refresh();
        });
        connect(&timer_, &QTimer::timeout, this, [this] { refresh(); });
        timer_.start(kPollMs);
        trial_clock_.start();
        restyle();
    }

    void stop() {
        stopped_ = true;
        timer_.stop();
    }

protected:
    void showEvent(QShowEvent* e) override {
        QWidget::showEvent(e);
        refresh();
    }
    void resizeEvent(QResizeEvent* e) override {
        QWidget::resizeEvent(e);
        const bool wide = e->size().width() >= kWideAt;
        if (wide != wide_) {
            wide_ = wide;
            const auto dir = wide ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom;
            body_->setDirection(dir);
            readouts_->setDirection(dir);
            status_box_->setDirection(dir);
            stats_->setAlignment((wide ? Qt::AlignRight : Qt::AlignLeft) | Qt::AlignVCenter);
            restyle();
        }
    }

private:
    struct Entry {
        std::string uuid, name;
        bool active = false;
    };

    static std::vector<Entry> list_sources() {
        std::vector<Entry> out;
        obs_enum_sources(
            [](void* param, obs_source_t* s) {
                const char* id = obs_source_get_id(s);
                if (id && std::string(id) == SB_OBS_SOURCE_ID) {
                    const char* uuid = obs_source_get_uuid(s);
                    const char* name = obs_source_get_name(s);
                    static_cast<std::vector<Entry>*>(param)->push_back(
                        {uuid ? uuid : "", name ? name : "", obs_source_active(s)});
                }
                return true;
            },
            &out);
        // Sources showing in Program first, then by name.
        std::stable_sort(out.begin(), out.end(), [](const Entry& a, const Entry& b) {
            return a.active != b.active ? a.active : a.name < b.name;
        });
        return out;
    }

    void update_picker(const std::vector<Entry>& list) {
        bool same = static_cast<int>(list.size()) == sources_->count();
        for (std::size_t i = 0; same && i < list.size(); ++i) {
            same = sources_->itemData(static_cast<int>(i)).toString().toStdString() == list[i].uuid &&
                   sources_->itemText(static_cast<int>(i)) == QString::fromStdString(list[i].name);
        }
        if (!same) {
            const QSignalBlocker block(sources_);
            sources_->clear();
            for (const Entry& e : list) sources_->addItem(QString::fromStdString(e.name), QString::fromStdString(e.uuid));
        }
        const bool pick = list.size() > 1;
        sources_->setVisible(pick);
        kind_->setVisible(!pick);
        const bool known = std::any_of(list.begin(), list.end(), [this](const Entry& e) { return e.uuid == uuid_; });
        if (!known) uuid_ = list.empty() ? std::string() : list.front().uuid;
        const int index = sources_->findData(QString::fromStdString(uuid_));
        if (index >= 0 && index != sources_->currentIndex()) {
            const QSignalBlocker block(sources_);
            sources_->setCurrentIndex(index);
        }
    }

    static PanelInput read(obs_source_t* s) {
        PanelInput in;
        calldata_t cd;
        calldata_init(&cd);
        if (proc_handler_call(obs_source_get_proc_handler(s), "patient_zero_status", &cd)) {
            in.status = sb::panel::parse_status(calldata_string(&cd, "status"));
            in.input_rate = static_cast<std::uint32_t>(calldata_int(&cd, "input_rate"));
            in.buffered_frames = static_cast<std::uint32_t>(calldata_int(&cd, "buffered"));
            in.correction_ppm = calldata_float(&cd, "correction_ppm");
            in.gaps = static_cast<std::uint64_t>(calldata_int(&cd, "gaps"));
        } else {
            in.status = sb::panel::Status::unknown;
        }
        calldata_free(&cd);

        obs_data_t* settings = obs_source_get_settings(s);
        const long long route = settings ? obs_data_get_int(settings, SB_OBS_SETTING_ROUTE) : 0;
        in.route = route >= 0 && route <= 8 ? static_cast<std::uint32_t>(route) : 0u;
        obs_data_release(settings);

        obs_audio_info oai{};
        if (obs_get_audio_info(&oai)) {
            in.host_rate = oai.samples_per_sec;
            in.host_channels = static_cast<std::uint32_t>(get_audio_channels(oai.speakers));
        }

        calldata_init(&cd);
        if (proc_handler_call(obs_source_get_proc_handler(s), "patient_zero_transport", &cd)) {
            const long long st = calldata_int(&cd, "state");
            in.transport = st >= 0 && st <= 2 ? static_cast<std::uint8_t>(st) : 0;
            in.follow_on = calldata_bool(&cd, "follow");
            bool split = false;
            in.split_supported = calldata_get_bool(&cd, "split", &split);  // absent before R8
            in.split_on = split;
        }
        calldata_free(&cd);

        proc_handler_t* global = obs_get_proc_handler();
        calldata_init(&cd);
        in.companion_present = proc_handler_call(global, SB_OBS_FOLLOW_PRESENT_PROC, &cd) && calldata_bool(&cd, "present");
        calldata_free(&cd);
        calldata_init(&cd);
        if (in.companion_present && proc_handler_call(global, SB_OBS_FOLLOW_STATE_PROC, &cd)) {
            in.companion_state = true;
            in.owned = calldata_bool(&cd, "owned");
            in.start_pending = calldata_bool(&cd, "start_pending");
            in.stop_pending = calldata_bool(&cd, "stop_pending");
            in.blocked = calldata_bool(&cd, "blocked");
            in.conflict = calldata_bool(&cd, "conflict");
            in.holding_unknown = calldata_bool(&cd, "holding_unknown");
            in.stop_hold_left_ms = static_cast<std::uint32_t>(calldata_int(&cd, "stop_hold_left_ms"));
        }
        calldata_free(&cd);
        in.recording = obs_frontend_recording_active();
        in.obs_split_ready = obs_split_ready();
        return in;
    }

    // R8: obs_frontend_recording_split_file works only with Advanced output, standard (not custom
    // FFmpeg) recording and automatic file splitting set to "Only split manually".
    static bool obs_split_ready() {
        config_t* cfg = obs_frontend_get_profile_config();
        if (!cfg) return false;
        auto is = [cfg](const char* section, const char* key, const char* want) {
            const char* v = config_get_string(cfg, section, key);
            return v && std::strcmp(v, want) == 0;
        };
        return is("Output", "Mode", "Advanced") && is("AdvOut", "RecType", "Standard") &&
               config_get_bool(cfg, "AdvOut", "RecSplitFile") && is("AdvOut", "RecSplitFileType", "Manual");
    }

    void refresh() {
        if (stopped_ || !isVisible()) return;
        try {
            const bool dark = palette().color(QPalette::Window).lightness() < 128;
            if (dark != dark_) {
                dark_ = dark;
                restyle();
            }
            update_picker(list_sources());
            PanelInput in;
            if (!uuid_.empty()) {
                if (obs_source_t* s = obs_get_source_by_uuid(uuid_.c_str())) {
                    in = read(s);
                    obs_source_release(s);
                }
            }
            apply(sb::panel::make_view(in));
            if (trial_mode()) trial_step();
        } catch (const std::exception&) {
            // A failed refresh leaves the last view; the next tick tries again.
        }
    }

    void with_source(void (*fn)(obs_source_t*, obs_data_t*), obs_data_t* settings) {
        if (uuid_.empty()) return;
        if (obs_source_t* s = obs_get_source_by_uuid(uuid_.c_str())) {
            fn(s, settings);
            obs_source_release(s);
        }
    }

    void write_route(std::uint32_t route) {
        obs_data_t* d = obs_data_create();
        obs_data_set_int(d, SB_OBS_SETTING_ROUTE, route);
        with_source(obs_source_update, d);
        obs_data_release(d);
        refresh();
    }

    void write_follow(bool on) {
        obs_data_t* d = obs_data_create();
        obs_data_set_bool(d, SB_OBS_SETTING_FOLLOW, on);
        with_source(obs_source_update, d);
        obs_data_release(d);
        refresh();
    }

    void write_split(bool on) {
        obs_data_t* d = obs_data_create();
        obs_data_set_bool(d, SB_OBS_SETTING_FOLLOW_SPLIT, on);
        with_source(obs_source_update, d);
        obs_data_release(d);
        refresh();
    }

    const Colors& colors() const { return dark_ ? kDark : kLight; }

    void trial_step() {
        const qint64 ms = trial_clock_.elapsed();
        if (trial_stage_ == 0 && ms >= 5000 && buttons_[3]->isEnabled()) {
            trial_stage_ = 1;
            blog(LOG_INFO, "%s trial: click C", kTag);
            buttons_[3]->click();
        } else if (trial_stage_ == 1 && ms >= 8000 && switch_->isEnabled()) {
            trial_stage_ = 2;
            blog(LOG_INFO, "%s trial: click follow", kTag);
            switch_->click();
        }
    }

    void trial_log(const PanelView& v) {
        if (have_view_ && v.status_label == view_.status_label && v.rec == view_.rec && v.cubase == view_.cubase &&
            v.big == view_.big && v.switch_on == view_.switch_on && v.switch_enabled == view_.switch_enabled &&
            v.split_on == view_.split_on && v.split_enabled == view_.split_enabled && v.split_note == view_.split_note)
            return;
        // Countdown text changes every tick; log only its first appearance.
        if (have_view_ && v.rec.rfind("REC \u00B7 STOPS IN", 0) == 0 && view_.rec.rfind("REC \u00B7 STOPS IN", 0) == 0 &&
            v.status_label == view_.status_label && v.cubase == view_.cubase)
            return;
        blog(LOG_INFO, "%s trial view: big=%s status=%s switch=%s%s cubase=%s rec=%s split=%s%s%s", kTag, v.big.c_str(),
             v.status_label.c_str(), v.switch_enabled ? "" : "disabled-", v.switch_on ? "on" : "off", v.cubase.c_str(),
             v.rec.c_str(), !v.split_visible ? "hidden" : v.split_enabled ? "" : "disabled-",
             v.split_visible ? (v.split_on ? "on" : "off") : "", v.split_note.empty() ? "" : " (obs not set up)");
        // SB_PANEL_TRIAL=<existing folder>: also save what the panel looked like (after this paint).
        const QString dir = qEnvironmentVariable("SB_PANEL_TRIAL");
        if (QDir(dir).exists()) {
            const QString file = QDir(dir).filePath(QStringLiteral("view-%1.png").arg(++trial_shots_, 2, 10, QLatin1Char('0')));
            QTimer::singleShot(100, this, [this, file] { grab().save(file); });
        }
    }

    // Fixed styling; per-state colours are set in apply().
    void restyle() {
        const Colors& c = colors();
        setStyleSheet(QStringLiteral("#pzPanel{background:%1;}").arg(QLatin1String(c.bg)));
        for (QWidget* r : {rule_, follow_rule_, status_rule_})
            r->setStyleSheet(QStringLiteral("background:%1;").arg(QLatin1String(r == rule_ ? c.ink : c.line)));
        set_css(mark_, css(c.red, 14, false));
        set_css(name_, css(c.ink, 13, true, 600, 0.2));
        set_css(kind_, css(c.mute, 12, true));
        sources_->setStyleSheet(QString());  // keep the OBS theme's combo box
        set_css(listening_, css(c.mute, 11, true, 400, 0.16));
        set_css(cubase_key_, css(c.mute, 11, true, 400, 0.08));
        set_css(obs_key_, css(c.mute, 11, true, 400, 0.08));
        set_css(hint_, css(c.mute, 11, true, 400, 0.08));
        obs_key_->setMinimumWidth(cubase_key_->sizeHint().width());  // values line up when stacked
        QFont f(QStringLiteral("Inter"));
        f.setFamilies({QStringLiteral("Inter"), QStringLiteral("Segoe UI")});
        f.setPixelSize(13);
        switch_->setFont(f);
        switch_->set_colors(c);
        split_->setFont(f);
        split_->set_colors(c);
        have_view_ = false;  // repaint every state colour
        refresh();
    }

    void apply(const PanelView& v) {
        if (trial_mode()) trial_log(v);
        const Colors& c = colors();
        const bool all = !have_view_;
        // Receiver area.
        set_css(big_, css(tone_color(c, v.big_tone), wide_ ? 140 : 104, false, 600) +
                          (v.big_struck ? QStringLiteral("text-decoration:line-through;") : QString()));
        if (all || v.big != view_.big) big_->setText(q(v.big));
        tag_->setVisible(!v.tag.empty());
        if (!v.tag.empty()) {
            const char* t = tone_color(c, v.status_tone);
            set_css(tag_, css(t, 10, true, 400, 0.12) +
                              QStringLiteral("border:1px solid %1;border-radius:2px;padding:1px 5px;").arg(QLatin1String(t)));
            tag_->setText(q(v.tag));
        }
        set_css(message_, css(c.help, 13, false));
        if (all || v.message != view_.message) message_->setText(q(v.message));
        for (std::size_t i = 0; i < buttons_.size(); ++i) {
            QPushButton* b = buttons_[i];
            const bool sel = v.selected == i;
            b->setEnabled(v.grid_enabled);
            if (b->isChecked() != sel) b->setChecked(sel);
            set_css(b, QStringLiteral("QPushButton{color:%1;background:%2;border:1px solid %3;border-radius:2px;"
                                      "font-family:Inter,'Segoe UI',sans-serif;font-size:18px;font-weight:500;}"
                                      "QPushButton:focus{border:2px solid %4;}"
                                      "QPushButton:disabled{color:%5;border-color:%5;}")
                           .arg(QLatin1String(sel ? c.bg : c.ink), QLatin1String(sel ? c.ink : "transparent"),
                                QLatin1String(c.ink), QLatin1String(c.red), QLatin1String(c.line)));
        }
        // Follow strip.
        const bool strip = v.switch_enabled || !v.hint.empty();
        follow_rule_->setVisible(strip);
        switch_->setVisible(strip);
        switch_->setEnabled(v.switch_enabled);
        if (switch_->isChecked() != v.switch_on) switch_->setChecked(v.switch_on);
        split_->setVisible(strip && v.split_visible);
        split_->setEnabled(v.split_enabled);
        if (split_->isChecked() != v.split_on) split_->setChecked(v.split_on);
        split_note_->setVisible(!v.split_note.empty());
        set_css(split_note_, css(tone_color(c, v.split_note_tone), 11, true, 400, 0.08));
        split_note_->setText(q(v.split_note));
        hint_->setVisible(!v.hint.empty());
        hint_->setText(q(v.hint));
        const bool readouts = !v.cubase.empty();
        for (QWidget* w : {static_cast<QWidget*>(cubase_key_), static_cast<QWidget*>(cubase_),
                           static_cast<QWidget*>(obs_key_), static_cast<QWidget*>(rec_dot_), static_cast<QWidget*>(rec_)})
            w->setVisible(readouts);
        set_css(cubase_, css(tone_color(c, v.cubase_tone), 11, true, 400, 0.08));
        cubase_->setText(q(v.cubase));
        set_css(rec_, css(tone_color(c, v.rec_tone), 11, true, 400, 0.08));
        rec_->setText(q(v.rec));
        rec_dot_->set(QColor(tone_color(c, v.rec_tone)));
        // Status line.
        status_dot_->set(QColor(tone_color(c, v.status_tone)));
        set_css(status_, css(v.status_tone == Tone::mute ? c.mute : tone_color(c, v.status_tone), 12, true, 400, 0.08));
        status_->setText(q(v.status_label));
        set_css(stats_, css(c.mute, 12, true));
        stats_->setVisible(!v.stats.empty());
        stats_->setText(q(v.stats));
        view_ = v;
        have_view_ = true;
    }

    QTimer timer_;
    QBoxLayout *body_ = nullptr, *readouts_ = nullptr, *status_box_ = nullptr, *split_box_ = nullptr;
    QLabel *mark_ = nullptr, *name_ = nullptr, *kind_ = nullptr, *listening_ = nullptr, *tag_ = nullptr;
    QLabel *big_ = nullptr, *message_ = nullptr, *hint_ = nullptr, *cubase_key_ = nullptr, *cubase_ = nullptr;
    QLabel *obs_key_ = nullptr, *rec_ = nullptr, *status_ = nullptr, *stats_ = nullptr;
    QWidget *rule_ = nullptr, *follow_rule_ = nullptr, *status_rule_ = nullptr;
    QComboBox* sources_ = nullptr;
    Switch* switch_ = nullptr;
    Switch* split_ = nullptr;      // R8
    QLabel* split_note_ = nullptr;
    Dot *rec_dot_ = nullptr, *status_dot_ = nullptr;
    std::array<QPushButton*, 9> buttons_{};
    std::string uuid_;  // selected source; looked up again on every tick
    PanelView view_;
    bool have_view_ = false;
    bool dark_ = true;
    bool wide_ = false;
    bool stopped_ = false;
    QElapsedTimer trial_clock_;
    int trial_stage_ = 0;
    int trial_shots_ = 0;
};

Panel* g_panel = nullptr;  // owned by the OBS dock once added; UI thread only

void on_frontend_event(enum obs_frontend_event ev, void*) {
    if (!g_panel) return;
    if (ev == OBS_FRONTEND_EVENT_SCRIPTING_SHUTDOWN) {
        g_panel->stop();  // scene data is cleared next; stop reading sources first
    } else if (ev == OBS_FRONTEND_EVENT_EXIT) {
        g_panel->stop();
        g_panel = nullptr;
        obs_frontend_remove_dock(SB_OBS_PANEL_DOCK_ID);  // deletes the dock and the panel
    }
}

}  // namespace

extern "C" const char* obs_module_name(void) { return "Patient Zero Panel"; }
extern "C" const char* obs_module_description(void) {
    return "A Patient Zero dock: choose the output vector, see what OBS hears, follow the Cubase transport.";
}

extern "C" bool obs_module_load(void) {
    try {
        auto* panel = new Panel();
        if (!obs_frontend_add_dock_by_id(SB_OBS_PANEL_DOCK_ID, "Patient Zero", panel)) {
            delete panel;
            blog(LOG_WARNING, "%s dock id already used; panel not added", kTag);
            return true;
        }
        g_panel = panel;
        if (trial_mode() && panel->parentWidget()) panel->parentWidget()->show();  // the OBS dock
        obs_frontend_add_event_callback(on_frontend_event, nullptr);
        blog(LOG_INFO, "%s loaded (built against libobs API %d.%d.%d and Qt %s, runtime OBS %s, Qt %s)", kTag,
             LIBOBS_API_MAJOR_VER, LIBOBS_API_MINOR_VER, LIBOBS_API_PATCH_VER, QT_VERSION_STR, obs_get_version_string(),
             qVersion());
        return true;
    } catch (...) {
        blog(LOG_WARNING, "%s could not create the panel", kTag);
        return true;
    }
}

extern "C" void obs_module_unload(void) {
    obs_frontend_remove_event_callback(on_frontend_event, nullptr);
    // Without an EXIT event the dock is deleted with the OBS main window, before modules unload.
    g_panel = nullptr;
    blog(LOG_INFO, "%s unloaded", kTag);
}
