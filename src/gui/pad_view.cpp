// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 simonn22
#include "gui/pad_view.h"

#include <algorithm>
#include <array>
#include <cmath>

#include <QEvent>
#include <QHBoxLayout>
#include <QPainter>
#include <QPalette>
#include <QPen>
#include <QStyle>

#include "gui/i18n.h"

namespace wup {

namespace {

constexpr double kStickMax = 1100.0;

struct BtnDraw {
    const char* label;
    uint32_t mask;
};

constexpr std::array<BtnDraw, 18> kPadButtons = {{
    {"↑", 0x0200}, {"↓", 0x0100}, {"←", 0x0800}, {"→", 0x0400},
    {"A", 0x8000}, {"B", 0x4000}, {"X", 0x2000}, {"Y", 0x1000},
    {"L", 0x0020}, {"R", 0x0010}, {"ZL", 0x0080}, {"ZR", 0x0040},
    {"+", 0x0008}, {"−", 0x0004}, {"HOME", 0x0002}, {"TV", 0x40000},
    {"L3", 0x10000}, {"R3", 0x20000},
}};

} // namespace

PadView::PadView(QWidget* parent) : QWidget(parent) {
    setMinimumSize(640, 380);
    paint_timer_.start();
}

void PadView::set_sample(const TelemetrySample& sample, double gyro_scale, double stick_deadzone) {
    const uint32_t prev_btn = has_sample_ ? sample_.buttons : 0;
    sample_ = sample;
    scale_ = gyro_scale > 1.0 ? gyro_scale : 131.0;
    deadzone_ = stick_deadzone;
    const bool first = !has_sample_;
    has_sample_ = true;

    if (first || sample.buttons != prev_btn || paint_timer_.elapsed() >= 33) {
        paint_timer_.restart();
        update();
    }
}

void PadView::clear_sample() {
    has_sample_ = false;
    update();
}

void PadView::paintEvent(QPaintEvent*) {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);

    const QPalette pal = palette();
    const QColor text = pal.color(QPalette::Text);
    const QColor hi_text = pal.color(QPalette::HighlightedText);
    const QColor accent = pal.color(QPalette::Highlight);
    const QColor mid = pal.color(QPalette::Mid);
    const double w = width();
    const double h = height();

    if (!has_sample_) {
        p.setPen(text);
        p.drawText(rect(), Qt::AlignCenter,
                   i18n::tr("Sin datos del GamePad.\nInicia un modo (o conecta solo para calibrar)."));
        return;
    }

    const QPen pen_mid_1(mid, 1);
    const QPen pen_mid_2(mid, 2);
    const QPen pen_dash(mid, 1, Qt::DashLine);

    auto draw_stick = [&](double cx, double cy, double r, int x, int y, const QString& label) {
        p.setPen(pen_mid_2);
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(QPointF(cx, cy), r, r);
        if (deadzone_ > 0.0) {
            p.setPen(pen_dash);
            p.drawEllipse(QPointF(cx, cy), r * deadzone_, r * deadzone_);
        }
        const double dx = std::clamp(x / kStickMax, -1.0, 1.0) * r;
        const double dy = std::clamp(y / kStickMax, -1.0, 1.0) * r;
        p.setPen(Qt::NoPen);
        p.setBrush(accent);
        p.drawEllipse(QPointF(cx + dx, cy - dy), 9.0, 9.0);
        p.setPen(text);
        p.drawText(QRectF(cx - r, cy + r + 4, 2 * r, 18), Qt::AlignCenter,
                   QString("%1  (%2, %3)").arg(label).arg(x).arg(y));
    };

    const double r = std::min(w, h) * 0.13;
    draw_stick(w * 0.14, h * 0.30, r, sample_.lx, sample_.ly, i18n::tr("Izq."));
    draw_stick(w * 0.86, h * 0.30, r, sample_.rx, sample_.ry, i18n::tr("Der."));

    // Touch screen 854x480
    const double tw = w * 0.42;
    const double th = tw * 480.0 / 854.0;
    const double tx0 = (w - tw) / 2.0;
    const double ty0 = h * 0.06;
    p.setPen(pen_mid_2);
    p.setBrush(Qt::NoBrush);
    p.drawRoundedRect(QRectF(tx0, ty0, tw, th), 8, 8);
    if (sample_.touched) {
        p.setPen(Qt::NoPen);
        p.setBrush(accent);
        p.drawEllipse(QPointF(tx0 + sample_.tx / 853.0 * tw, ty0 + sample_.ty / 479.0 * th), 8.0, 8.0);
    }
    p.setPen(text);
    p.drawText(QRectF(tx0, ty0 + th + 2, tw, 18), Qt::AlignCenter,
               sample_.touched
                   ? i18n::tr("Táctil: (%1, %2)").arg(sample_.tx).arg(sample_.ty)
                   : i18n::tr("Táctil: —"));

