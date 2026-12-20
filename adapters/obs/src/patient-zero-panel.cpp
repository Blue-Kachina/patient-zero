/*
Patient Zero Panel for OBS (Otitis Media)
SPDX-License-Identifier: GPL-2.0-or-later

This program is free software; you can redistribute it and/or modify it under the terms of the
GNU General Public License as published by the Free Software Foundation; either version 2 of the
License, or (at your option) any later version. See LICENSE.

Optional dock module (docs/13, decision R7; list layout docs/14, decision R9). Lists every Patient
Zero source in the Specimen look ("Ledger": one expanding row per source) and holds the OBS-wide
recording settings in a popover under a gear. It reads only public interfaces: the source's
patient_zero_status and patient_zero_transport procs, the companion's patient_zero_follow_present,
_state and _settings_get procs and the frontend recording state. It writes "route" through
obs_source_update (the path the Properties dialog uses) and the two recording settings through the
companion's patient_zero_follow_settings_set. patient-zero-obs never links Qt; this module does.

Threads: everything runs on the OBS UI thread (module load, frontend events, a 250 ms QTimer).
No source pointer is kept between ticks: rows are keyed by source UUID and looked up again.
The dock is removed on OBS_FRONTEND_EVENT_EXIT, after OBS has saved the dock layout and before the
frontend API goes away (OBSBasic::closeEvent in OBS 31.1.1).
*/
#include <media-io/audio-io.h>
#include <obs-frontend-api.h>
#include <obs-module.h>
#include <util/config-file.h>

#include <QAbstractButton>
#include <QBoxLayout>
#include <QCheckBox>
#include <QDir>
#include <QElapsedTimer>
#include <QFontMetrics>
#include <QFrame>
#include <QGridLayout>
#include <QHideEvent>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QResizeEvent>
#include <QScreen>
#include <QScrollArea>
#include <QShowEvent>
#include <QTimer>
#include <QToolButton>
#include <QWidget>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <exception>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "patient-zero-source.hpp"
#include "sb/panel_model.hpp"

OBS_DECLARE_MODULE()

namespace {

constexpr const char* kTag = "[patient-zero-panel]";
constexpr int kPollMs = 250;
constexpr int kNarrowBelow = 360;  // px: the open row drops its indent and the vector strip wraps
constexpr int kRowIndent = 56;     // letter box (44) + gap (12)

// Isolated-host trial only (tools/scripts/Invoke-M9PanelTrial.ps1): with SB_PANEL_TRIAL set the
// dock is shown at load; after 5 s the first row is opened and vector C clicked in it; after 8 s
// the follow switch is clicked through the settings popover. Each view change is logged. Never set
// by an installer; without it none of this runs.
bool trial_mode() {
    static const bool on = qEnvironmentVariableIsSet("SB_PANEL_TRIAL");
    return on;
}

using sb::panel::GlobalInput;
using sb::panel::ListView;
using sb::panel::RowView;
using sb::panel::SettingsView;
using sb::panel::SourceInput;
using sb::panel::Tone;

// Specimen colours (design canvas). Dark follows OBS's default theme; light its light themes.
// `open` is the ground of the open row (canvas "A · Ledger").
struct Colors {
    const char *bg, *ink, *mute, *help, *line, *red, *amber, *open;
};
constexpr Colors kDark{"#141413", "#EDECE6", "#A3A29A", "#C4C3BB", "#3A3A36", "#FF5A4E", "#F0B357", "#1C1C1A"};
constexpr Colors kLight{"#F2F1EC", "#141414", "#55554F", "#45453F", "#CFCEC6", "#C8261D", "#8F5400", "#E7E6E0"};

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

// A settings switch: a check box painted as a track and knob, with its label wrapping beside it.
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

QFont inter(int px, int weight = 400) {
    QFont f(QStringLiteral("Inter"));
    f.setFamilies({QStringLiteral("Inter"), QStringLiteral("Segoe UI")});
    f.setPixelSize(px);
    f.setWeight(static_cast<QFont::Weight>(weight));
    return f;
}
QFont mono(int px) {
    QFont f(QStringLiteral("IBM Plex Mono"));
    f.setFamilies({QStringLiteral("IBM Plex Mono"), QStringLiteral("Cascadia Mono"), QStringLiteral("Consolas")});
    f.setPixelSize(px);
    f.setLetterSpacing(QFont::AbsoluteSpacing, 0.08 * px);
    return f;
}

// The 44 x 44 gear that opens the settings popover; a red dot while recording follows Cubase.
// Checkable, so its pressed state reads as "expanded" to screen readers.
class GearButton final : public QToolButton {
public:
    explicit GearButton(QWidget* parent) : QToolButton(parent) {
        setFixedSize(44, 44);
        setCheckable(true);
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::StrongFocus);
        setAccessibleName(QStringLiteral("Recording settings for all sources"));
    }
    void set(const Colors& c, bool dot) {
        if (colors_ == &c && dot_ == dot) return;
        colors_ = &c;
        dot_ = dot;
        update();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        const Colors& c = *colors_;
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QRectF box = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        p.setPen(QPen(QColor(hasFocus() ? c.red : (isChecked() ? c.ink : c.line)), hasFocus() ? 2 : 1));
        p.setBrush(isChecked() ? QColor(c.open) : QColor(Qt::transparent));
        p.drawRoundedRect(box, 2, 2);
        // Gear: a ring with eight teeth.
        const QPointF m = box.center();
        p.setPen(QPen(QColor(c.ink), 2, Qt::SolidLine, Qt::FlatCap));
        for (int i = 0; i < 8; ++i) {
            p.save();
            p.translate(m);
            p.rotate(45.0 * i);
            p.drawLine(QPointF(0, -7.5), QPointF(0, -10.5));
            p.restore();
        }
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(m, 6.5, 6.5);
        p.drawEllipse(m, 2.5, 2.5);
        if (dot_) {
            p.setPen(Qt::NoPen);
            p.setBrush(QColor(c.red));
            p.drawEllipse(QRectF(width() - 11, 5, 6, 6));
        }
    }

private:
    const Colors* colors_ = &kDark;
    bool dot_ = false;
};

