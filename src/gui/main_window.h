// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 simonn22
#pragma once

#include <array>
#include <atomic>
#include <memory>
#include <thread>

#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QLabel>
#include <QLineEdit>
#include <QMainWindow>
#include <QMenu>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QSpinBox>
#include <QSystemTrayIcon>
#include <QTabWidget>
#include <QTimer>

#include "core/config.h"
#include "core/ctrl_ipc.h"
#include "core/session.h"
#include "gui/pad_view.h"
#include "platform/interfaces.h"

namespace wup {

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(QWidget* parent = nullptr);
    ~MainWindow() override;

protected:
    void closeEvent(QCloseEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;

private:
    QWidget* build_home_tab();
    QWidget* build_gyro_tab();
    void setup_tray();
    void rebuild_profile_combo();
    void rebuild_tray_profiles();
    void update_profile_delete_enabled();

    void load_ui_from_cfg();
    void sync_cfg_from_ui();
    void schedule_save();
    void flush_pending_save();
    void update_ui_enabled_states();
    void update_telemetry_active();
    void refresh_audio_sources();
    void refresh_outputs();
    void refresh_windows();

    void start_session(bool force_gamepad = false);
    void stop_session(const QString& final_status = {});
    void ensure_session_running();
    void apply_live_if_running();
    void try_map_touch_step();

    void append_log(const QString& line);
    void on_status(const QString& st);
    void on_battery(const BatteryStatus& b);
    void on_telemetry(const TelemetrySample& s);
    void run_doctor();
    void run_cleanup();

    Config cfg_;
    DesktopCapabilities caps_;
    std::unique_ptr<IDesktopEnv> desktop_;
    std::unique_ptr<IVideoCapture> video_cap_;
    std::unique_ptr<IAudioCapture> audio_cap_;
    std::unique_ptr<StreamSession> session_;
    CtrlIpcServer ctrl_ipc_;

    GyroMeter gyro_meter_;
    bool pad_connected_ = false;
    bool screen_is_off_ = false;
    bool starting_ = false;
    bool quitting_ = false;
    bool loading_ui_ = false;
    bool telemetry_active_ = false;
    std::atomic<bool> doctor_running_{false};
    std::thread doctor_thread_;
    QTimer* save_timer_ = nullptr;
    QTimer* touch_map_timer_ = nullptr;
    std::string touch_dev_id_;
    std::string target_touch_out_;
    bool touch_session_enabled_ = false;
    bool touch_mapped_ = false;
    int touch_map_attempts_ = 0;
    QString tray_status_;
    QString tray_batt_;

    // Top-level tabs & language selector
    QTabWidget* tabs_ = nullptr;
    QComboBox* lang_box_ = nullptr;
    PadView* pad_view_ = nullptr;

    // Home tab controls
    QComboBox* profile_box_ = nullptr;
    QPushButton* del_prof_btn_ = nullptr;
    QRadioButton* mode_monitor_ = nullptr;
    QRadioButton* mode_window_ = nullptr;
    QRadioButton* mode_virtual_ = nullptr;
    QRadioButton* mode_native_ = nullptr;
    QRadioButton* mode_gamepad_ = nullptr;
    QWidget* capture_out_row_ = nullptr;
    QComboBox* capture_out_box_ = nullptr;
    QWidget* window_row_ = nullptr;
    QComboBox* window_box_ = nullptr;

    QCheckBox* remember_chk_ = nullptr;
    QCheckBox* hw_scale_chk_ = nullptr;
    QSpinBox* kbps_spin_ = nullptr;
    QSpinBox* crf_spin_ = nullptr;
    QLineEdit* image_edit_ = nullptr;
    QCheckBox* screen_off_chk_ = nullptr;

    QCheckBox* audio_chk_ = nullptr;
    QCheckBox* audio_sink_chk_ = nullptr;
    QCheckBox* audio_sink_def_chk_ = nullptr;
    QComboBox* audio_dev_box_ = nullptr;

    QCheckBox* input_chk_ = nullptr;
    QCheckBox* touch_chk_ = nullptr;
    QComboBox* touch_out_box_ = nullptr;
    QComboBox* abxy_box_ = nullptr;
    QDoubleSpinBox* stick_dz_spin_ = nullptr;
    QComboBox* hz_box_ = nullptr;
    QSpinBox* rumble_spin_ = nullptr;
    QCheckBox* rumble_test_chk_ = nullptr;
    QCheckBox* desk_ctrl_chk_ = nullptr;
    QComboBox* desk_key_box_ = nullptr;
    QCheckBox* reconnect_chk_ = nullptr;
    QCheckBox* tray_chk_ = nullptr;

    QPushButton* start_btn_ = nullptr;
    QPushButton* stop_btn_ = nullptr;
    QPushButton* doctor_btn_ = nullptr;
    QPushButton* cleanup_btn_ = nullptr;
    QLabel* status_lbl_ = nullptr;
    QLabel* batt_lbl_ = nullptr;
    QSpinBox* bright_spin_ = nullptr;
    QPushButton* screen_btn_ = nullptr;
    QPushButton* rumble_pulse_btn_ = nullptr;
    QPlainTextEdit* log_edit_ = nullptr;

    // Gyro tab controls
    QLabel* bias_lbl_ = nullptr;
    std::array<QLabel*, 3> deg_lbl_{};
    std::array<QLabel*, 3> raw_lbl_{};
    QDoubleSpinBox* real_deg_spin_ = nullptr;
    QLabel* gyro_result_lbl_ = nullptr;
    QDoubleSpinBox* gyro_scale_spin_ = nullptr;
    QDoubleSpinBox* gyro_dead_spin_ = nullptr;
    std::array<QComboBox*, 3> map_boxes_{};
    QCheckBox* accel_same_chk_ = nullptr;
    std::array<QComboBox*, 3> accel_boxes_{};
    std::array<QCheckBox*, 3> gflip_chk_{};
    std::array<QCheckBox*, 3> aflip_chk_{};

    // System tray
    QSystemTrayIcon* tray_ = nullptr;
    QMenu* tray_menu_ = nullptr;
    QMenu* tray_profiles_menu_ = nullptr;
    QMenu* tray_bright_menu_ = nullptr;
    QAction* act_start_ = nullptr;
    QAction* act_stop_ = nullptr;
    QAction* act_screen_ = nullptr;
};

} // namespace wup
