// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 simonn22
#pragma once

#include <atomic>
#include <functional>
#include <optional>
#include <thread>

#include <QCheckBox>
#include <QDialog>
#include <QLabel>
#include <QProgressBar>
#include <QPushButton>

#include "core/config.h"
#include "core/motion_check.h"

namespace wup {

class MotionWizardDialog : public QDialog {
    Q_OBJECT
public:
    MotionWizardDialog(Config& cfg,
                       std::function<void()> ensure_backend,
                       std::function<void(const MotionResult&)> on_apply,
                       QWidget* parent = nullptr);
    ~MotionWizardDialog() override;

protected:
    void reject() override;
    void closeEvent(QCloseEvent* event) override;

private:
    void start_wizard();
    void stop_worker();

    Config& cfg_;
    std::function<void()> ensure_backend_;
    std::function<void(const MotionResult&)> on_apply_;

    QCheckBox* fix_gyro_ = nullptr;
    QLabel* prompt_ = nullptr;
    QProgressBar* progress_ = nullptr;
    QPushButton* start_btn_ = nullptr;
    QPushButton* apply_btn_ = nullptr;

    std::atomic<bool> cancel_{false};
    std::thread worker_;
    std::optional<MotionResult> result_;
};

} // namespace wup