// The popover under the gear: heading, the two OBS-wide switches and one help line.
class SettingsPopover final : public QFrame {
public:
    explicit SettingsPopover(QWidget* parent) : QFrame(parent, Qt::Popup) {
        setObjectName(QStringLiteral("pzPopover"));
        setAttribute(Qt::WA_StyledBackground);
        auto* box = new QVBoxLayout(this);
        box->setContentsMargins(16, 14, 16, 14);
        box->setSpacing(6);
        heading_ = new QLabel(QStringLiteral("RECORDING \u00B7 ALL SOURCES"), this);
        follow_ = new Switch(QStringLiteral("Start and stop OBS recording with the Cubase transport"), this);
        split_ = new Switch(QStringLiteral("New file each time Cubase plays"), this);
        help_ = new QLabel(this);
        help_->setWordWrap(true);
        help_->setTextFormat(Qt::PlainText);
        box->addWidget(heading_);
        box->addWidget(follow_);
        box->addWidget(split_);
        box->addWidget(help_);
    }
    Switch* follow() const { return follow_; }
    Switch* split() const { return split_; }
    QLabel* help() const { return help_; }
    void restyle(const Colors& c) {
        setStyleSheet(QStringLiteral("#pzPopover{background:%1;border:1px solid %2;border-radius:2px;}")
                          .arg(QLatin1String(c.bg), QLatin1String(c.ink)));
        set_css(heading_, css(c.mute, 11, true, 400, 0.16));
        for (Switch* s : {follow_, split_}) {
            s->setFont(inter(13));
            s->set_colors(c);
        }
    }
    std::function<void()> on_hidden;

protected:
    void showEvent(QShowEvent* e) override {
        QFrame::showEvent(e);
        if (follow_->isEnabled()) follow_->setFocus(Qt::PopupFocusReason);
    }
    void hideEvent(QHideEvent* e) override {
        QFrame::hideEvent(e);
        if (on_hidden) on_hidden();
    }

private:
    QLabel* heading_ = nullptr;
    QLabel* help_ = nullptr;
    Switch* follow_ = nullptr;
    Switch* split_ = nullptr;
};

// A row's header: letter box, elided name, status dot and label, chevron. 64 px.
class RowHeader final : public QAbstractButton {
public:
    explicit RowHeader(QWidget* parent) : QAbstractButton(parent) {
        setCheckable(true);  // checked = the row is open
        setFixedHeight(64);
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::StrongFocus);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }
    void set(const Colors& c, const QString& name, const RowView& v) {
        colors_ = &c;
        name_ = name;
        view_ = v;
        const QString vector = v.selected ? QStringLiteral("vector %1").arg(q(v.letter)) : QStringLiteral("vector off");
        setAccessibleName(QStringLiteral("%1, %2, %3").arg(name, vector, q(v.status_label).toLower()));
        update();
    }
    QSize sizeHint() const override { return {240, 64}; }

