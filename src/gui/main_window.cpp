// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 simonn22
#include "gui/main_window.h"

#include <algorithm>
#include <cmath>
#include <set>

#include <QApplication>
#include <QCloseEvent>
#include <QFileDialog>
#include <QFormLayout>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QMessageBox>
#include <QMetaObject>
#include <QPixmap>
#include <QScrollArea>
#include <QVBoxLayout>

#include "gui/i18n.h"
#include "gui/motion_wizard.h"

namespace wup {

namespace {

const char* kAppStylesheet = R"(
QFrame#collapsibleSection {
    border: 1px solid palette(mid);
    border-radius: 6px;
    background-color: palette(window);
}
QFrame#collapsibleHeader {
    background-color: palette(alternate-base);
    border-top-left-radius: 5px;
    border-top-right-radius: 5px;
}
QFrame#collapsibleHeader[collapsed="true"] {
    border-bottom-left-radius: 5px;
    border-bottom-right-radius: 5px;
}
QToolButton#collapsibleToggle {
    font-weight: 600;
    text-align: left;
    border: none;
    padding: 2px 4px;
    background: transparent;
}
QLabel#collapsibleSummary {
    color: palette(placeholder-text);
    font-size: 9pt;
}
QFrame#controlPanel {
    border: 1px solid palette(mid);
    border-radius: 6px;
    background-color: palette(alternate-base);
}
QPushButton#primaryBtn {
    font-weight: 600;
    padding: 5px 16px;
}
QLabel#statusLabel {
    font-weight: 600;
}
)";

} // namespace

MainWindow::MainWindow(QWidget* parent) : QMainWindow(parent) {
    setWindowTitle("WUP Desktop");
    resize(920, 700);
    setStyleSheet(kAppStylesheet);

    desktop_ = create_desktop_env();
    caps_ = desktop_->capabilities();
    cfg_ = Config::load();
    i18n::set_language((cfg_.language == "es" || cfg_.language == "en") ? cfg_.language : i18n::detect());
    tray_status_ = i18n::tr("Detenido");

    tabs_ = new QTabWidget(this);
    tabs_->addTab(build_home_tab(), i18n::tr("Inicio"));
    pad_view_ = new PadView(this);
    tabs_->addTab(pad_view_, i18n::tr("Mando"));
    tabs_->addTab(build_gyro_tab(), i18n::tr("Giroscopio"));

    lang_box_ = new QComboBox(this);
    lang_box_->addItem("Español", "es");
    lang_box_->addItem("English", "en");
    lang_box_->setCurrentIndex(i18n::current() == "en" ? 1 : 0);
    lang_box_->setToolTip("Language / Idioma");
    connect(lang_box_, &QComboBox::currentIndexChanged, this, [this](int idx) {
        const std::string code = lang_box_->itemData(idx).toString().toStdString();
        if (code == cfg_.language) return;
        cfg_.language = code;
        cfg_.save();
        QMessageBox::information(this, i18n::tr("Idioma"),
                                 i18n::tr("El idioma cambiará la próxima vez que abras la aplicación."));
    });
    tabs_->setCornerWidget(lang_box_, Qt::TopRightCorner);
    setCentralWidget(tabs_);

    load_ui_from_cfg();
    refresh_outputs();
    refresh_audio_sources();
    setup_tray();
}

MainWindow::~MainWindow() {
    stop_session();
}

void MainWindow::closeEvent(QCloseEvent* event) {
    if (!quitting_ && tray_ && tray_->isVisible() && cfg_.minimize_to_tray) {
        hide();
        event->ignore();
        return;
    }
    stop_session();
    event->accept();
}

