// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 simonn22
#include <atomic>
#include <charconv>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  ifndef WINVER
#    define WINVER 0x0A00
#  endif
#  ifndef _WIN32_WINNT
#    define _WIN32_WINNT 0x0A00
#  endif
#  include <windows.h>
#endif

#include <QCoreApplication>
#include <QDir>
#include <QLockFile>
#include <QStandardPaths>
#include <QTimer>

#ifdef WUP_HAS_GUI
#  include <QApplication>
#  include <QMessageBox>
#  include "gui/main_window.h"
#endif

#include "core/config.h"
#include "core/ctrl_ipc.h"
#include "core/motion_check.h"
#include "core/session.h"
#include "platform/interfaces.h"

namespace {

std::atomic<bool> g_sig_stop{false};

void handle_signal(int) {
    g_sig_stop.store(true);
}

bool parse_int_arg(const std::string& s, int& out) noexcept {
    if (s.empty()) return false;
    auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), out);
    return ec == std::errc() && ptr == s.data() + s.size();
}

bool parse_double_arg(const std::string& s, double& out) noexcept {
    if (s.empty()) return false;
    auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), out);
    return ec == std::errc() && ptr == s.data() + s.size() && std::isfinite(out);
}

bool parse_u64_arg(const std::string& s, uint64_t& out) noexcept {
    if (s.empty()) return false;
    int base = 10;
    size_t off = 0;
    if (s.size() > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        base = 16;
        off = 2;
    }
    auto [ptr, ec] = std::from_chars(s.data() + off, s.data() + s.size(), out, base);
    return ec == std::errc() && ptr == s.data() + s.size();
}

std::unique_ptr<QLockFile> acquire_instance_lock() {
    const QString lock_dir = QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    auto lock = std::make_unique<QLockFile>((lock_dir.isEmpty() ? QDir::tempPath() : lock_dir) + "/wup-desktop.lock");
    lock->setStaleLockTime(0);
    if (!lock->tryLock(100)) {
        return nullptr;
    }
    return lock;
}

void print_help() {
    std::printf(
        "WUP Desktop (C++20 / Qt 6) — GamePad de Wii U como segunda pantalla y mando\n\n"
        "Uso:\n"
        "  wup-desktop [opciones]\n\n"
        "Modos:\n"
        "  --gui                     Abrir interfaz grafica (por defecto sin argumentos)\n"
        "  --cli                     Forzar modo consola (monitor real)\n"
        "  --virtual                 Monitor virtual\n"
        "  --virtual-native          Monitor virtual nativo 854x480\n"
        "  --window                  Capturar una ventana concreta\n"
        "  --gamepad-only            Solo mando (sin captura de pantalla)\n"
        "  --motion-check            Calibracion interactiva del giroscopio/acelerometro por DSU\n"
        "  --motion-selftest         Autoprueba del algoritmo de calibracion (sin GamePad)\n"
        "  --doctor                  Diagnostico del sistema\n"
        "  --cleanup                 Limpiar salidas virtuales y restos de sesiones previas\n\n"
        "Opciones de sesion:\n"
        "  --profile NOMBRE          Cargar preset (cemu, steam, second_screen) o perfil guardado\n"
        "  --output NOMBRE           Monitor preferido\n"
        "  --window-id ID            ID/HWND de ventana concreta para --window (decimal o 0xHEX)\n"
        "  --touch-output NOMBRE     Monitor donde asignar el tactil\n"
        "  --image RUTA              Imagen fija para --gamepad-only (PNG/JPG/BMP/RGBA)\n"
        "  --screen-off              Apagar retroiluminacion en --gamepad-only\n"
        "  --audio                   Enviar audio del PC al GamePad\n"
        "  --audio-sink              Crear salida de audio virtual dedicada\n"
        "  --audio-sink-default      Poner la salida virtual como predeterminada\n"
        "  --audio-device ID         Dispositivo/fuente de audio concreta\n"
        "  --hw-scale                Escalado por GPU (VA-API en Linux; D3D11 en Windows)\n"
        "  --video-kbps N            Bitrate maximo H.264 (2000..15000)\n"
        "  --video-crf N             Calidad x264 CRF (12..30)\n"
        "  --input-hz N              Frecuencia de muestreo de entrada / DSU (30..250)\n"
        "  --no-input                Solo video, sin mando/tactil/DSU\n"
        "  --no-touch                Sin pantalla tactil virtual\n"
        "  --no-reconnect            Salir si no aparece o se pierde el GamePad\n"
        "  --no-remember             No recordar monitor del portal Wayland\n"
        "  --desktop-controls        Controles de escritorio con tecla modificadora\n"
        "  --desktop-key tv|home     Tecla modificadora (por defecto tv)\n"
        "  --abxy-letters            A/B/X/Y segun letras Nintendo (por defecto Xbox)\n"
        "  --rumble-strength 0..100  Intensidad de vibracion PWM\n"
        "  --rumble-test             3 pulsos de prueba al conectar\n"
        "  --stick-deadzone F        Zona muerta radial de sticks (0..0.9)\n"
        "  --gyro-scale N            Unidades crudas por grado/segundo\n"
        "  --gyro-deadzone F         Zona muerta del giroscopio (grados/s)\n"
        "  --axis-map XYZ            Mapa de ejes del giroscopio\n"
        "  --accel-map XYZ           Mapa de ejes del acelerometro\n"
        "  --gyro-flip XYZ           Invertir ejes del giroscopio\n"
        "  --accel-flip XYZ          Invertir ejes del acelerometro\n"
        "  --telemetry               Imprimir telemetria T ... en stdout\n"
        "  --debug-input             Imprimir depuracion de sensores\n"
        "  --debug-audio             Imprimir estadisticas de audio cada 5 s\n"
        "  --gyro-test               Medir grados acumulados en consola\n"
        "  --apply                   Guardar resultado de --motion-check\n"
        "  --save-default            Guardar tambien en config/defaults.json\n"
        "  --fix-gyro                En --motion-check, ajustar tambien ejes del giroscopio\n"
        "  --ctrl-send CMD           Enviar comando en vivo a la instancia activa\n"
        "  -h, --help                Mostrar esta ayuda\n");
}

