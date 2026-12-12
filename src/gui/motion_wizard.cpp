// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 simonn22
#include "gui/motion_wizard.h"

#include <chrono>

#include <QHBoxLayout>
#include <QMetaObject>
#include <QVBoxLayout>

#include "gui/i18n.h"

namespace wup {

MotionWizardDialog::MotionWizardDialog(Config& cfg,
                                       std::function<void()> ensure_backend,
                                       std::function<void(const MotionResult&)> on_apply,
                                       QWidget* parent)
    : QDialog(parent), cfg_(cfg), ensure_backend_(std::move(ensure_backend)), on_apply_(std::move(on_apply)) {
    setWindowTitle(i18n::tr("Asistente de calibración de movimiento"));
    resize(540, 320);

    auto* lay = new QVBoxLayout(this);
    fix_gyro_ = new QCheckBox(i18n::tr("Corregir también los ejes del giroscopio (--fix-gyro)"));
    lay->addWidget(fix_gyro_);

    prompt_ = new QLabel(i18n::tr(
        "Este asistente mide 3 posturas quietas (~2 s cada una) y 12 s de giros suaves por DSU "
        "para calcular automáticamente el mapa de ejes y la escala.\n\n"
        "Si el GamePad no está conectado todavía, se iniciará automáticamente en modo solo mando."));
    prompt_->setWordWrap(true);
    lay->addWidget(prompt_, 1);

    progress_ = new QProgressBar();
    progress_->setRange(0, 100);
    progress_->setValue(0);
    lay->addWidget(progress_);

    auto* btns = new QHBoxLayout();
    start_btn_ = new QPushButton(i18n::tr("Iniciar asistente"));
    connect(start_btn_, &QPushButton::clicked, this, &MotionWizardDialog::start_wizard);
    apply_btn_ = new QPushButton(i18n::tr("Aplicar y guardar"));
    apply_btn_->setEnabled(false);
    connect(apply_btn_, &QPushButton::clicked, this, [this]() {
        if (result_.has_value() && on_apply_) on_apply_(*result_);
        accept();
    });
    auto* close_btn = new QPushButton(i18n::tr("Cerrar"));
    connect(close_btn, &QPushButton::clicked, this, &QDialog::reject);

    btns->addWidget(start_btn_);
    btns->addWidget(apply_btn_);
    btns->addStretch(1);
    btns->addWidget(close_btn);
    lay->addLayout(btns);
}

MotionWizardDialog::~MotionWizardDialog() {
    stop_worker();
}

void MotionWizardDialog::stop_worker() {
    cancel_.store(true);
    if (worker_.joinable()) worker_.join();
}

void MotionWizardDialog::reject() {
    stop_worker();
    QDialog::reject();
}

void MotionWizardDialog::closeEvent(QCloseEvent* event) {
    stop_worker();
    QDialog::closeEvent(event);
}

void MotionWizardDialog::start_wizard() {
    stop_worker();
    cancel_.store(false);
    result_.reset();
    apply_btn_->setEnabled(false);
    start_btn_->setEnabled(false);
    fix_gyro_->setEnabled(false);
    progress_->setValue(0);

    if (ensure_backend_) ensure_backend_();

    MotionCurrent cur;
    cur.gmap = (cfg_.axis_map.size() == 3) ? cfg_.axis_map : "xyz";
    cur.amap = (cfg_.accel_map.size() == 3) ? cfg_.accel_map : cur.gmap;
    cur.af = cfg_.accel_flip;
    cur.gf = cfg_.gyro_flip;
    cur.scale = cfg_.gyro_scale;
    const bool fix_g = fix_gyro_->isChecked();

    worker_ = std::thread([this, cur, fix_g]() {
        auto emit_step = [this](const QString& txt, int pct) {
            QMetaObject::invokeMethod(this, [this, txt, pct]() {
                prompt_->setText(txt);
                progress_->setValue(std::clamp(pct, 0, 100));
            }, Qt::QueuedConnection);
        };
        auto emit_done = [this](bool ok, const QString& summary, MotionResult res) {
            QMetaObject::invokeMethod(this, [this, ok, summary, res]() {
                prompt_->setText(summary);
                progress_->setValue(ok ? 100 : 0);
                start_btn_->setEnabled(true);
                fix_gyro_->setEnabled(true);
                if (ok) result_ = res;
                apply_btn_->setEnabled(ok);
            }, Qt::QueuedConnection);
        };

        auto is_cancelled = [this]() { return cancel_.load(); };
        DsuClient dsu(kDsuPort);

        emit_step(i18n::tr("Esperando datos DSU del GamePad…"), 0);
        if (!wait_first_dsu(dsu, 20.0, is_cancelled)) {
            if (!is_cancelled()) {
                emit_done(false,
                          i18n::tr("No llegan datos DSU. Comprueba que el GamePad esté conectado y con el mando virtual activo."),
                          {});
            }
            return;
        }

        const QString pose_texts[3] = {
            i18n::tr("Postura 1/3: pon el GamePad plano sobre la mesa, boca arriba (pantalla hacia el techo). Quieto ~2 s…"),
            i18n::tr("Postura 2/3: pon el GamePad vertical, con el borde SUPERIOR (L/R y ZL/ZR) apuntando al techo. Quieto ~2 s…"),
            i18n::tr("Postura 3/3: pon el GamePad vertical, con el borde IZQUIERDO apuntando al techo. Quieto ~2 s…"),
        };

        std::array<Vec3, 3> means{};
        std::optional<Vec3> prev;
        for (size_t i = 0; i < 3; ++i) {
            emit_step(pose_texts[i], 0);
            auto m = capture_motion_pose(dsu, prev, 90.0, is_cancelled, [&](double f) {
                emit_step(pose_texts[i], static_cast<int>(f * 100.0));
            });
            if (is_cancelled()) return;
            if (!m) {
                emit_done(false,
                          i18n::tr("No se detectó una postura estable. Sujeta el GamePad quieto y vuelve a intentarlo."),
                          {});
                return;
            }
            means[i] = *m;
            prev = m;
        }

        const QString move_msg = i18n::tr("Ahora gira el GamePad con suavidad en todas direcciones (cabecear, girar, inclinar) durante 12 s…");
        emit_step(move_msg, 0);
        std::this_thread::sleep_for(std::chrono::milliseconds(800));
        if (is_cancelled()) return;

        auto motion = capture_motion_sweep(dsu, 12.0, is_cancelled, [&](double f) {
            emit_step(move_msg, static_cast<int>(f * 100.0));
        });
        if (is_cancelled()) return;
        if (!motion) {
            emit_done(false, i18n::tr("No se pudieron capturar suficientes datos de movimiento."), {});
            return;
        }

        std::string notes;
        const MotionResult res = analyse_motion(means, *motion, cur, fix_g, [&](const std::string& s) {
            if (!notes.empty()) notes.push_back('\n');
            notes += s;
        });
        if (!res.ok) {
            emit_done(false, QString::fromStdString(notes), res);
            return;
        }

        const QString summary = i18n::tr(
            "Listo\nGiroscopio: %1 (invertir: %2) · Escala: %3\nAcelerómetro: %4 (invertir: %5)\nError: %6 g")
            .arg(QString::fromStdString(res.axis_map))
            .arg(res.gyro_flip.empty() ? "—" : QString::fromStdString(res.gyro_flip))
            .arg(res.gyro_scale, 0, 'f', 1)
            .arg(QString::fromStdString(res.accel_map))
            .arg(res.accel_flip.empty() ? "—" : QString::fromStdString(res.accel_flip))
            .arg(res.accel_err, 0, 'f', 2);
        emit_done(true, summary, res);
    });
}

} // namespace wup