QWidget* MainWindow::build_home_tab() {
    auto* root = new QWidget(this);
    auto* lay = new QVBoxLayout(root);
    lay->setContentsMargins(10, 10, 10, 10);
    lay->setSpacing(10);

    // Top action & status panel
    auto* panel = new QFrame(root);
    panel->setObjectName("controlPanel");
    auto* play = new QVBoxLayout(panel);
    play->setContentsMargins(10, 8, 10, 8);
    play->setSpacing(6);

    auto* row1 = new QHBoxLayout();
    start_btn_ = new QPushButton(i18n::tr("Iniciar"));
    start_btn_->setObjectName("primaryBtn");
    connect(start_btn_, &QPushButton::clicked, this, [this]() { start_session(false); });

    stop_btn_ = new QPushButton(i18n::tr("Detener"));
    stop_btn_->setEnabled(false);
    connect(stop_btn_, &QPushButton::clicked, this, &MainWindow::stop_session);

    doctor_btn_ = new QPushButton(i18n::tr("Comprobar sistema"));
    connect(doctor_btn_, &QPushButton::clicked, this, &MainWindow::run_doctor);

    status_lbl_ = new QLabel(i18n::tr("Detenido"));
    status_lbl_->setObjectName("statusLabel");
    batt_lbl_ = new QLabel(i18n::tr("Batería: —"));

    row1->addWidget(start_btn_);
    row1->addWidget(stop_btn_);
    row1->addWidget(doctor_btn_);
    row1->addSpacing(12);
    row1->addWidget(status_lbl_, 1);
    row1->addWidget(batt_lbl_);
    play->addLayout(row1);

    // Profile bar + live pad controls
    auto* row2 = new QHBoxLayout();
    row2->addWidget(new QLabel(i18n::tr("Perfil:")));
    profile_box_ = new QComboBox();
    profile_box_->setMinimumWidth(200);
    row2->addWidget(profile_box_, 1);

    auto* load_prof_btn = new QPushButton(i18n::tr("Cargar"));
    connect(load_prof_btn, &QPushButton::clicked, this, [this]() {
        const QString id = profile_box_->currentData().toString();
        if (id.isEmpty()) return;
        auto loaded = load_profile(id.toStdString(), cfg_);
        if (loaded) {
            cfg_ = *loaded;
            cfg_.save();
            load_ui_from_cfg();
            apply_live_if_running();
            append_log("Perfil cargado: " + profile_box_->currentText());
        }
    });
    auto* save_prof_btn = new QPushButton(i18n::tr("Guardar como…"));
    connect(save_prof_btn, &QPushButton::clicked, this, [this]() {
        bool ok = false;
        const QString name = QInputDialog::getText(this, i18n::tr("Guardar perfil"),
                                                   i18n::tr("Nombre del perfil:"),
                                                   QLineEdit::Normal, "", &ok);
        if (!ok || name.trimmed().isEmpty()) return;
        sync_cfg_from_ui();
        const std::string slug = save_profile(name.toStdString(), cfg_);
        if (!slug.empty()) {
            rebuild_profile_combo();
            rebuild_tray_profiles();
            append_log("Perfil guardado: " + QString::fromStdString(slug));
        }
    });
    auto* del_prof_btn = new QPushButton(i18n::tr("Borrar"));
    connect(del_prof_btn, &QPushButton::clicked, this, [this]() {
        const QString id = profile_box_->currentData().toString();
        if (id.isEmpty()) return;
        if (delete_profile(id.toStdString())) {
            rebuild_profile_combo();
            rebuild_tray_profiles();
        }
    });
    row2->addWidget(load_prof_btn);
    row2->addWidget(save_prof_btn);
    row2->addWidget(del_prof_btn);

    row2->addSpacing(12);
    row2->addWidget(new QLabel(i18n::tr("Brillo:")));
    bright_spin_ = new QSpinBox();
    bright_spin_->setRange(1, 6);
    bright_spin_->setValue(3);
    bright_spin_->setEnabled(false);
    connect(bright_spin_, &QSpinBox::valueChanged, this, [this](int v) {
        if (session_ && session_->is_running() && pad_connected_) {
            session_->apply_control_commands("backlight " + std::to_string(v));
        }
    });
    screen_btn_ = new QPushButton(i18n::tr("Apagar pantalla"));
    screen_btn_->setEnabled(false);
    connect(screen_btn_, &QPushButton::clicked, this, [this]() {
        if (session_ && session_->is_running() && pad_connected_) {
            session_->apply_control_commands("screen toggle");
        }
    });
    rumble_pulse_btn_ = new QPushButton(i18n::tr("Probar vibración"));
    rumble_pulse_btn_->setEnabled(false);
    connect(rumble_pulse_btn_, &QPushButton::clicked, this, [this]() {
        if (session_ && session_->is_running() && pad_connected_) {
            session_->apply_control_commands("rumble-pulse");
        }
    });
    row2->addWidget(bright_spin_);
    row2->addWidget(screen_btn_);
    row2->addWidget(rumble_pulse_btn_);
    play->addLayout(row2);
    lay->addWidget(panel);

    // Scrollable settings area
    auto* scroll = new QScrollArea(root);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    auto* content = new QWidget();
    auto* slay = new QVBoxLayout(content);
    slay->setContentsMargins(0, 0, 4, 0);
    slay->setSpacing(10);

    // Section 1: Display mode
    auto* sec_mode = new CollapsibleSection(i18n::tr("Qué mostrar en el GamePad"), true);
    mode_monitor_ = new QRadioButton(i18n::tr("Monitor real"));
    mode_window_ = new QRadioButton(i18n::tr("Ventana concreta (sin táctil)"));
    mode_virtual_ = new QRadioButton(i18n::tr("Monitor virtual (854×480)"));
    mode_native_ = new QRadioButton(i18n::tr("Monitor virtual nativo 854×480 (experimental)"));
    mode_gamepad_ = new QRadioButton(i18n::tr("Solo mando (imagen fija en el GamePad)"));

    sec_mode->body_layout()->addWidget(mode_monitor_);
    sec_mode->body_layout()->addWidget(mode_window_);
    if (caps_.supports_virtual_monitor) sec_mode->body_layout()->addWidget(mode_virtual_);
    else mode_virtual_->hide();
    if (caps_.supports_native_virtual) sec_mode->body_layout()->addWidget(mode_native_);
    else mode_native_->hide();
    sec_mode->body_layout()->addWidget(mode_gamepad_);

    auto* img_row = new QHBoxLayout();
    img_row->addWidget(new QLabel(i18n::tr("Imagen para «solo mando»:")));
    image_edit_ = new QLineEdit();
    image_edit_->setPlaceholderText(i18n::tr("(imagen por defecto: silueta de un mando)"));
    auto* img_pick = new QPushButton(i18n::tr("Elegir…"));
    connect(img_pick, &QPushButton::clicked, this, [this]() {
        const QString f = QFileDialog::getOpenFileName(
            this, i18n::tr("Imagen para el GamePad"), "",
            i18n::tr("Imágenes (*.png *.jpg *.jpeg *.bmp *.webp *.rgba);;Todos los archivos (*)"));
        if (!f.isEmpty()) { image_edit_->setText(f); sync_cfg_from_ui(); }
    });
    auto* img_clr = new QPushButton(i18n::tr("Quitar"));
    connect(img_clr, &QPushButton::clicked, this, [this]() { image_edit_->clear(); sync_cfg_from_ui(); });
    img_row->addWidget(image_edit_, 1);
    img_row->addWidget(img_pick);
    img_row->addWidget(img_clr);
    sec_mode->body_layout()->addLayout(img_row);

    screen_off_chk_ = new QCheckBox(i18n::tr("Apagar la pantalla del GamePad en «solo mando»"));
    sec_mode->body_layout()->addWidget(screen_off_chk_);
    slay->addWidget(sec_mode);

    // Section 2: Video quality
    auto* sec_vid = new CollapsibleSection(i18n::tr("Calidad de vídeo"), false);
    auto* vform = new QFormLayout();
    remember_chk_ = new QCheckBox(i18n::tr("Recordar el monitor elegido anteriormente"));
    if (caps_.supports_remember_source) vform->addRow(remember_chk_);
    else remember_chk_->hide();

    hw_scale_chk_ = new QCheckBox(i18n::tr("Escalado por GPU (VA-API / D3D11, con respaldo automático a CPU)"));
    vform->addRow(hw_scale_chk_);

    kbps_spin_ = new QSpinBox();
    kbps_spin_->setRange(2000, 15000);
    kbps_spin_->setSingleStep(500);
    kbps_spin_->setSuffix(" kbps");
    vform->addRow(i18n::tr("Bitrate máx.:"), kbps_spin_);

    crf_spin_ = new QSpinBox();
    crf_spin_->setRange(12, 30);
    vform->addRow(i18n::tr("Calidad (CRF):"), crf_spin_);
    sec_vid->body_layout()->addLayout(vform);
    slay->addWidget(sec_vid);

    // Section 3: Audio
    auto* sec_aud = new CollapsibleSection(i18n::tr("Audio"), false);
    audio_chk_ = new QCheckBox(i18n::tr("Enviar el audio del PC al GamePad"));
    audio_sink_chk_ = new QCheckBox(i18n::tr("Usar una salida virtual «WUP GamePad» (el PC deja de sonar)"));
    audio_sink_def_chk_ = new QCheckBox(i18n::tr("Ponerla como salida predeterminada mientras dure la sesión"));
    sec_aud->body_layout()->addWidget(audio_chk_);
    if (caps_.supports_audio_sink) {
        sec_aud->body_layout()->addWidget(audio_sink_chk_);
        sec_aud->body_layout()->addWidget(audio_sink_def_chk_);
    } else {
        audio_sink_chk_->hide();
        audio_sink_def_chk_->hide();
    }
    auto* arow = new QHBoxLayout();
    arow->addWidget(new QLabel(i18n::tr("Fuente concreta:")));
    audio_dev_box_ = new QComboBox();
    auto* aref = new QPushButton(i18n::tr("Actualizar"));
    connect(aref, &QPushButton::clicked, this, &MainWindow::refresh_audio_sources);
    arow->addWidget(audio_dev_box_, 1);
    arow->addWidget(aref);
    sec_aud->body_layout()->addLayout(arow);
    slay->addWidget(sec_aud);

    // Section 4: Inputs
    auto* sec_inp = new CollapsibleSection(i18n::tr("Entradas"), true);
    input_chk_ = new QCheckBox(i18n::tr("Crear mando virtual, giroscopio (servidor DSU) y táctil"));
    touch_chk_ = new QCheckBox(i18n::tr("Usar el táctil del GamePad como pantalla táctil del escritorio"));
    desk_ctrl_chk_ = new QCheckBox(i18n::tr("Controles de escritorio con una tecla modificadora del GamePad"));
    rumble_test_chk_ = new QCheckBox(i18n::tr("Probar la vibración: el GamePad vibra 3 veces al conectar"));
    sec_inp->body_layout()->addWidget(input_chk_);
    sec_inp->body_layout()->addWidget(touch_chk_);
    sec_inp->body_layout()->addWidget(desk_ctrl_chk_);

    auto* iform = new QFormLayout();
    desk_key_box_ = new QComboBox();
    desk_key_box_->addItem(i18n::tr("TV (recomendado: ningún juego la usa)"), "tv");
    desk_key_box_->addItem(i18n::tr("HOME (deja de llegar a los juegos)"), "home");
    iform->addRow(i18n::tr("Tecla modificadora:"), desk_key_box_);

    abxy_box_ = new QComboBox();
    abxy_box_->addItem(i18n::tr("Posiciones de un mando Xbox (recomendado)"), false);
    abxy_box_->addItem(i18n::tr("Letras impresas del GamePad"), true);
    iform->addRow(i18n::tr("Botones A/B/X/Y:"), abxy_box_);

    stick_dz_spin_ = new QDoubleSpinBox();
    stick_dz_spin_->setRange(0.0, 50.0);
    stick_dz_spin_->setSingleStep(1.0);
    stick_dz_spin_->setDecimals(0);
    stick_dz_spin_->setSuffix(" %");
    iform->addRow(i18n::tr("Zona muerta sticks:"), stick_dz_spin_);

    hz_box_ = new QComboBox();
    hz_box_->addItem(i18n::tr("180 Hz (baja latencia, recomendado)"), 180);
    hz_box_->addItem(i18n::tr("200 Hz (máxima respuesta)"), 200);
    hz_box_->addItem(i18n::tr("60 Hz (clásico)"), 60);
    iform->addRow(i18n::tr("Frecuencia entrada / DSU:"), hz_box_);

    rumble_spin_ = new QSpinBox();
    rumble_spin_->setRange(0, 100);
    rumble_spin_->setSingleStep(10);
    rumble_spin_->setSuffix(" %");
    iform->addRow(i18n::tr("Intensidad vibración:"), rumble_spin_);

    auto* tout_row = new QHBoxLayout();
    touch_out_box_ = new QComboBox();
    auto* oref = new QPushButton(i18n::tr("Actualizar"));
    connect(oref, &QPushButton::clicked, this, &MainWindow::refresh_outputs);
    tout_row->addWidget(touch_out_box_, 1);
    tout_row->addWidget(oref);
    iform->addRow(i18n::tr("Salida del táctil:"), tout_row);

    sec_inp->body_layout()->addLayout(iform);
    sec_inp->body_layout()->addWidget(rumble_test_chk_);
    slay->addWidget(sec_inp);

    // Section 5: Connection & app
    auto* sec_app = new CollapsibleSection(i18n::tr("Conexión y aplicación"), false);
    reconnect_chk_ = new QCheckBox(i18n::tr("Reconectar solo si se pierde el GamePad"));
    tray_chk_ = new QCheckBox(i18n::tr("Minimizar a la bandeja del sistema al cerrar la ventana"));
    sec_app->body_layout()->addWidget(reconnect_chk_);
    sec_app->body_layout()->addWidget(tray_chk_);
    slay->addWidget(sec_app);

    // Section 6: Activity log
    auto* sec_log = new CollapsibleSection(i18n::tr("Registro de actividad"), true);
    log_edit_ = new QPlainTextEdit();
    log_edit_->setReadOnly(true);
    log_edit_->setMaximumBlockCount(400);
    log_edit_->setMinimumHeight(110);
    sec_log->body_layout()->addWidget(log_edit_);
    slay->addWidget(sec_log);

    slay->addStretch(1);
    scroll->setWidget(content);
    lay->addWidget(scroll, 1);

    // Connect live config changes
    auto on_change = [this]() {
        if (loading_ui_) return;
        sync_cfg_from_ui();
        update_ui_enabled_states();
        cfg_.save();
        apply_live_if_running();
    };
    for (auto* rb : {mode_monitor_, mode_window_, mode_virtual_, mode_native_, mode_gamepad_})
        connect(rb, &QRadioButton::toggled, this, [on_change](bool checked) { if (checked) on_change(); });
    for (auto* chk : {remember_chk_, hw_scale_chk_, screen_off_chk_, audio_chk_, audio_sink_chk_,
                      audio_sink_def_chk_, input_chk_, touch_chk_, desk_ctrl_chk_, rumble_test_chk_,
                      reconnect_chk_, tray_chk_})
        connect(chk, &QCheckBox::toggled, this, [on_change](bool) { on_change(); });
    connect(kbps_spin_, &QSpinBox::valueChanged, this, [on_change](int) { on_change(); });
    connect(crf_spin_, &QSpinBox::valueChanged, this, [on_change](int) { on_change(); });
    connect(rumble_spin_, &QSpinBox::valueChanged, this, [on_change](int) { on_change(); });
    connect(stick_dz_spin_, &QDoubleSpinBox::valueChanged, this, [on_change](double) { on_change(); });
    connect(abxy_box_, &QComboBox::currentIndexChanged, this, [on_change](int) { on_change(); });
    connect(hz_box_, &QComboBox::currentIndexChanged, this, [on_change](int) { on_change(); });
    connect(desk_key_box_, &QComboBox::currentIndexChanged, this, [on_change](int) { on_change(); });
    connect(touch_out_box_, &QComboBox::currentIndexChanged, this, [on_change](int) { on_change(); });
    connect(audio_dev_box_, &QComboBox::currentIndexChanged, this, [on_change](int) { on_change(); });

    rebuild_profile_combo();
    return root;
}