int run_motion_check_cli(const wup::Config& base_cfg, bool apply, bool save_default, bool fix_gyro, double seconds) {
    wup::MotionCurrent cur;
    cur.gmap = base_cfg.axis_map;
    cur.amap = base_cfg.accel_map.empty() ? base_cfg.axis_map : base_cfg.accel_map;
    cur.af = base_cfg.accel_flip;
    cur.gf = base_cfg.gyro_flip;
    cur.scale = base_cfg.gyro_scale;

    std::printf("Ajustes actuales: --axis-map %s --accel-map %s --accel-flip '%s' --gyro-flip '%s' --gyro-scale %g\n",
                cur.gmap.c_str(), cur.amap.c_str(), cur.af.c_str(), cur.gf.c_str(), cur.scale);

    wup::DsuClient dsu(wup::kDsuPort);
    std::printf("Esperando datos DSU de wup-desktop en 127.0.0.1:%u...\n", wup::kDsuPort);
    if (!wup::wait_first_dsu(dsu, 15.0)) {
        std::fprintf(stderr, "No llega nada por DSU. Arranca wup-desktop con el mando virtual activo.\n");
        return 2;
    }
    std::printf("Conectado. Voy a pedirte tres posturas quietas (se detectan solas).\n\n");

    std::array<wup::Vec3, 3> means{};
    std::optional<wup::Vec3> prev;
    const auto& poses = wup::motion_poses();
    for (size_t i = 0; i < 3; ++i) {
        std::printf("Postura %zu/3: pon el GamePad %s. Quieto ~2 s...\n", i + 1, poses[i].description);
        std::fflush(stdout);
        auto m = wup::capture_motion_pose(dsu, prev);
        if (!m) {
            std::fprintf(stderr, "No se detecto una postura estable.\n");
            return 2;
        }
        std::printf("   leido: (%+.2f, %+.2f, %+.2f) g\n", m->x, m->y, m->z);
        means[i] = *m;
        prev = m;
    }

    std::printf("\nAhora gira el GamePad suavemente en todas direcciones durante %.0f s...\n", seconds);
    std::fflush(stdout);
    std::this_thread::sleep_for(std::chrono::seconds(1));
    auto motion = wup::capture_motion_sweep(dsu, seconds);
    if (!motion) return 2;

    const auto res = wup::analyse_motion(means, *motion, cur, fix_gyro,
                                         [](const std::string& s) { std::printf("%s\n", s.c_str()); });
    if (!res.ok) return 1;

    std::printf("\nRecomendados: --axis-map %s --accel-map %s --accel-flip '%s' --gyro-flip '%s' --gyro-scale %.1f\n",
                res.axis_map.c_str(), res.accel_map.c_str(), res.accel_flip.c_str(),
                res.gyro_flip.c_str(), res.gyro_scale);
    if (apply) {
        wup::Config updated = base_cfg;
        updated.axis_map = res.axis_map;
        updated.accel_map = (res.accel_map == res.axis_map) ? "" : res.accel_map;
        updated.accel_flip = res.accel_flip;
        updated.gyro_flip = res.gyro_flip;
        updated.gyro_scale = std::round(res.gyro_scale * 10.0) / 10.0;
        updated.save();
        std::printf("Guardado en %s\n", wup::Config::default_config_path().c_str());
        if (save_default) {
            updated.save_motion_defaults();
            std::printf("Guardado como valor por defecto en %s\n", wup::Config::default_defaults_path().c_str());
        }
    }
    return 0;
}

} // namespace