protected:
    void paintEvent(QPaintEvent*) override {
        const Colors& c = *colors_;
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        // Letter box: red outline while the source hears audio.
        const QRectF box(0.5, 10.5, 43, 43);
        p.setPen(QPen(QColor(view_.hearing ? c.red : c.line), 1));
        p.setBrush(Qt::NoBrush);
        p.drawRect(box);
        p.setFont(inter(26, 600));
        p.setPen(QColor(tone_color(c, view_.letter_tone)));
        p.drawText(box, Qt::AlignCenter, q(view_.letter));
        if (view_.struck) {
            p.setPen(QPen(QColor(c.mute), 2));
            p.drawLine(QPointF(box.left() + 9, box.center().y()), QPointF(box.right() - 9, box.center().y()));
        }
        // Name, then the status dot and label.
        const int x = kRowIndent;
        const int right = width() - 28;
        const int span = std::max(0, right - x);
        p.setFont(inter(14));
        p.setPen(QColor(c.ink));
        const QFontMetrics fm(p.font());
        p.drawText(QRect(x, 12, span, 20), Qt::AlignLeft | Qt::AlignVCenter, fm.elidedText(name_, Qt::ElideRight, span));
        const QColor tone(view_.status_tone == Tone::mute ? c.mute : tone_color(c, view_.status_tone));
        p.setPen(Qt::NoPen);
        p.setBrush(tone);
        p.drawEllipse(QRectF(x, 40, 6, 6));
        p.setFont(mono(11));
        p.setPen(tone);
        QString label = q(view_.status_label);
        if (!view_.tag.empty() && view_.tag != view_.status_label) label += QStringLiteral(" \u00B7 ") + q(view_.tag);
        const QFontMetrics mm(p.font());
        const int lx = x + 12;
        const int lspan = std::max(0, right - lx);
        p.drawText(QRect(lx, 34, lspan, 18), Qt::AlignLeft | Qt::AlignVCenter, mm.elidedText(label, Qt::ElideRight, lspan));
        if (view_.followed) {
            const int used = std::min(mm.horizontalAdvance(label), lspan);
            const QString f = QStringLiteral(" \u00B7 FOLLOWED");
            if (used + mm.horizontalAdvance(f) <= lspan) {
                p.setPen(QColor(c.ink));
                p.drawText(QRect(lx + used, 34, lspan - used, 18), Qt::AlignLeft | Qt::AlignVCenter, f);
            }
        }
        // Chevron: down when closed, up when open.
        p.setPen(QPen(QColor(c.mute), 1.5));
        const qreal cx = width() - 12, cy = 32;
        const qreal d = isChecked() ? -2.5 : 2.5;
        p.drawLine(QPointF(cx - 5, cy - d), QPointF(cx, cy + d));
        p.drawLine(QPointF(cx, cy + d), QPointF(cx + 5, cy - d));
        if (hasFocus()) {
            p.setPen(QPen(QColor(c.red), 2));
            p.setBrush(Qt::NoBrush);
            p.drawRect(QRectF(rect()).adjusted(1, 1, -1, -1));
        }
    }

private:
    const Colors* colors_ = &kDark;
    QString name_;
    RowView view_;
};