QWidget* MainWindow::build_gyro_tab() {
    auto* root = new QWidget(this);
    auto* lay = new QVBoxLayout(root);
    lay->setContentsMargins(10, 10, 10, 10);
    lay->setSpacing(10);

    auto* top = new QHBoxLayout();
    auto* conn_btn = new QPushButton(i18n::tr("Conectar el GamePad solo para calibrar"));
    connect(conn_btn, &QPushButton::clicked, this, &MainWindow::ensure_session_running);
    auto* wiz_btn = new QPushButton(i18n::tr("Asistente automático (3 posturas + giros)…"));
    connect(wiz_btn, &QPushButton::clicked, this, [this]() {
        MotionWizardDialog dlg(
            cfg_,
            [this]() { ensure_session_running(); },
            [this](const MotionResult& res) {
                cfg_.axis_map = res.axis_map;
                cfg_.accel_map = (res.accel_map == res.axis_map) ? "" : res.accel_map;
                cfg_.accel_flip = res.accel_flip;
                cfg_.gyro_flip = res.gyro_flip;
                cfg_.gyro_scale = std::round(res.gyro_scale * 10.0) / 10.0;
                cfg_.save();
                load_ui_from_cfg();
                apply_live_if_running();
                gyro_result_lbl_->setText(i18n::tr("Guardado y aplicado en vivo."));
            },
            this);
        dlg.exec();
    });
    bias_lbl_ = new QLabel(i18n::tr("Sesgo: sin datos"));
    top->addWidget(conn_btn);
    top->addWidget(wiz_btn);
    top->addWidget(bias_lbl_, 1);
    lay->addLayout(top);

    auto* scroll = new QScrollArea(root);
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    auto* content = new QWidget();
    auto* slay = new QVBoxLayout(content);
    slay->setSpacing(10);

    auto* sec_help = new CollapsibleSection(i18n::tr("Cómo calibrar"), false);
    sec_help->set_summary(i18n::tr("Guía paso a paso"));
    auto* intro = new QLabel(i18n::tr(
        "<b>Cómo calibrar</b><br>"
        "1) Deja el mando quieto un momento: el sesgo se mide solo (abajo verás «calibrado»).<br>"
        "2) Pulsa «Poner a cero» y gira el mando <b>una vuelta completa (360°)</b> sobre un solo eje, con calma. Pulsa «Calcular escala».<br>"
        "3) Comprueba: gira 90° y mira que marque ≈ 90°. Si en el emulador se mueve al revés, invierte ese eje. Guarda y aplica."));
    intro->setWordWrap(true);
    sec_help->body_layout()->addWidget(intro);
    slay->addWidget(sec_help);

    auto* sec_meter = new CollapsibleSection(i18n::tr("Medidor de giro"), true);
    auto* g = new QGridLayout();
    static constexpr const char* kAxes[3] = {"X", "Y", "Z"};
    for (size_t i = 0; i < 3; ++i) {
        g->addWidget(new QLabel(QString("Eje %1").arg(kAxes[i])), static_cast<int>(i), 0);
        deg_lbl_[i] = new QLabel("0.0 °");
        raw_lbl_[i] = new QLabel("0");
        g->addWidget(deg_lbl_[i], static_cast<int>(i), 1);
        g->addWidget(raw_lbl_[i], static_cast<int>(i), 2);
    }
    real_deg_spin_ = new QDoubleSpinBox();
    real_deg_spin_->setRange(1.0, 3600.0);
    real_deg_spin_->setValue(360.0);
    real_deg_spin_->setSuffix(" °");
    auto* zero_btn = new QPushButton(i18n::tr("Poner a cero"));
    connect(zero_btn, &QPushButton::clicked, this, [this]() {
        gyro_meter_.reset();
        for (size_t i = 0; i < 3; ++i) { deg_lbl_[i]->setText("0.0 °"); raw_lbl_[i]->setText("0"); }
    });
    auto* calc_btn = new QPushButton(i18n::tr("Calcular escala"));
    connect(calc_btn, &QPushButton::clicked, this, [this]() {
        auto sc = gyro_meter_.scale_for(real_deg_spin_->value());
        if (!sc.has_value()) {
            gyro_result_lbl_->setText(i18n::tr("Aún no hay giro medido: pulsa «Poner a cero» y gira el mando."));
            return;
        }
        gyro_scale_spin_->setValue(std::clamp(*sc, 10.0, 2000.0));
        const char ax = "XYZ"[gyro_meter_.dominant_axis()];
        gyro_result_lbl_->setText(QString("Scale: %1 (%2)").arg(*sc, 0, 'f', 1).arg(ax));
    });
    g->addWidget(new QLabel(i18n::tr("Giro real que hiciste:")), 3, 0);
    g->addWidget(real_deg_spin_, 3, 1);
    g->addWidget(zero_btn, 4, 0);
    g->addWidget(calc_btn, 4, 1, 1, 2);
    gyro_result_lbl_ = new QLabel("");
    gyro_result_lbl_->setWordWrap(true);
    g->addWidget(gyro_result_lbl_, 5, 0, 1, 3);
    sec_meter->body_layout()->addLayout(g);
    slay->addWidget(sec_meter);

    auto* sec_sett = new CollapsibleSection(i18n::tr("Ajustes"), true);
    auto* f = new QFormLayout();
    gyro_scale_spin_ = new QDoubleSpinBox();
    gyro_scale_spin_->setRange(10.0, 2000.0);
    gyro_scale_spin_->setDecimals(1);
    gyro_scale_spin_->setSuffix(i18n::tr("  unidades por °/s"));
    f->addRow(i18n::tr("Escala:"), gyro_scale_spin_);

    gyro_dead_spin_ = new QDoubleSpinBox();
    gyro_dead_spin_->setRange(0.0, 10.0);
    gyro_dead_spin_->setSingleStep(0.1);
    gyro_dead_spin_->setSuffix(" °/s");
    f->addRow(i18n::tr("Zona muerta:"), gyro_dead_spin_);

    auto* mrow = new QHBoxLayout();
    static constexpr const char* kRotNames[3] = {"pitch", "yaw", "roll"};
    for (size_t i = 0; i < 3; ++i) {
        map_boxes_[i] = new QComboBox();
        map_boxes_[i]->addItems({"x", "y", "z"});
        mrow->addWidget(new QLabel(QString("%1 ←").arg(kRotNames[i])));
        mrow->addWidget(map_boxes_[i]);
    }
    f->addRow(i18n::tr("Eje del pad para cada giro:"), mrow);

    accel_same_chk_ = new QCheckBox(i18n::tr("El acelerómetro usa el mismo mapa que el giroscopio"));
    f->addRow(accel_same_chk_);

    auto* amrow = new QHBoxLayout();
    static constexpr const char* kAccNames[3] = {"x", "y", "z"};
    for (size_t i = 0; i < 3; ++i) {
        accel_boxes_[i] = new QComboBox();
        accel_boxes_[i]->addItems({"x", "y", "z"});
        amrow->addWidget(new QLabel(QString("accel %1 ←").arg(kAccNames[i])));
        amrow->addWidget(accel_boxes_[i]);
    }
    f->addRow(i18n::tr("Eje del pad para cada eje del acelerómetro:"), amrow);
    connect(accel_same_chk_, &QCheckBox::toggled, this, [this](bool same) {
        for (auto* cb : accel_boxes_) cb->setEnabled(!same);
    });

    auto* grow = new QHBoxLayout();
    auto* arow = new QHBoxLayout();
    for (size_t i = 0; i < 3; ++i) {
        gflip_chk_[i] = new QCheckBox(kAxes[i]);
        aflip_chk_[i] = new QCheckBox(kAxes[i]);
        grow->addWidget(gflip_chk_[i]);
        arow->addWidget(aflip_chk_[i]);
    }
    f->addRow(i18n::tr("Invertir giroscopio:"), grow);
    f->addRow(i18n::tr("Invertir acelerómetro:"), arow);

    auto* apply_btn = new QPushButton(i18n::tr("Guardar y aplicar"));
    connect(apply_btn, &QPushButton::clicked, this, [this]() {
        std::string gmap, amap;
        for (auto* cb : map_boxes_) gmap += cb->currentText().toStdString();
        if (!accel_same_chk_->isChecked()) {
            for (auto* cb : accel_boxes_) amap += cb->currentText().toStdString();
        }
        if (std::set<char>(gmap.begin(), gmap.end()).size() != 3) {
            QMessageBox::warning(this, i18n::tr("Ejes repetidos"),
                                 i18n::tr("Cada giro (pitch, yaw, roll) debe salir de un eje distinto del pad."));
            return;
        }
        if (!amap.empty() && std::set<char>(amap.begin(), amap.end()).size() != 3) {
            QMessageBox::warning(this, i18n::tr("Ejes repetidos"),
                                 i18n::tr("Cada eje del acelerómetro debe salir de un eje distinto del pad."));
            return;
        }
        cfg_.gyro_scale = gyro_scale_spin_->value();
        cfg_.gyro_deadzone = gyro_dead_spin_->value();
        cfg_.axis_map = gmap;
        cfg_.accel_map = amap;
        cfg_.gyro_flip.clear();
        cfg_.accel_flip.clear();
        static constexpr char kLow[3] = {'x', 'y', 'z'};
        for (size_t i = 0; i < 3; ++i) {
            if (gflip_chk_[i]->isChecked()) cfg_.gyro_flip.push_back(kLow[i]);
            if (aflip_chk_[i]->isChecked()) cfg_.accel_flip.push_back(kLow[i]);
        }
        cfg_.save();
        if (session_ && session_->is_running()) {
            session_->apply_live_config(cfg_);
            gyro_result_lbl_->setText(i18n::tr("Guardado y aplicado en vivo."));
        } else {
            gyro_result_lbl_->setText(i18n::tr("Guardado."));
        }
    });
    f->addRow(apply_btn);
    sec_sett->body_layout()->addLayout(f);
    slay->addWidget(sec_sett);
    slay->addStretch(1);
    scroll->setWidget(content);
    lay->addWidget(scroll, 1);
    return root;
}