    // Buttons grid
    const double bw = 52.0, bh = 28.0;
    const int per_row = std::max(1, static_cast<int>((w - 20.0) / (bw + 6.0)));
    const double y0 = h * 0.60;
    for (size_t i = 0; i < kPadButtons.size(); ++i) {
        const int col = static_cast<int>(i) % per_row;
        const int row = static_cast<int>(i) / per_row;
        const QRectF rc(10.0 + col * (bw + 6.0), y0 + row * (bh + 6.0), bw, bh);
        const bool on = (sample_.buttons & kPadButtons[i].mask) != 0;
        p.setPen(pen_mid_1);
        p.setBrush(on ? QBrush(accent) : Qt::NoBrush);
        p.drawRoundedRect(rc, 6, 6);
        p.setPen(on ? hi_text : text);
        p.drawText(rc, Qt::AlignCenter, QString::fromUtf8(kPadButtons[i].label));
    }

    // Gyroscope & Accelerometer
    const double gy0 = h * 0.60 + 3.0 * (bh + 6.0) + 14.0;
    p.setPen(text);
    const QString acc_str = QString("%1  %2  %3")
        .arg(sample_.accel[0] / 8200.0, 0, 'f', 2)
        .arg(sample_.accel[1] / 8200.0, 0, 'f', 2)
        .arg(sample_.accel[2] / 8200.0, 0, 'f', 2);
    p.drawText(QRectF(10, gy0 - 20, w - 20, 18), Qt::AlignLeft,
               i18n::tr("Giroscopio (°/s con la escala actual)  |  Acelerómetro (g): ") + acc_str);

    const double bar_w = std::max(60.0, w - 120.0);
    static constexpr const char* kAxis[3] = {"X", "Y", "Z"};
    for (size_t i = 0; i < 3; ++i) {
        const double dps = sample_.calibrated
            ? static_cast<double>(sample_.gyro[i] - sample_.bias[i]) / scale_
            : 0.0;
        const double y = gy0 + static_cast<double>(i) * 20.0;
        p.setPen(text);
        p.drawText(QRectF(10, y, 20, 16), Qt::AlignCenter, kAxis[i]);
        p.setPen(pen_mid_1);
        p.setBrush(Qt::NoBrush);
        p.drawRect(QRectF(36, y + 2, bar_w, 12));

        const double frac = std::clamp(dps / 360.0, -1.0, 1.0);
        const double cx = 36.0 + bar_w / 2.0;
        p.setPen(Qt::NoPen);
        p.setBrush(accent);
        p.drawRect(QRectF(std::min(cx, cx + frac * bar_w / 2.0), y + 3, std::abs(frac) * bar_w / 2.0, 10));

        p.setPen(text);
        p.drawText(QRectF(40 + bar_w, y, 70, 16), Qt::AlignLeft, QString::asprintf("%+7.1f", dps));
    }
}

// ------------------------------------------------------------------ CollapsibleSection

CollapsibleSection::CollapsibleSection(const QString& title, bool expanded, QWidget* parent)
    : QFrame(parent), expanded_(expanded) {
    setObjectName("collapsibleSection");
    setFrameShape(QFrame::StyledPanel);
    setFrameShadow(QFrame::Plain);
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);

    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);

    header_ = new QFrame(this);
    header_->setObjectName("collapsibleHeader");
    header_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    auto* hlay = new QHBoxLayout(header_);
    hlay->setContentsMargins(10, 6, 10, 6);
    hlay->setSpacing(8);

    toggle_btn_ = new QToolButton(header_);
    toggle_btn_->setObjectName("collapsibleToggle");
    toggle_btn_->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    toggle_btn_->setAutoRaise(true);
    toggle_btn_->setCheckable(true);
    toggle_btn_->setText(title);
    toggle_btn_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    connect(toggle_btn_, &QToolButton::clicked, this, [this]() { set_expanded(!expanded_); });

    summary_lbl_ = new QLabel("", header_);
    summary_lbl_->setObjectName("collapsibleSummary");
    summary_lbl_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);

    hlay->addWidget(toggle_btn_, 1);
    hlay->addWidget(summary_lbl_, 0);
    outer->addWidget(header_);

    sep_ = new QFrame(this);
    sep_->setObjectName("collapsibleSep");
    sep_->setFrameShape(QFrame::HLine);
    sep_->setFrameShadow(QFrame::Plain);
    outer->addWidget(sep_);

    body_ = new QWidget(this);
    body_layout_ = new QVBoxLayout(body_);
    body_layout_->setContentsMargins(12, 10, 12, 12);
    body_layout_->setSpacing(8);
    outer->addWidget(body_);

    header_->installEventFilter(this);
    summary_lbl_->installEventFilter(this);
    set_expanded(expanded_);
}

void CollapsibleSection::set_summary(const QString& text) {
    summary_lbl_->setText(text);
}

void CollapsibleSection::set_expanded(bool expanded) {
    expanded_ = expanded;
    toggle_btn_->setChecked(expanded_);
    toggle_btn_->setArrowType(expanded_ ? Qt::DownArrow : Qt::RightArrow);
    sep_->setVisible(expanded_);
    body_->setVisible(expanded_);
    header_->setProperty("collapsed", !expanded_);
    if (auto* st = header_->style()) {
        st->unpolish(header_);
        st->polish(header_);
    }
    updateGeometry();
}

bool CollapsibleSection::eventFilter(QObject* obj, QEvent* event) {
    if ((obj == header_ || obj == summary_lbl_) && event->type() == QEvent::MouseButtonRelease) {
        set_expanded(!expanded_);
        return true;
    }
    return QFrame::eventFilter(obj, event);
}

} // namespace wup