// One source: header plus, while open, the message, the nine vector buttons and the stats line.
class SourceRow final : public QWidget {
public:
    SourceRow(const std::string& uuid, QWidget* parent) : QWidget(parent), uuid_(uuid) {
        setAttribute(Qt::WA_StyledBackground);
        setObjectName(QStringLiteral("pzRow"));
        auto* box = new QVBoxLayout(this);
        box->setContentsMargins(8, 0, 8, 0);
        box->setSpacing(0);
        header_ = new RowHeader(this);
        box->addWidget(header_);
        body_ = new QWidget(this);
        body_box_ = new QVBoxLayout(body_);
        body_box_->setContentsMargins(kRowIndent, 0, 0, 14);
        body_box_->setSpacing(10);
        message_ = new QLabel(body_);
        message_->setWordWrap(true);
        message_->setTextFormat(Qt::PlainText);
        body_box_->addWidget(message_);
        grid_ = new QGridLayout();
        grid_->setSpacing(6);
        for (int i = 0; i < 9; ++i) {
            const QString text = i == 0 ? QStringLiteral("\u2013")
                                        : QString::fromLatin1(sb::panel::vector_name(static_cast<std::uint32_t>(i)));
            auto* btn = new QPushButton(text, body_);
            btn->setCheckable(true);
            btn->setMinimumHeight(36);
            btn->setMinimumWidth(32);
            btn->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
            btn->setAccessibleName(i == 0 ? QStringLiteral("Off") : QStringLiteral("Output vector %1").arg(text));
            buttons_[static_cast<std::size_t>(i)] = btn;
        }
        body_box_->addLayout(grid_);
        stats_ = new QLabel(body_);
        stats_->setWordWrap(true);
        body_box_->addWidget(stats_);
        box->addWidget(body_);
        body_->hide();
        place_buttons();
    }
    const std::string& uuid() const { return uuid_; }
    RowHeader* header() const { return header_; }
    QPushButton* button(int i) const { return buttons_[static_cast<std::size_t>(i)]; }
    bool is_open() const { return header_->isChecked(); }
    void set_open(bool open) {
        if (header_->isChecked() != open) header_->setChecked(open);
        if (body_->isVisible() != open) body_->setVisible(open);
        ground();
    }
    void set_narrow(bool narrow) {
        if (narrow == narrow_) return;
        narrow_ = narrow;
        body_box_->setContentsMargins(narrow ? 0 : kRowIndent, 0, 0, 14);
        place_buttons();
    }
    void apply(const Colors& c, const QString& name, const RowView& v) {
        colors_ = &c;
        header_->set(c, name, v);
        set_css(message_, css(c.help, 13, false));
        if (message_->text() != q(v.message)) message_->setText(q(v.message));
        for (std::size_t i = 0; i < buttons_.size(); ++i) {
            QPushButton* btn = buttons_[i];
            const bool sel = v.selected == i;
            if (btn->isChecked() != sel) btn->setChecked(sel);
            set_css(btn, QStringLiteral("QPushButton{color:%1;background:%2;border:1px solid %3;border-radius:2px;"
                                        "font-family:Inter,'Segoe UI',sans-serif;font-size:15px;font-weight:500;}"
                                        "QPushButton:focus{border:2px solid %4;}")
                             .arg(QLatin1String(sel ? c.bg : c.ink), QLatin1String(sel ? c.ink : "transparent"),
                                  QLatin1String(c.ink), QLatin1String(c.red)));
        }
        set_css(stats_, css(c.mute, 11, true, 400, 0.08));
        stats_->setVisible(!v.stats.empty());
        if (stats_->text() != q(v.stats)) stats_->setText(q(v.stats));
        ground();
    }

private:
    void place_buttons() {
        for (int i = 0; i < 9; ++i) {
            QPushButton* btn = buttons_[static_cast<std::size_t>(i)];
            grid_->removeWidget(btn);
            if (narrow_) grid_->addWidget(btn, i / 5, i % 5);  // – A B C D / E F G H
            else grid_->addWidget(btn, 0, i);
        }
    }
    void ground() {
        const Colors& c = *colors_;
        set_css(this, QStringLiteral("#pzRow{background:%1;border-bottom:1px solid %2;}")
                          .arg(QLatin1String(is_open() ? c.open : "transparent"), QLatin1String(c.line)));
    }

    std::string uuid_;
    const Colors* colors_ = &kDark;
    RowHeader* header_ = nullptr;
    QWidget* body_ = nullptr;
    QVBoxLayout* body_box_ = nullptr;
    QLabel *message_ = nullptr, *stats_ = nullptr;
    QGridLayout* grid_ = nullptr;
    std::array<QPushButton*, 9> buttons_{};
    bool narrow_ = false;
};