void MainWindow::setup_tray() {
    if (!QSystemTrayIcon::isSystemTrayAvailable()) return;
    QIcon icon = QIcon::fromTheme("input-gaming");
    if (icon.isNull()) {
        QPixmap pm(32, 32);
        pm.fill(QColor(34, 118, 210));
        icon = QIcon(pm);
    }
    tray_ = new QSystemTrayIcon(icon, this);
    tray_menu_ = new QMenu(this);

    auto* act_show = tray_menu_->addAction(i18n::tr("Mostrar / Ocultar ventana"));
    connect(act_show, &QAction::triggered, this, [this]() {
        if (isVisible()) hide();
        else { showNormal(); raise(); activateWindow(); }
    });
    tray_menu_->addSeparator();

    act_start_ = tray_menu_->addAction(i18n::tr("Iniciar"));
    connect(act_start_, &QAction::triggered, this, [this]() { start_session(false); });
    act_stop_ = tray_menu_->addAction(i18n::tr("Detener"));
    act_stop_->setEnabled(false);
    connect(act_stop_, &QAction::triggered, this, &MainWindow::stop_session);

    tray_profiles_menu_ = tray_menu_->addMenu(i18n::tr("Perfiles"));
    rebuild_tray_profiles();
    tray_menu_->addSeparator();

    act_screen_ = tray_menu_->addAction(i18n::tr("Apagar pantalla"));
    act_screen_->setEnabled(false);
    connect(act_screen_, &QAction::triggered, this, [this]() {
        if (session_ && session_->is_running()) session_->apply_control_commands("screen toggle");
    });

    tray_bright_menu_ = tray_menu_->addMenu(i18n::tr("Brillo"));
    tray_bright_menu_->setEnabled(false);
    for (int lvl = 1; lvl <= 6; ++lvl) {
        auto* act = tray_bright_menu_->addAction(QString::number(lvl));
        connect(act, &QAction::triggered, this, [this, lvl]() {
            if (session_ && session_->is_running()) {
                session_->apply_control_commands("backlight " + std::to_string(lvl));
            }
        });
    }
    tray_menu_->addSeparator();

    auto* act_quit = tray_menu_->addAction(i18n::tr("Salir"));
    connect(act_quit, &QAction::triggered, this, [this]() {
        quitting_ = true;
        stop_session();
        qApp->quit();
    });

    tray_->setContextMenu(tray_menu_);
    connect(tray_, &QSystemTrayIcon::activated, this, [this](QSystemTrayIcon::ActivationReason r) {
        if (r == QSystemTrayIcon::Trigger) {
            if (isVisible()) hide();
            else { showNormal(); raise(); activateWindow(); }
        }
    });
    tray_->setToolTip("WUP Desktop — " + tray_status_);
    tray_->show();
}