int main(int argc, char** argv) {
    bool want_gui = (argc == 1);
    bool force_cli = false;
    bool run_doctor = false;
    bool run_cleanup = false;
    bool run_motion = false;
    bool run_motion_selftest = false;
    bool motion_apply = false;
    bool motion_save_def = false;
    bool motion_fix_gyro = false;
    double motion_seconds = 12.0;
    std::string ctrl_send;
    std::string profile_name;
    std::string preferred_output;
    std::string target_ip;
    uint64_t window_handle = 0;

    // Collect CLI overrides to apply on top of Config::load()
    struct CliOverrides {
        std::string mode;
        bool has_mode = false;
        std::optional<bool> remember_source, hw_scale, abxy_letters, touch, screen_off, reconnect;
        std::optional<bool> desktop_controls, audio, audio_sink, audio_sink_default, rumble_test, input;
        std::optional<int> video_kbps, video_crf, input_hz, rumble_strength;
        std::optional<double> gyro_scale, gyro_deadzone, stick_deadzone;
        std::optional<std::string> desktop_key, audio_device, image, axis_map, accel_map, gyro_flip, accel_flip, touch_output;
        bool telemetry = false;
        bool debug_input = false;
        bool debug_audio = false;
        bool gyro_test = false;
    } ov;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        auto next_val = [&](std::string& dst) -> bool {
            if (i + 1 >= argc) {
                std::fprintf(stderr, "Falta valor para %s\n", arg.c_str());
                return false;
            }
            dst = argv[++i];
            return true;
        };

        auto next_int = [&](int& dst) -> bool {
            std::string v;
            if (!next_val(v)) return false;
            if (!parse_int_arg(v, dst)) {
                std::fprintf(stderr, "Valor entero invalido para %s: %s\n", arg.c_str(), v.c_str());
                return false;
            }
            return true;
        };
        auto next_double = [&](double& dst) -> bool {
            std::string v;
            if (!next_val(v)) return false;
            if (!parse_double_arg(v, dst)) {
                std::fprintf(stderr, "Valor numerico invalido para %s: %s\n", arg.c_str(), v.c_str());
                return false;
            }
            return true;
        };

        if (arg == "-h" || arg == "--help") { print_help(); return 0; }
        else if (arg == "--gui") { want_gui = true; }
        else if (arg == "--cli") { want_gui = false; force_cli = true; }
        else if (arg == "--doctor") { want_gui = false; run_doctor = true; }
        else if (arg == "--cleanup") { want_gui = false; run_cleanup = true; }
        else if (arg == "--motion-check") { want_gui = false; run_motion = true; }
        else if (arg == "--motion-selftest") { want_gui = false; run_motion_selftest = true; }
        else if (arg == "--apply") { motion_apply = true; }
        else if (arg == "--save-default") { motion_save_def = true; }
        else if (arg == "--fix-gyro") { motion_fix_gyro = true; }
        else if (arg == "--seconds") { if (!next_double(motion_seconds)) return 2; }
        else if (arg == "--ctrl-send") { want_gui = false; if (!next_val(ctrl_send)) return 2; }
        else if (arg == "--profile") { if (!next_val(profile_name)) return 2; }
        else if (arg == "--output") { if (!next_val(preferred_output)) return 2; }
        else if (arg == "--window-id") {
            std::string v;
            if (!next_val(v)) return 2;
            if (!parse_u64_arg(v, window_handle)) {
                std::fprintf(stderr, "ID de ventana invalido: %s\n", v.c_str());
                return 2;
            }
        }
        else if (arg == "--ip") { if (!next_val(target_ip)) return 2; }
        else if (arg == "--virtual") { want_gui = false; ov.mode = "virtual"; ov.has_mode = true; }
        else if (arg == "--virtual-native") { want_gui = false; ov.mode = "native"; ov.has_mode = true; }
        else if (arg == "--window") { want_gui = false; ov.mode = "window"; ov.has_mode = true; }
        else if (arg == "--gamepad-only" || arg == "--no-video") { want_gui = false; ov.mode = "gamepad"; ov.has_mode = true; }
        else if (arg == "--no-remember") { ov.remember_source = false; }
        else if (arg == "--hw-scale") { ov.hw_scale = true; }
        else if (arg == "--video-kbps") { int v = 0; if (!next_int(v)) return 2; ov.video_kbps = v; }
        else if (arg == "--video-crf") { int v = 0; if (!next_int(v)) return 2; ov.video_crf = v; }
        else if (arg == "--input-hz") { int v = 0; if (!next_int(v)) return 2; ov.input_hz = v; }
        else if (arg == "--no-input") { ov.input = false; }
        else if (arg == "--no-touch") { ov.touch = false; }
        else if (arg == "--screen-off") { ov.screen_off = true; }
        else if (arg == "--no-reconnect") { ov.reconnect = false; }
        else if (arg == "--desktop-controls") { ov.desktop_controls = true; }
        else if (arg == "--desktop-key") { std::string v; if (!next_val(v)) return 2; ov.desktop_key = v; }
        else if (arg == "--abxy-letters") { ov.abxy_letters = true; }
        else if (arg == "--audio") { ov.audio = true; }
        else if (arg == "--audio-sink") { ov.audio = true; ov.audio_sink = true; }
        else if (arg == "--audio-sink-default") { ov.audio = true; ov.audio_sink = true; ov.audio_sink_default = true; }
        else if (arg == "--audio-device") { std::string v; if (!next_val(v)) return 2; ov.audio = true; ov.audio_device = v; }
        else if (arg == "--rumble-test") { ov.rumble_test = true; }
        else if (arg == "--rumble-strength") { int v = 0; if (!next_int(v)) return 2; ov.rumble_strength = v; }
        else if (arg == "--image") { std::string v; if (!next_val(v)) return 2; ov.image = v; }
        else if (arg == "--gyro-scale") { double v = 0; if (!next_double(v)) return 2; ov.gyro_scale = v; }
        else if (arg == "--gyro-deadzone") { double v = 0; if (!next_double(v)) return 2; ov.gyro_deadzone = v; }
        else if (arg == "--stick-deadzone") { double v = 0; if (!next_double(v)) return 2; ov.stick_deadzone = v; }
        else if (arg == "--axis-map") { std::string v; if (!next_val(v)) return 2; ov.axis_map = v; }
        else if (arg == "--accel-map") { std::string v; if (!next_val(v)) return 2; ov.accel_map = v; }
        else if (arg == "--gyro-flip") { std::string v; if (!next_val(v)) return 2; ov.gyro_flip = v; }
        else if (arg == "--accel-flip") { std::string v; if (!next_val(v)) return 2; ov.accel_flip = v; }
        else if (arg == "--touch-output") { std::string v; if (!next_val(v)) return 2; ov.touch_output = v; }
        else if (arg == "--telemetry") { ov.telemetry = true; }
        else if (arg == "--debug-input") { ov.debug_input = true; }
        else if (arg == "--debug-audio") { ov.debug_audio = true; }
        else if (arg == "--gyro-test") { ov.gyro_test = true; }
        else {
            std::fprintf(stderr, "Opcion desconocida: %s (usa --help)\n", arg.c_str());
            return 2;
        }
    }

    if (run_motion_selftest) {
        return wup::motion_check_selftest([](const std::string& s) { std::printf("%s\n", s.c_str()); });
    }

