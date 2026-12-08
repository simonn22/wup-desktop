// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 simonn22
#pragma once

#include <QElapsedTimer>
#include <QFrame>
#include <QLabel>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWidget>

#include "core/types.h"

namespace wup {

class PadView : public QWidget {
    Q_OBJECT
public:
    explicit PadView(QWidget* parent = nullptr);

    void set_sample(const TelemetrySample& sample, double gyro_scale, double stick_deadzone);
    void clear_sample();

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    bool has_sample_ = false;
    TelemetrySample sample_{};
    double scale_ = 131.0;
    double deadzone_ = 0.08;
    QElapsedTimer paint_timer_;
};

class CollapsibleSection : public QFrame {
    Q_OBJECT
public:
    explicit CollapsibleSection(const QString& title, bool expanded = true, QWidget* parent = nullptr);

    QVBoxLayout* body_layout() const noexcept { return body_layout_; }
    void set_summary(const QString& text);
    void set_expanded(bool expanded);
    bool is_expanded() const noexcept { return expanded_; }

protected:
    bool eventFilter(QObject* obj, QEvent* event) override;

private:
    bool expanded_ = true;
    QFrame* header_ = nullptr;
    QToolButton* toggle_btn_ = nullptr;
    QLabel* summary_lbl_ = nullptr;
    QFrame* sep_ = nullptr;
    QWidget* body_ = nullptr;
    QVBoxLayout* body_layout_ = nullptr;
};

} // namespace wup