void MainWindow::rebuild_profile_combo() {
    if (!profile_box_) return;
    profile_box_->clear();
    profile_box_->addItem(i18n::tr("(Configuración actual)"), "");
    for (const auto& p : Config::builtin_presets()) {
        profile_box_->addItem(i18n::tr(p.label), QString::fromStdString(p.id));
    }
    for (const auto& name : list_profiles()) {
        profile_box_->addItem(QString::fromStdString(name), QString::fromStdString(name));
    }
}

void MainWindow::rebuild_tray_profiles() {
    if (!tray_profiles_menu_) return;
    tray_profiles_menu_->clear();
    for (const auto& p : Config::builtin_presets()) {
        auto* act = tray_profiles_menu_->addAction(i18n::tr(p.label));
        const std::string id = p.id;
        connect(act, &QAction::triggered, this, [this, id]() {
            if (auto loaded = load_profile(id, cfg_)) {
                cfg_ = *loaded;
                cfg_.save();
                load_ui_from_cfg();
                apply_live_if_running();
            }
        });
    }
    const auto user_profs = list_profiles();
    if (!user_profs.empty()) tray_profiles_menu_->addSeparator();
    for (const auto& name : user_profs) {
        auto* act = tray_profiles_menu_->addAction(QString::fromStdString(name));
        connect(act, &QAction::triggered, this, [this, name]() {
            if (auto loaded = load_profile(name, cfg_)) {
                cfg_ = *loaded;
                cfg_.save();
                load_ui_from_cfg();
                apply_live_if_running();
            }
        });
    }
}