#ifdef WUP_HAS_GUI
    if (want_gui && !force_cli) {
#ifdef _WIN32
        // Hide the standalone console window when launched from Explorer / Start Menu,
        // while keeping console output attached when invoked from cmd.exe / PowerShell.
        DWORD con_pid = 0;
        if (GetConsoleProcessList(&con_pid, 1) == 1) {
            FreeConsole();
        }
#endif
        QApplication app(argc, argv);
        app.setApplicationName("WUP Desktop");
        app.setOrganizationName("wup-desktop");
        auto lock = acquire_instance_lock();
        if (!lock) {
            QMessageBox::warning(nullptr, "WUP Desktop",
                                 "Ya hay una instancia de WUP Desktop en marcha.");
            return 1;
        }
        wup::MainWindow win;
        win.show();
        return app.exec();
    }
#else
    (void)want_gui;
    (void)force_cli;
#endif

#ifdef _WIN32
    // Ensure CLI mode uses physical display coordinates for Windows Touch Injection.
    // DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 == (HANDLE)-4.
    if (HMODULE u32 = GetModuleHandleW(L"user32.dll")) {
        using SetDpiFn = BOOL(WINAPI*)(void*);
        void* raw = reinterpret_cast<void*>(GetProcAddress(u32, "SetProcessDpiAwarenessContext"));
        if (auto fn = reinterpret_cast<SetDpiFn>(raw)) {
            fn(reinterpret_cast<void*>(static_cast<intptr_t>(-4)));
        }
    }