class Panel final : public QWidget {
public:
    Panel() {
        setObjectName(QStringLiteral("pzPanel"));
        setAttribute(Qt::WA_StyledBackground);
        setMinimumWidth(280);

        auto* root = new QVBoxLayout(this);
        root->setContentsMargins(20, 14, 20, 14);
        root->setSpacing(10);

        // Header: mark, wordmark, gear.
        auto* header = new QHBoxLayout();
        header->setSpacing(10);
        mark_ = new QLabel(QStringLiteral("\u25CF"), this);
        mark_->setTextFormat(Qt::PlainText);
        name_ = new QLabel(QStringLiteral("PATIENT ZERO"), this);
        gear_ = new GearButton(this);
        header->addWidget(mark_);
        header->addWidget(name_);
        header->addStretch(1);
        header->addWidget(gear_);
        root->addLayout(header);

        popover_ = new SettingsPopover(this);
        popover_->on_hidden = [this] {
            hidden_at_.start();
            if (gear_->isChecked()) gear_->setChecked(false);
            if (!stopped_) gear_->setFocus(Qt::OtherFocusReason);
        };
        connect(gear_, &QToolButton::clicked, this, [this](bool) { toggle_popover(); });
        connect(popover_->follow(), &QCheckBox::clicked, this,
                [this](bool on) { write_settings(on, popover_->split()->isChecked()); });
        connect(popover_->split(), &QCheckBox::clicked, this,
                [this](bool on) { write_settings(popover_->follow()->isChecked(), on); });

        // Rule and count line.
        rule_ = new QWidget(this);
        rule_->setFixedHeight(1);
        rule_->setAttribute(Qt::WA_StyledBackground);
        root->addWidget(rule_);
        auto* counts = new QHBoxLayout();
        count_ = new QLabel(this);
        hearing_ = new QLabel(this);
        counts->addWidget(count_);
        counts->addStretch(1);
        counts->addWidget(hearing_);
        root->addLayout(counts);

        // List.
        scroll_ = new QScrollArea(this);
        scroll_->setWidgetResizable(true);
        scroll_->setFrameShape(QFrame::NoFrame);
        scroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        list_ = new QWidget(scroll_);
        list_->setObjectName(QStringLiteral("pzList"));
        list_box_ = new QVBoxLayout(list_);
        list_box_->setContentsMargins(0, 0, 0, 0);
        list_box_->setSpacing(0);
        empty_ = new QLabel(list_);
        empty_->setWordWrap(true);
        empty_->setTextFormat(Qt::PlainText);
        list_box_->addWidget(empty_);
        list_box_->addStretch(1);
        scroll_->setWidget(list_);
        root->addWidget(scroll_, 1);

        // Footer: CUBASE and OBS readouts.
        footer_rule_ = new QWidget(this);
        footer_rule_->setFixedHeight(1);
        footer_rule_->setAttribute(Qt::WA_StyledBackground);
        root->addWidget(footer_rule_);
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
        root->addLayout(cubase_row);
        root->addLayout(obs_row);

        connect(&timer_, &QTimer::timeout, this, [this] { refresh(); });
        timer_.start(kPollMs);
        trial_clock_.start();
        restyle();
    }