void MainWindow::load_ui_from_cfg() {
    loading_ui_ = true;

    if (cfg_.mode == "window") mode_window_->setChecked(true);
    else if (cfg_.mode == "virtual" && caps_.supports_virtual_monitor) mode_virtual_->setChecked(true);
    else if (cfg_.mode == "native" && caps_.supports_native_virtual) mode_native_->setChecked(true);
    else if (cfg_.mode == "gamepad") mode_gamepad_->setChecked(true);
    else mode_monitor_->setChecked(true);

    remember_chk_->setChecked(cfg_.remember_source);
    hw_scale_chk_->setChecked(cfg_.hw_scale);
    kbps_spin_->setValue(std::clamp(cfg_.video_kbps, 2000, 15000));
    crf_spin_->setValue(std::clamp(cfg_.video_crf, 12, 30));
    image_edit_->setText(QString::fromStdString(cfg_.image));
    screen_off_chk_->setChecked(cfg_.screen_off);

    audio_chk_->setChecked(cfg_.audio);
    audio_sink_chk_->setChecked(cfg_.audio_sink);
    audio_sink_def_chk_->setChecked(cfg_.audio_sink_default);

    input_chk_->setChecked(cfg_.input);
    touch_chk_->setChecked(cfg_.touch);
    desk_ctrl_chk_->setChecked(cfg_.desktop_controls);
    desk_key_box_->setCurrentIndex(cfg_.desktop_key == "home" ? 1 : 0);
    abxy_box_->setCurrentIndex(cfg_.abxy_letters ? 1 : 0);
    stick_dz_spin_->setValue(std::round(std::clamp(cfg_.stick_deadzone, 0.0, 0.5) * 100.0));
    int hz_idx = hz_box_->findData(cfg_.input_hz);
    hz_box_->setCurrentIndex(hz_idx >= 0 ? hz_idx : 0);
    rumble_spin_->setValue(std::clamp(cfg_.rumble_strength, 0, 100));
    rumble_test_chk_->setChecked(cfg_.rumble_test);
    reconnect_chk_->setChecked(cfg_.reconnect);
    tray_chk_->setChecked(cfg_.minimize_to_tray);

    // Gyro tab
    gyro_scale_spin_->setValue(std::clamp(cfg_.gyro_scale, 10.0, 2000.0));
    gyro_dead_spin_->setValue(std::clamp(cfg_.gyro_deadzone, 0.0, 10.0));
    for (size_t i = 0; i < 3; ++i) {
        const char gc = (cfg_.axis_map.size() == 3) ? cfg_.axis_map[i] : "xyz"[i];
        map_boxes_[i]->setCurrentText(QString(QChar(gc)));
        const char ac = (cfg_.accel_map.size() == 3) ? cfg_.accel_map[i] : "xyz"[i];
        accel_boxes_[i]->setCurrentText(QString(QChar(ac)));
        gflip_chk_[i]->setChecked(cfg_.gyro_flip.find("xyz"[i]) != std::string::npos);
        aflip_chk_[i]->setChecked(cfg_.accel_flip.find("xyz"[i]) != std::string::npos);
    }
    const bool same = (cfg_.accel_map.size() != 3);
    accel_same_chk_->setChecked(same);
    for (auto* cb : accel_boxes_) cb->setEnabled(!same);

    loading_ui_ = false;
    update_ui_enabled_states();
}

void MainWindow::sync_cfg_from_ui() {
    if (mode_window_->isChecked()) cfg_.mode = "window";
    else if (mode_virtual_->isChecked()) cfg_.mode = "virtual";
    else if (mode_native_->isChecked()) cfg_.mode = "native";
    else if (mode_gamepad_->isChecked()) cfg_.mode = "gamepad";
    else cfg_.mode = "monitor";

    cfg_.remember_source = remember_chk_->isChecked();
    cfg_.hw_scale = hw_scale_chk_->isChecked();
    cfg_.video_kbps = kbps_spin_->value();
    cfg_.video_crf = crf_spin_->value();
    cfg_.image = image_edit_->text().trimmed().toStdString();
    cfg_.screen_off = screen_off_chk_->isChecked();

    cfg_.audio = audio_chk_->isChecked();
    cfg_.audio_sink = audio_sink_chk_->isChecked();
    cfg_.audio_sink_default = audio_sink_def_chk_->isChecked();
    cfg_.audio_device = audio_dev_box_->currentData().toString().toStdString();

    cfg_.input = input_chk_->isChecked();
    cfg_.touch = touch_chk_->isChecked();
    cfg_.touch_output = touch_out_box_->currentData().toString().toStdString();
    cfg_.desktop_controls = desk_ctrl_chk_->isChecked();
    cfg_.desktop_key = desk_key_box_->currentData().toString().toStdString();
    cfg_.abxy_letters = abxy_box_->currentData().toBool();
    cfg_.stick_deadzone = stick_dz_spin_->value() / 100.0;
    cfg_.input_hz = hz_box_->currentData().toInt();
    cfg_.rumble_strength = rumble_spin_->value();
    cfg_.rumble_test = rumble_test_chk_->isChecked();
    cfg_.reconnect = reconnect_chk_->isChecked();
    cfg_.minimize_to_tray = tray_chk_->isChecked();
}