#endif

    QCoreApplication app(argc, argv);
    app.setApplicationName("WUP Desktop");
    app.setOrganizationName("wup-desktop");

    if (!ctrl_send.empty()) {
        const bool ok = wup::CtrlIpcServer::send_command(ctrl_send);
        if (!ok) std::fprintf(stderr, "No hay ninguna instancia activa escuchando comandos.\n");
        return ok ? 0 : 1;
    }

    auto desktop = wup::create_desktop_env();
    if (run_cleanup) {
        desktop->cleanup_leftovers([](const std::string& m) { std::fprintf(stderr, "%s\n", m.c_str()); });
        return 0;
    }
    if (run_doctor) {
        const auto checks = desktop->run_doctor();
        bool any_fail = false;
        for (const auto& c : checks) {
            const char* icon = c.ok ? "[OK]  " : (c.warn ? "[WARN]" : "[FAIL]");
            std::printf("%s %s: %s\n", icon, c.name.c_str(), c.detail.c_str());
            if (!c.hint.empty()) std::printf("       -> %s\n", c.hint.c_str());
            if (!c.ok && !c.warn) any_fail = true;
        }
        return any_fail ? 1 : 0;
    }

    wup::Config cfg = wup::Config::load();
    if (!profile_name.empty()) {
        auto loaded = wup::load_profile(profile_name, cfg);
        if (!loaded) {
            std::fprintf(stderr, "Perfil o preset desconocido: %s\n", profile_name.c_str());
            return 2;
        }
        cfg = *loaded;
    }
    if (ov.has_mode) cfg.mode = ov.mode;
    if (ov.remember_source) cfg.remember_source = *ov.remember_source;
    if (ov.hw_scale) cfg.hw_scale = *ov.hw_scale;
    if (ov.video_kbps) cfg.video_kbps = *ov.video_kbps;
    if (ov.video_crf) cfg.video_crf = *ov.video_crf;
    if (ov.input_hz) cfg.input_hz = *ov.input_hz;
    if (ov.abxy_letters) cfg.abxy_letters = *ov.abxy_letters;
    if (ov.touch) cfg.touch = *ov.touch;
    if (ov.screen_off) cfg.screen_off = *ov.screen_off;
    if (ov.reconnect) cfg.reconnect = *ov.reconnect;
    if (ov.desktop_controls) cfg.desktop_controls = *ov.desktop_controls;
    if (ov.desktop_key) cfg.desktop_key = *ov.desktop_key;
    if (ov.audio) cfg.audio = *ov.audio;
    if (ov.audio_sink) cfg.audio_sink = *ov.audio_sink;
    if (ov.audio_sink_default) cfg.audio_sink_default = *ov.audio_sink_default;
    if (ov.audio_device) cfg.audio_device = *ov.audio_device;
    if (ov.rumble_test) cfg.rumble_test = *ov.rumble_test;
    if (ov.rumble_strength) cfg.rumble_strength = *ov.rumble_strength;
    if (ov.input) cfg.input = *ov.input;
    if (ov.image) cfg.image = *ov.image;
    if (ov.gyro_scale) cfg.gyro_scale = *ov.gyro_scale;
    if (ov.gyro_deadzone) cfg.gyro_deadzone = *ov.gyro_deadzone;
    if (ov.stick_deadzone) cfg.stick_deadzone = *ov.stick_deadzone;
    if (ov.axis_map) cfg.axis_map = *ov.axis_map;
    if (ov.accel_map) cfg.accel_map = *ov.accel_map;
    if (ov.gyro_flip) cfg.gyro_flip = *ov.gyro_flip;
    if (ov.accel_flip) cfg.accel_flip = *ov.accel_flip;
    if (ov.touch_output) cfg.touch_output = *ov.touch_output;

    if (run_motion) {
        return run_motion_check_cli(cfg, motion_apply, motion_save_def, motion_fix_gyro, motion_seconds);
    }

    // Single-instance lock
    auto lock = acquire_instance_lock();
    if (!lock) {
        std::fprintf(stderr, "Ya hay una instancia de wup-desktop en marcha.\n");
        return 1;
    }

    std::signal(SIGINT, handle_signal);
    std::signal(SIGTERM, handle_signal);

    // Configure encoder environment variables before spawning capture/session threads.
    wup::StreamSession::configure_encoder_env(cfg);

    wup::StreamSession session(wup::create_virtual_input());
    wup::CtrlIpcServer ctrl_ipc;
    ctrl_ipc.start(wup::Config::default_ctrl_endpoint(), [&](const std::string& cmd) {
        session.apply_control_commands(cmd);
    });

    std::unique_ptr<wup::IVideoCapture> video_cap;
    std::unique_ptr<wup::IAudioCapture> audio_cap;
    std::string target_touch_output = cfg.touch_output;
    std::string touch_dev_id;
    bool touch_mapped = false;
    int touch_map_attempts = 0;
    const bool touch_enabled = (cfg.input && cfg.touch && cfg.mode != "window" && cfg.mode != "gamepad");
    QTimer touch_map_timer;
    touch_map_timer.setInterval(250);

    auto try_map_touch = [&]() {
        if (!touch_enabled || touch_mapped) {
            touch_map_timer.stop();
            return;
        }
        if (target_touch_output.empty() && video_cap) {
            target_touch_output = video_cap->captured_output_name();
        }
        ++touch_map_attempts;
        constexpr int kMaxAttempts = 40;
        if (target_touch_output.empty()) {
            if (touch_map_attempts >= kMaxAttempts) {
                touch_map_timer.stop();
                std::fprintf(stderr, "%s\n", desktop->manual_touch_hint().c_str());
            }
            return;
        }
        std::string msg;
        if (desktop->map_touch_to_output(target_touch_output, touch_dev_id, msg)) {
            touch_mapped = true;
            touch_map_timer.stop();
            std::fprintf(stderr, "%s\n", msg.c_str());
            return;
        }
        if (touch_map_attempts >= kMaxAttempts) {
            touch_map_timer.stop();
            std::fprintf(stderr, "No pude asignar el tactil a %s (%s).\n%s\n",
                         target_touch_output.c_str(), msg.c_str(), desktop->manual_touch_hint().c_str());
        }
    };
    QObject::connect(&touch_map_timer, &QTimer::timeout, &app, [&]() { try_map_touch(); });

    if (cfg.mode != "gamepad") {
        video_cap = wup::create_video_capture();
        wup::VideoCaptureConfig vcfg;
        vcfg.mode = cfg.mode;
        vcfg.output_name = preferred_output.empty() ? cfg.capture_output : preferred_output;
        vcfg.window_handle = window_handle;
        vcfg.remember_source = cfg.remember_source;
        vcfg.hw_scale = cfg.hw_scale;
        vcfg.virtual_native = (cfg.mode == "native");
        vcfg.on_ended = [](const std::string& reason) {
            if (!reason.empty()) std::fprintf(stderr, "Captura de video detenida: %s\n", reason.c_str());
            g_sig_stop.store(true);
        };
        vcfg.on_output_rect = [&](const std::string& out_name, int x, int y, int w, int h) {
            if (cfg.touch_output.empty() && !out_name.empty()) {
                if (w > 0 && h > 0) session.set_touch_target_rect(x, y, w, h);
                QMetaObject::invokeMethod(&app, [&, out_name]() {
                    if (target_touch_output.empty()) {
                        target_touch_output = out_name;
                        if (touch_enabled && !touch_mapped && !touch_dev_id.empty()) {
                            try_map_touch();
                        }
                    }
                }, Qt::QueuedConnection);
            }
        };
        if (!video_cap->start(
                vcfg,
                [&](const uint8_t* px, wup::PixelFormat fmt, int sw, int sh) {
                    session.push_video_frame(px, fmt, sw, sh);
                },
                [](const std::string& m) { std::fprintf(stderr, "%s\n", m.c_str()); })) {
            return 1;
        }
        if (target_touch_output.empty()) {
            target_touch_output = video_cap->captured_output_name();
        }
        // Set Windows touch target monitor geometry if known
        if (!target_touch_output.empty()) {
            for (const auto& o : desktop->list_outputs()) {
                if (o.name == target_touch_output && o.width > 0 && o.height > 0) {
                    session.set_touch_target_rect(o.x, o.y, o.width, o.height);
                    break;
                }
            }
        }
    }

    if (cfg.audio) {
        audio_cap = wup::create_audio_capture();
        wup::AudioCaptureConfig acfg;
        acfg.device = cfg.audio_device;
        acfg.create_virtual_sink = cfg.audio_sink;
        acfg.virtual_sink_default = cfg.audio_sink_default;
        if (audio_cap->start(
                acfg,
                [&](const int16_t* s, size_t frames) { session.push_audio_samples(s, frames); },
                [](const std::string& m) { std::fprintf(stderr, "%s\n", m.c_str()); })) {
            session.mark_audio_enabled(true);
        }
    }

    wup::SessionOptions sopts;
    sopts.config = cfg;
    sopts.gamepad_only = (cfg.mode == "gamepad");
    sopts.telemetry = ov.telemetry;
    sopts.debug_input = ov.debug_input;
    sopts.debug_audio = ov.debug_audio;
    sopts.gyro_test = ov.gyro_test;
    sopts.target_ip = target_ip;

    wup::SessionCallbacks scb;
    scb.on_log = [](const std::string& m) { std::fprintf(stderr, "%s\n", m.c_str()); };
    scb.on_status = [](const std::string& s) {
        std::printf("S %s\n", s.c_str());
        std::fflush(stdout);
    };
    scb.on_battery = [](const wup::BatteryStatus& b) {
        std::printf("S battery %d %d %d %d %d\n", b.battery, b.charging ? 1 : 0, b.plugged ? 1 : 0,
                    b.backlight, b.screen_off ? 1 : 0);
        std::fflush(stdout);
    };
    scb.on_calibrated = [](int bx, int by, int bz) {
        std::printf("S calibrated %d %d %d\n", bx, by, bz);
        std::fflush(stdout);
    };
    scb.on_mouse_mode = [](bool on) {
        std::printf("S mouse %d\n", on ? 1 : 0);
        std::fflush(stdout);
    };
    scb.on_telemetry = [](const wup::TelemetrySample& t) {
        std::printf("T %lld %05x %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d\n",
                    static_cast<long long>(t.t_sec * 1000.0), t.buttons,
                    t.lx, t.ly, t.rx, t.ry, t.touched ? 1 : 0, t.tx, t.ty,
                    t.accel[0], t.accel[1], t.accel[2], t.gyro[0], t.gyro[1], t.gyro[2],
                    t.bias[0], t.bias[1], t.bias[2], t.calibrated ? 1 : 0);
        std::fflush(stdout);
    };
    scb.on_touch_ready = [&](const std::string& dev_id) {
        QMetaObject::invokeMethod(&app, [&, dev_id]() {
            if (!touch_enabled) return;
            touch_dev_id = dev_id;
            touch_mapped = false;
            touch_map_attempts = 0;
            try_map_touch();
            if (!touch_mapped) touch_map_timer.start();
        }, Qt::QueuedConnection);
    };

    session.start(sopts, std::move(scb));

    QTimer poll;
    QObject::connect(&poll, &QTimer::timeout, [&]() {
        if (g_sig_stop.load() || !session.is_running()) {
            app.quit();
        }
    });
    poll.start(100);
    app.exec();

    // Stop capture producers BEFORE stopping/destroying StreamSession.
    touch_map_timer.stop();
    ctrl_ipc.stop();
    if (audio_cap) audio_cap->stop();
    if (video_cap) video_cap->stop();
    session.stop();
    desktop->unmap_touch();
    return session.exit_code();
}