    void stop() {
        stopped_ = true;
        timer_.stop();
        if (popover_->isVisible()) popover_->hide();
    }

protected:
    void showEvent(QShowEvent* e) override {
        QWidget::showEvent(e);
        refresh();
    }
    void resizeEvent(QResizeEvent* e) override {
        QWidget::resizeEvent(e);
        const bool narrow = e->size().width() < kNarrowBelow;
        if (narrow != narrow_) {
            narrow_ = narrow;
            for (auto& r : rows_) r.second->set_narrow(narrow_);
        }
        if (popover_->isVisible()) place_popover();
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

    // One source's receiver part, plus its transport (0 unknown, 1 stopped, 2 playing).
    static SourceInput read_source(obs_source_t* s, std::uint8_t* transport) {
        SourceInput in;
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

        *transport = 0;
        calldata_init(&cd);
        if (proc_handler_call(obs_source_get_proc_handler(s), "patient_zero_transport", &cd)) {
            const long long st = calldata_int(&cd, "state");
            *transport = st >= 0 && st <= 2 ? static_cast<std::uint8_t>(st) : 0;
        }
        calldata_free(&cd);
        return in;
    }

    // The companion's procs and the frontend; `controller` receives the controlling source's UUID.
    static GlobalInput read_global(std::string* controller) {
        GlobalInput in;
        proc_handler_t* global = obs_get_proc_handler();
        calldata_t cd;
        calldata_init(&cd);
        in.companion_present = proc_handler_call(global, SB_OBS_FOLLOW_PRESENT_PROC, &cd) && calldata_bool(&cd, "present");
        calldata_free(&cd);
        if (in.companion_present) {
            calldata_init(&cd);
            if (proc_handler_call(global, SB_OBS_FOLLOW_SETTINGS_GET_PROC, &cd)) {
                in.settings_supported = true;
                in.follow_on = calldata_bool(&cd, "follow");
                in.split_on = calldata_bool(&cd, "split");
            }
            calldata_free(&cd);
            calldata_init(&cd);
            if (proc_handler_call(global, SB_OBS_FOLLOW_STATE_PROC, &cd)) {
                in.companion_state = true;
                in.owned = calldata_bool(&cd, "owned");
                in.start_pending = calldata_bool(&cd, "start_pending");
                in.stop_pending = calldata_bool(&cd, "stop_pending");
                in.blocked = calldata_bool(&cd, "blocked");
                in.conflict = calldata_bool(&cd, "conflict");
                in.holding_unknown = calldata_bool(&cd, "holding_unknown");
                in.stop_hold_left_ms = static_cast<std::uint32_t>(calldata_int(&cd, "stop_hold_left_ms"));
                const char* ctl = calldata_string(&cd, "controller");  // absent before R9
                *controller = ctl ? ctl : "";
            }
            calldata_free(&cd);
        }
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
                restyle();  // refreshes
                return;
            }
            std::string controller;
            GlobalInput global = read_global(&controller);
            const std::vector<Entry> list = list_sources();
            std::vector<SourceInput> inputs;
            inputs.reserve(list.size());
            std::uint8_t first_in_program = 0;
            bool seen_first = false;
            bool have_controller = false;
            for (const Entry& e : list) {
                SourceInput in;
                std::uint8_t transport = 0;
                if (obs_source_t* s = obs_get_source_by_uuid(e.uuid.c_str())) {
                    in = read_source(s, &transport);
                    obs_source_release(s);
                }
                in.controller = !controller.empty() && e.uuid == controller;
                if (in.controller) {
                    global.transport = transport;
                    have_controller = true;
                }
                if (e.active && !seen_first) {
                    seen_first = true;
                    first_in_program = transport;
                }
                inputs.push_back(in);
            }
            if (!have_controller) global.transport = first_in_program;  // not following: first in Program
            const ListView v = sb::panel::make_list(inputs, global);
            reconcile(list);
            apply(list, v);
            if (trial_mode()) {
                trial_log(list, v);
                trial_step();
            }
        } catch (const std::exception&) {
            // A failed refresh leaves the last view; the next tick tries again.
        }
    }

    // Updates rows in place, keyed by UUID. Rows are added and removed only when the set of
    // sources changes, so the focused button and the scroll position survive a refresh.
    void reconcile(const std::vector<Entry>& list) {
        std::vector<std::string> order;
        order.reserve(list.size());
        for (const Entry& e : list) order.push_back(e.uuid);
        if (order == order_) return;
        for (auto it = rows_.begin(); it != rows_.end();) {
            if (std::find(order.begin(), order.end(), it->first) == order.end()) {
                list_box_->removeWidget(it->second);
                it->second->hide();
                it->second->deleteLater();
                if (open_ == it->first) open_.clear();
                it = rows_.erase(it);
            } else {
                ++it;
            }
        }
        for (const std::string& uuid : order) {
            if (rows_.count(uuid)) continue;
            auto* row = new SourceRow(uuid, list_);
            row->set_narrow(narrow_);
            connect(row->header(), &QAbstractButton::clicked, this, [this, uuid](bool) { toggle_row(uuid); });
            for (int i = 0; i < 9; ++i)
                connect(row->button(i), &QPushButton::clicked, this,
                        [this, uuid, i](bool) { write_route(uuid, static_cast<std::uint32_t>(i)); });
            rows_[uuid] = row;
        }
        // In display order, ahead of the empty-state label and the stretch.
        for (std::size_t i = 0; i < order.size(); ++i) {
            SourceRow* row = rows_[order[i]];
            list_box_->removeWidget(row);
            list_box_->insertWidget(static_cast<int>(i), row);
            row->show();
        }
        order_ = order;
        // Default open row: the first source showing in Program, once, when the dock first lists one.
        if (!opened_once_ && !list.empty()) {
            opened_once_ = true;
            for (const Entry& e : list) {
                if (e.active) {
                    open_ = e.uuid;
                    break;
                }
            }
        }
        for (auto& r : rows_) r.second->set_open(r.first == open_);
    }

    void toggle_row(const std::string& uuid) {
        open_ = open_ == uuid ? std::string() : uuid;
        for (auto& r : rows_) r.second->set_open(r.first == open_);
        refresh();
    }

    void toggle_popover() {
        if (popover_->isVisible()) {
            popover_->hide();
            return;
        }
        // A press on the gear while the popover is open closes it (Qt::Popup) before this click
        // arrives: do not open it again straight away.
        if (hidden_at_.isValid() && hidden_at_.elapsed() < 300) {
            gear_->setChecked(false);
            return;
        }
        place_popover();
        gear_->setChecked(true);
        popover_->show();
    }

    // Under the gear, right-aligned, 312 px or the dock width minus 40, kept inside the screen.
    void place_popover() {
        const int w = std::min(312, std::max(200, width() - 40));
        popover_->setFixedWidth(w);
        popover_->adjustSize();
        QPoint at = gear_->mapToGlobal(QPoint(gear_->width() - w, gear_->height() + 6));
        if (QScreen* screen = gear_->screen()) {
            const QRect avail = screen->availableGeometry();
            at.setX(std::clamp(at.x(), avail.left(), std::max(avail.left(), avail.right() - w)));
            at.setY(std::clamp(at.y(), avail.top(), std::max(avail.top(), avail.bottom() - popover_->height())));
        }
        popover_->move(at);
    }

    void write_route(const std::string& uuid, std::uint32_t route) {
        if (obs_source_t* s = obs_get_source_by_uuid(uuid.c_str())) {
            obs_data_t* d = obs_data_create();
            obs_data_set_int(d, SB_OBS_SETTING_ROUTE, route);
            obs_source_update(s, d);
            obs_data_release(d);
            obs_source_release(s);
        }
        refresh();
    }

    void write_settings(bool follow, bool split) {
        calldata_t cd;
        calldata_init(&cd);
        calldata_set_bool(&cd, "follow", follow);
        calldata_set_bool(&cd, "split", split);
        proc_handler_call(obs_get_proc_handler(), SB_OBS_FOLLOW_SETTINGS_SET_PROC, &cd);
        calldata_free(&cd);
        refresh();
    }

    const Colors& colors() const { return dark_ ? kDark : kLight; }

    void trial_step() {
        const qint64 ms = trial_clock_.elapsed();
        if (trial_stage_ == 0 && ms >= 5000 && !order_.empty()) {
            trial_stage_ = 1;
            SourceRow* row = rows_[order_.front()];
            if (!row->is_open()) {
                blog(LOG_INFO, "%s trial: open row", kTag);
                row->header()->click();
            }
            blog(LOG_INFO, "%s trial: click C", kTag);
            row->button(3)->click();
        } else if (trial_stage_ == 1 && ms >= 8000) {
            trial_stage_ = 2;
            blog(LOG_INFO, "%s trial: open settings", kTag);
            gear_->click();
            if (popover_->follow()->isEnabled()) {
                blog(LOG_INFO, "%s trial: click follow", kTag);
                popover_->follow()->click();
            }
            popover_->hide();
        }
    }

    void trial_log(const std::vector<Entry>& list, const ListView& v) {
        // The first row in M9's single-view words, then the settings and every row.
        const RowView none;
        const RowView& first = v.rows.empty() ? none : v.rows.front();
        std::string rows;
        for (std::size_t i = 0; i < v.rows.size() && i < list.size(); ++i)
            rows += (i ? "," : "") + list[i].name + ":" + v.rows[i].letter + ":" + v.rows[i].status_label +
                    (v.rows[i].followed ? ":followed" : "");
        const SettingsView& st = v.settings;
        const std::string stops = "REC \u00B7 STOPS IN";
        // Countdown text changes every tick; log only its first appearance.
        if (v.footer.rec.rfind(stops, 0) == 0 && last_rec_.rfind(stops, 0) == 0) return;
        last_rec_ = v.footer.rec;
        char line[1536];
        std::snprintf(line, sizeof line, "big=%s status=%s switch=%s%s cubase=%s rec=%s split=%s%s help=%s rows=[%s]",
                      first.letter.c_str(), first.status_label.c_str(), st.follow_enabled ? "" : "disabled-",
                      st.follow_on ? "on" : "off", v.footer.cubase.c_str(), v.footer.rec.c_str(),
                      st.split_enabled ? "" : "disabled-", st.split_on ? "on" : "off", st.help.c_str(), rows.c_str());
        if (last_line_ == line) return;
        last_line_ = line;
        blog(LOG_INFO, "%s trial view: %s", kTag, line);
        // SB_PANEL_TRIAL=<existing folder>: also save what the dock looked like (after this paint).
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
        rule_->setStyleSheet(QStringLiteral("background:%1;").arg(QLatin1String(c.ink)));
        footer_rule_->setStyleSheet(QStringLiteral("background:%1;").arg(QLatin1String(c.line)));
        scroll_->setStyleSheet(QStringLiteral("QScrollArea{background:transparent;border:0;}"));
        scroll_->viewport()->setAutoFillBackground(false);
        list_->setStyleSheet(QStringLiteral("#pzList{background:transparent;}"));
        set_css(mark_, css(c.red, 14, false));
        set_css(name_, css(c.ink, 13, true, 600, 0.2));
        set_css(count_, css(c.mute, 11, true, 400, 0.08));
        set_css(hearing_, css(c.mute, 11, true, 400, 0.08));
        set_css(empty_, css(c.help, 13, false));
        set_css(cubase_key_, css(c.mute, 11, true, 400, 0.08));
        set_css(obs_key_, css(c.mute, 11, true, 400, 0.08));
        obs_key_->setMinimumWidth(cubase_key_->sizeHint().width());  // the values line up
        popover_->restyle(c);
        last_line_.clear();
        refresh();
    }

    void apply(const std::vector<Entry>& list, const ListView& v) {
        const Colors& c = colors();
        // Gear and popover.
        gear_->set(c, v.settings.gear_dot);
        Switch* follow = popover_->follow();
        Switch* split = popover_->split();
        follow->setEnabled(v.settings.follow_enabled);
        if (follow->isChecked() != v.settings.follow_on) follow->setChecked(v.settings.follow_on);
        split->setEnabled(v.settings.split_enabled);
        if (split->isChecked() != v.settings.split_on) split->setChecked(v.settings.split_on);
        set_css(popover_->help(), css(tone_color(c, v.settings.help_tone), 11, true, 400, 0.08));
        if (popover_->help()->text() != q(v.settings.help)) popover_->help()->setText(q(v.settings.help));
        // Count line and rows.
        count_->setText(q(v.count));
        hearing_->setText(q(v.hearing));
        empty_->setVisible(!v.empty.empty());
        empty_->setText(q(v.empty));
        for (std::size_t i = 0; i < list.size() && i < v.rows.size(); ++i) {
            auto it = rows_.find(list[i].uuid);
            if (it != rows_.end()) it->second->apply(c, QString::fromStdString(list[i].name), v.rows[i]);
        }
        // Footer.
        set_css(cubase_, css(tone_color(c, v.footer.cubase_tone), 11, true, 400, 0.08));
        cubase_->setText(q(v.footer.cubase));
        set_css(rec_, css(tone_color(c, v.footer.rec_tone), 11, true, 400, 0.08));
        rec_->setText(q(v.footer.rec));
        rec_dot_->set(QColor(tone_color(c, v.footer.rec_tone)));
    }

    QTimer timer_;
    QLabel *mark_ = nullptr, *name_ = nullptr, *count_ = nullptr, *hearing_ = nullptr, *empty_ = nullptr;
    QLabel *cubase_key_ = nullptr, *cubase_ = nullptr, *obs_key_ = nullptr, *rec_ = nullptr;
    QWidget *rule_ = nullptr, *footer_rule_ = nullptr, *list_ = nullptr;
    QScrollArea* scroll_ = nullptr;
    QVBoxLayout* list_box_ = nullptr;
    GearButton* gear_ = nullptr;
    SettingsPopover* popover_ = nullptr;
    Dot* rec_dot_ = nullptr;
    std::map<std::string, SourceRow*> rows_;  // by source UUID
    std::vector<std::string> order_;          // UUIDs in display order
    std::string open_;                        // UUID of the open row, or empty
    bool opened_once_ = false;
    bool dark_ = true;
    bool narrow_ = false;
    bool stopped_ = false;
    QElapsedTimer hidden_at_;  // when the popover last closed
    QElapsedTimer trial_clock_;
    int trial_stage_ = 0;
    int trial_shots_ = 0;
    std::string last_line_, last_rec_;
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
    return "A Patient Zero dock: every source and its output vector, what OBS hears, and recording that follows the Cubase transport.";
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