void MainWindow::update_ui_enabled_states() {
    const bool gp_only = mode_gamepad_->isChecked();
    image_edit_->setEnabled(gp_only);
    screen_off_chk_->setEnabled(gp_only);
    audio_sink_chk_->setEnabled(audio_chk_->isChecked());
    audio_sink_def_chk_->setEnabled(audio_chk_->isChecked() && audio_sink_chk_->isChecked());
    audio_dev_box_->setEnabled(audio_chk_->isChecked() && !audio_sink_chk_->isChecked());
    touch_chk_->setEnabled(input_chk_->isChecked() && !gp_only && !mode_window_->isChecked());
    touch_out_box_->setEnabled(touch_chk_->isEnabled() && touch_chk_->isChecked());
    desk_ctrl_chk_->setEnabled(input_chk_->isChecked());
    desk_key_box_->setEnabled(input_chk_->isChecked() && desk_ctrl_chk_->isChecked());
}

void MainWindow::refresh_audio_sources() {
    const std::string prev = cfg_.audio_device;
    loading_ui_ = true;
    audio_dev_box_->clear();
    audio_dev_box_->addItem(i18n::tr("(Salida predeterminada)"), "");
    for (const auto& s : desktop_->list_audio_sources()) {
        audio_dev_box_->addItem(QString::fromStdString(s.description), QString::fromStdString(s.id));
    }
    const int idx = audio_dev_box_->findData(QString::fromStdString(prev));
    audio_dev_box_->setCurrentIndex(idx >= 0 ? idx : 0);
    loading_ui_ = false;
}

void MainWindow::refresh_outputs() {
    const std::string prev = cfg_.touch_output;
    loading_ui_ = true;
    touch_out_box_->clear();
    touch_out_box_->addItem(i18n::tr("(Automático)"), "");
    for (const auto& o : desktop_->list_outputs()) {
        const QString lbl = QString("%1 (%2×%3)").arg(QString::fromStdString(o.name)).arg(o.width).arg(o.height);
        touch_out_box_->addItem(lbl, QString::fromStdString(o.name));
    }
    const int idx = touch_out_box_->findData(QString::fromStdString(prev));
    touch_out_box_->setCurrentIndex(idx >= 0 ? idx : 0);
    loading_ui_ = false;
}

void MainWindow::start_session(bool force_gamepad) {
    if (session_ && session_->is_running()) return;
    sync_cfg_from_ui();
    cfg_.save();

    Config run_cfg = cfg_;
    if (force_gamepad) {
        run_cfg.mode = "gamepad";
        run_cfg.audio = false;
    }

    session_ = std::make_unique<StreamSession>(create_virtual_input());
    ctrl_ipc_.start(Config::default_ctrl_endpoint(), [this](const std::string& cmd) {
        if (session_) session_->apply_control_commands(cmd);
    });

    std::string target_touch_out = run_cfg.touch_output;

    if (run_cfg.mode != "gamepad") {
        video_cap_ = create_video_capture();
        VideoCaptureConfig vcfg;
        vcfg.mode = run_cfg.mode;
        vcfg.output_name = run_cfg.touch_output;
        vcfg.remember_source = run_cfg.remember_source;
        vcfg.hw_scale = run_cfg.hw_scale;
        vcfg.virtual_native = (run_cfg.mode == "native");
        if (!video_cap_->start(
                vcfg,
                [this](const uint8_t* px, PixelFormat fmt, int sw, int sh) {
                    if (session_) session_->push_video_frame(px, fmt, sw, sh);
                },
                [this](const std::string& m) {
                    QMetaObject::invokeMethod(this, [this, m]() {
                        append_log(QString::fromStdString(m));
                    }, Qt::QueuedConnection);
                })) {
            video_cap_.reset();
            session_.reset();
            ctrl_ipc_.stop();
            return;
        }
        if (target_touch_out.empty()) {
            target_touch_out = video_cap_->captured_output_name();
        }
        if (!target_touch_out.empty()) {
            for (const auto& o : desktop_->list_outputs()) {
                if (o.name == target_touch_out && o.width > 0 && o.height > 0) {
                    session_->set_touch_target_rect(o.x, o.y, o.width, o.height);
                    break;
                }
            }
        }
    }

    if (run_cfg.audio) {
        audio_cap_ = create_audio_capture();
        AudioCaptureConfig acfg;
        acfg.device = run_cfg.audio_device;
        acfg.create_virtual_sink = run_cfg.audio_sink;
        acfg.virtual_sink_default = run_cfg.audio_sink_default;
        if (audio_cap_->start(
                acfg,
                [this](const int16_t* s, size_t frames) {
                    if (session_) session_->push_audio_samples(s, frames);
                },
                [this](const std::string& m) {
                    QMetaObject::invokeMethod(this, [this, m]() {
                        append_log(QString::fromStdString(m));
                    }, Qt::QueuedConnection);
                })) {
            session_->mark_audio_enabled(true);
        } else {
            audio_cap_.reset();
        }
    }

    SessionOptions opts;
    opts.config = run_cfg;
    opts.gamepad_only = (run_cfg.mode == "gamepad");
    opts.telemetry = true;

    SessionCallbacks cb;
    cb.on_log = [this](const std::string& m) {
        QMetaObject::invokeMethod(this, [this, m]() {
            append_log(QString::fromStdString(m));
        }, Qt::QueuedConnection);
    };
    cb.on_status = [this](const std::string& s) {
        QMetaObject::invokeMethod(this, [this, s]() {
            on_status(QString::fromStdString(s));
        }, Qt::QueuedConnection);
    };
    cb.on_battery = [this](const BatteryStatus& b) {
        QMetaObject::invokeMethod(this, [this, b]() { on_battery(b); }, Qt::QueuedConnection);
    };
    cb.on_telemetry = [this](const TelemetrySample& t) {
        QMetaObject::invokeMethod(this, [this, t]() { on_telemetry(t); }, Qt::QueuedConnection);
    };
    cb.on_calibrated = [this](int bx, int by, int bz) {
        QMetaObject::invokeMethod(this, [this, bx, by, bz]() {
            status_lbl_->setText(i18n::tr("Conectado · giroscopio calibrado"));
            bias_lbl_->setText(i18n::tr("Sesgo: calibrado (%1, %2, %3)").arg(bx).arg(by).arg(bz));
        }, Qt::QueuedConnection);
    };
    cb.on_touch_ready = [this, target_touch_out, run_cfg](const std::string& dev_id) {
        if (!target_touch_out.empty() && run_cfg.touch && run_cfg.mode != "window" && run_cfg.mode != "gamepad") {
            std::string msg;
            if (desktop_->map_touch_to_output(target_touch_out, dev_id, msg)) {
                QMetaObject::invokeMethod(this, [this, msg]() {
                    append_log(QString::fromStdString(msg));
                }, Qt::QueuedConnection);
            }
        }
    };

    start_btn_->setEnabled(false);
    stop_btn_->setEnabled(true);
    if (act_start_) act_start_->setEnabled(false);
    if (act_stop_) act_stop_->setEnabled(true);
    session_->start(opts, std::move(cb));
}

void MainWindow::stop_session() {
    if (session_) {
        session_->stop();
        session_.reset();
    }
    if (audio_cap_) {
        audio_cap_->stop();
        audio_cap_.reset();
    }
    if (video_cap_) {
        video_cap_->stop();
        video_cap_.reset();
    }
    desktop_->unmap_touch();
    ctrl_ipc_.stop();

    pad_connected_ = false;
    start_btn_->setEnabled(true);
    stop_btn_->setEnabled(false);
    bright_spin_->setEnabled(false);
    screen_btn_->setEnabled(false);
    rumble_pulse_btn_->setEnabled(false);
    if (act_start_) act_start_->setEnabled(true);
    if (act_stop_) act_stop_->setEnabled(false);
    if (act_screen_) act_screen_->setEnabled(false);
    if (tray_bright_menu_) tray_bright_menu_->setEnabled(false);
    status_lbl_->setText(i18n::tr("Detenido"));
    batt_lbl_->setText(i18n::tr("Batería: —"));
    pad_view_->clear_sample();
}

void MainWindow::ensure_session_running() {
    if (!session_ || !session_->is_running()) {
        start_session(true);
    }
}

void MainWindow::apply_live_if_running() {
    if (session_ && session_->is_running()) {
        session_->apply_live_config(cfg_);
    }
}

void MainWindow::append_log(const QString& line) {
    if (log_edit_) log_edit_->appendPlainText(line);
}

void MainWindow::on_status(const QString& st) {
    if (st == "searching") {
        pad_connected_ = false;
        status_lbl_->setText(i18n::tr("Buscando el GamePad… (pulsa - para abrir Stream en el Homebrew Menu)"));
    } else if (st == "connected") {
        pad_connected_ = true;
        status_lbl_->setText(i18n::tr("Conectado al GamePad"));
    } else if (st == "lost") {
        pad_connected_ = false;
        status_lbl_->setText(i18n::tr("Conexión perdida · reconectando…"));
    } else if (st == "nopad") {
        pad_connected_ = false;
        status_lbl_->setText(i18n::tr("No se encontró ningún GamePad (¿Stream abierto, misma red?)"));
        stop_session();
    } else if (st == "closed") {
        pad_connected_ = false;
        status_lbl_->setText(i18n::tr("Desconectado"));
    }
    bright_spin_->setEnabled(pad_connected_);
    screen_btn_->setEnabled(pad_connected_);
    rumble_pulse_btn_->setEnabled(pad_connected_);
    if (act_screen_) act_screen_->setEnabled(pad_connected_);
    if (tray_bright_menu_) tray_bright_menu_->setEnabled(pad_connected_);
    tray_status_ = status_lbl_->text();
    if (tray_) tray_->setToolTip("WUP Desktop — " + tray_status_);
}

void MainWindow::on_battery(const BatteryStatus& b) {
    screen_is_off_ = b.screen_off;
    screen_btn_->setText(b.screen_off ? i18n::tr("Encender pantalla") : i18n::tr("Apagar pantalla"));
    if (act_screen_) act_screen_->setText(screen_btn_->text());
    if (b.backlight >= 1 && b.backlight <= 6 && bright_spin_->value() != b.backlight) {
        bright_spin_->blockSignals(true);
        bright_spin_->setValue(b.backlight);
        bright_spin_->blockSignals(false);
    }
    if (b.battery < 0) {
        batt_lbl_->setText(i18n::tr("Batería: —"));
    } else if (b.charging) {
        batt_lbl_->setText(i18n::tr("Batería: %1 % (cargando)").arg(b.battery));
    } else if (b.plugged) {
        batt_lbl_->setText(i18n::tr("Batería: %1 % (enchufado)").arg(b.battery));
    } else {
        batt_lbl_->setText(i18n::tr("Batería: %1 %").arg(b.battery));
    }
}

void MainWindow::on_telemetry(const TelemetrySample& s) {
    pad_view_->set_sample(s, cfg_.gyro_scale, cfg_.stick_deadzone);
    gyro_meter_.feed(s);
    const auto degs = gyro_meter_.degrees(gyro_scale_spin_->value());
    for (size_t i = 0; i < 3; ++i) {
        deg_lbl_[i]->setText(QString::asprintf("%7.1f °", degs[i]));
        raw_lbl_[i]->setText(QString::asprintf("%8.0f", degs[i] * gyro_scale_spin_->value()));
    }
    if (!s.calibrated) {
        bias_lbl_->setText(i18n::tr("Sesgo: esperando a que el mando esté quieto…"));
    }
}

void MainWindow::run_doctor() {
    append_log("— " + i18n::tr("Comprobando el sistema…") + " —");
    for (const auto& c : desktop_->run_doctor()) {
        const QString tag = c.ok ? "[OK] " : (c.warn ? "[WARN] " : "[FAIL] ");
        append_log(tag + QString::fromStdString(c.name + ": " + c.detail));
        if (!c.hint.empty()) append_log("   -> " + QString::fromStdString(c.hint));
    }
}

} // namespace wup
