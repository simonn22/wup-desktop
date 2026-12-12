// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 simonn22
#include "core/session.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>

#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#  include <mmsystem.h>
#else
#  include <sys/resource.h>
#endif

#include "core/default_image.h"
#include "core/padmap.h"
#include "wupstream.h"

namespace wup {

namespace {

using SteadyClock = std::chrono::steady_clock;

double now_sec() {
    return std::chrono::duration<double>(SteadyClock::now().time_since_epoch()).count();
}

uint64_t now_us_mono() {
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::microseconds>(SteadyClock::now().time_since_epoch()).count());
}

void set_env_var(const char* name, const std::string& val) {
#ifdef _WIN32
    _putenv_s(name, val.c_str());
#else
    setenv(name, val.c_str(), 1);
#endif
}

bool input_same(const wupstream_input_t& a, const wupstream_input_t& b) noexcept {
    return a.buttons == b.buttons &&
           a.lx == b.lx && a.ly == b.ly && a.rx == b.rx && a.ry == b.ry &&
           a.touched == b.touched && a.tx == b.tx && a.ty == b.ty &&
           a.accel[0] == b.accel[0] && a.accel[1] == b.accel[1] && a.accel[2] == b.accel[2] &&
           a.gyro[0] == b.gyro[0] && a.gyro[1] == b.gyro[1] && a.gyro[2] == b.gyro[2];
}

int s24le(const uint8_t* p) noexcept {
    int v = p[0] | (p[1] << 8) | (p[2] << 16);
    return (v & 0x800000) ? v - 0x1000000 : v;
}

} // namespace

StreamSession::StreamSession(std::unique_ptr<IVirtualInput> vinput)
    : vinput_(std::move(vinput)) {}

StreamSession::~StreamSession() {
    stop();
}

void StreamSession::log_msg(const std::string& msg) {
    if (cb_.on_log) cb_.on_log(msg);
}

void StreamSession::emit_status(const std::string& s) {
    if (cb_.on_status) cb_.on_status(s);
}

void StreamSession::configure_encoder_env(const Config& cfg) {
    if (cfg.mode == "gamepad") return;
    const int kbps = std::clamp(cfg.video_kbps, 2000, 15000);
    const int crf = std::clamp(cfg.video_crf, 12, 30);
    set_env_var("WUPSTREAM_KBPS", std::to_string(kbps));
    set_env_var("WUPSTREAM_CRF", std::to_string(crf));
}

bool StreamSession::start(const SessionOptions& opts, SessionCallbacks callbacks) {
    if (running_.exchange(true)) return false;
    if (worker_.joinable()) {
        worker_.join();
    }
    opts_ = opts;
    cb_ = std::move(callbacks);
    stop_req_.store(false);
    exit_code_.store(0);
    audio_ring_.reset();
    {
        std::lock_guard<std::mutex> wlk(video_write_mu_);
        write_buf_.assign(kFrameBytes, 0);
        std::lock_guard<std::mutex> lk(video_mu_);
        ready_buf_.assign(kFrameBytes, 0);
        have_frame_ = false;
        video_quit_ = false;
        last_src_w_ = 0;
        last_src_h_ = 0;
    }
    worker_ = std::thread([this]() { run_loop(); });
    return true;
}

void StreamSession::stop() {
    stop_req_.store(true);
    {
        std::lock_guard<std::mutex> lk(video_mu_);
        video_quit_ = true;
    }
    video_cv_.notify_all();
    if (worker_.joinable()) {
        worker_.join();
    }
    running_.store(false);
}

void StreamSession::push_video_frame(const uint8_t* pixels, PixelFormat fmt, int src_w, int src_h) {
    if (!pixels || stop_req_.load()) return;
    bool rect_changed = false;
    TouchRect rect{};
    {
        std::lock_guard<std::mutex> wlk(video_write_mu_);
        if (write_buf_.size() != kFrameBytes) write_buf_.resize(kFrameBytes);
        std::memcpy(write_buf_.data(), pixels, kFrameBytes);
        {
            std::lock_guard<std::mutex> lk(video_mu_);
            write_buf_.swap(ready_buf_);
            ready_fmt_ = fmt;
            have_frame_ = true;
            if (src_w > 0 && src_h > 0 && (src_w != last_src_w_ || src_h != last_src_h_)) {
                last_src_w_ = src_w;
                last_src_h_ = src_h;
                rect = compute_touch_rect(src_w, src_h);
                rect_changed = true;
            }
        }
    }
    video_cv_.notify_one();
    if (rect_changed) {
        std::ostringstream oss;
        oss.imbue(std::locale::classic());
        oss << "touch-rect " << rect.x0 << ' ' << rect.y0 << ' ' << rect.x1 << ' ' << rect.y1;
        apply_control_commands(oss.str());
    }
}

void StreamSession::push_audio_samples(const int16_t* samples_lr, size_t frames) {
    if (!audio_enabled_.load()) return;
    audio_ring_.push(samples_lr, frames);
}

void StreamSession::mark_audio_enabled(bool enabled) {
    audio_enabled_.store(enabled);
    if (enabled) emit_status("audio on");
}

void StreamSession::mark_audio_eof() {
    audio_ring_.mark_eof();
}

void StreamSession::apply_control_commands(const std::string& multiline_cmd) {
    if (multiline_cmd.empty()) return;
    std::lock_guard<std::mutex> lk(ctrl_mu_);
    pending_ctrl_.push_back(multiline_cmd);
}

void StreamSession::apply_live_config(const Config& cfg) {
    std::string joined;
    for (const auto& line : live_config_commands(cfg)) {
        joined += line;
        joined.push_back('\n');
    }
    apply_control_commands(joined);
}

void StreamSession::set_touch_target_rect(int x, int y, int w, int h) {
    if (vinput_) vinput_->set_touch_target_rect(x, y, w, h);
}

void StreamSession::run_loop() {
#ifdef _WIN32
    timeBeginPeriod(1);
#else
    (void)setpriority(PRIO_PROCESS, 0, -5);
#endif

    const Config& cfg = opts_.config;
    const bool no_video = opts_.gamepad_only || cfg.mode == "gamepad";
    const bool use_input = cfg.input;
    const bool use_touch = cfg.touch && !no_video && cfg.mode != "window";
    const bool reconnect = cfg.reconnect;
    const bool desktop_enabled = cfg.desktop_controls;
    const bool screen_off_opt = cfg.screen_off && no_video;
    const int input_hz = std::clamp(cfg.input_hz, 30, 250);
    const uint32_t desktop_mod = (cfg.desktop_key == "home") ? WUPSTREAM_HOME : WUPSTREAM_TV;

    CtrlState ctrl;
    ctrl.stick_deadzone = static_cast<float>(std::clamp(cfg.stick_deadzone, 0.0, 0.9));
    ctrl.gyro_dps_per_unit = (cfg.gyro_scale > 1.0) ? static_cast<float>(1.0 / cfg.gyro_scale) : kDefaultGyroToDps;
    ctrl.gyro_deadzone = static_cast<float>(std::max(0.0, cfg.gyro_deadzone));
    ctrl_parse_map(ctrl.axis_map, cfg.axis_map);
    if (ctrl_parse_map(ctrl.accel_map, cfg.accel_map)) ctrl.have_accel_map = true;
    ctrl_parse_flips(ctrl.gyro_sign, cfg.gyro_flip);
    ctrl_parse_flips(ctrl.accel_sign, cfg.accel_flip);
    ctrl.abxy_letters = cfg.abxy_letters;
    ctrl.rumble_strength = std::clamp(cfg.rumble_strength, 0, 100);
    ctrl.telemetry = opts_.telemetry;

    std::vector<uint8_t> out_buf(kFrameBytes, 0);
    if (no_video) {
        std::string img_err;
        if (cfg.image.empty() || !load_static_image_rgba(cfg.image, out_buf, img_err)) {
            if (!cfg.image.empty() && !img_err.empty()) log_msg(img_err + "; se usa la imagen por defecto.");
            draw_default_gamepad_image(out_buf);
        }
    }

    if (cfg.screen_off && !no_video) {
        log_msg("--screen-off solo tiene sentido en modo solo mando; lo ignoro.");
    }

    struct DeskCtx {
        wupstream* pad = nullptr;
        int backlight = 3;
        bool off = false;
        bool mouse_on = false;
        int mouse_pulse = 0;
    } dctx;

    DesktopControls desk;
    bool desk_on = false;
    int sessions = 0;
    bool said_searching = false;
    double audio_report = now_sec();
    const auto tick_dur = std::chrono::nanoseconds(static_cast<int64_t>(1e9 / input_hz + 0.5));
    const int cal_win = std::max(15, static_cast<int>(input_hz * 0.75 + 0.5));

    while (!stop_req_.load()) {
        if (!said_searching) {
            log_msg("Buscando un GamePad (pulsa - para abrir Stream en el Homebrew Menu)...");
            emit_status("searching");
            said_searching = true;
        }
        const char* ip_arg = opts_.target_ip.empty() ? nullptr : opts_.target_ip.c_str();
        wupstream* pad = nullptr;
        constexpr int kOpenSliceMs = 500;
        const double search_deadline = reconnect ? 0.0 : (now_sec() + 30.0);
        while (!stop_req_.load()) {
            pad = wupstream_open(ip_arg, kOpenSliceMs, "WUP Desktop");
            if (pad) break;
            if (!reconnect && now_sec() >= search_deadline) break;
        }
        if (stop_req_.load()) {
            if (pad) wupstream_close(pad);
            break;
        }
        if (!pad) {
            if (!reconnect) {
                log_msg("No se encontro ningun GamePad en la red.");
                emit_status("nopad");
                exit_code_.store(1);
                break;
            }
            continue;
        }
        said_searching = false;
        audio_ring_.reset();
        log_msg(sessions ? "GamePad reconectado." : "GamePad conectado.");
        emit_status("connected");

        if (sessions == 0 && use_input) {
            if (vinput_) {
                vinput_->set_rumble_strength(ctrl.rumble_strength);
                vinput_->init(ctrl.abxy_letters, use_touch, [this](const std::string& m) { log_msg(m); });
                if (use_touch && cb_.on_touch_ready) {
                    cb_.on_touch_ready(vinput_->touch_device_id());
                }
            }
            if (dsu_.start(opts_.dsu_port)) {
                log_msg("Servidor DSU (giroscopio) en 127.0.0.1:" + std::to_string(opts_.dsu_port));
            }
            if (desktop_enabled) {
                if (vinput_ && vinput_->enable_desktop_controls([this](const std::string& m) { log_msg(m); })) {
                    DesktopControls::Callbacks dcb;
                    dcb.on_action = [this](DesktopAction a) {
                        if (vinput_) vinput_->tap_desktop_action(a);
                    };
                    dcb.on_backlight = [&dctx](int delta) {
                        if (!dctx.pad) return;
                        if (delta == 0 || dctx.off) {
                            dctx.off = (delta == 0) ? !dctx.off : false;
                            wupstream_backlight(dctx.pad, dctx.off ? 0 : dctx.backlight, 0);
                            return;
                        }
                        const int l = std::clamp(dctx.backlight + delta, 1, 6);
                        if (l != dctx.backlight) {
                            wupstream_backlight(dctx.pad, l, 0);
                            dctx.backlight = l;
                        }
                    };
                    dcb.on_mouse_mode = [this, &dctx](bool on) {
                        dctx.mouse_on = on;
                        dctx.mouse_pulse = on ? 2 : 1;
                        if (!on && vinput_) vinput_->release_mouse();
                        log_msg(on
                            ? "Modo raton activado (stick izq: cursor, der: rueda, A/ZR: izq, B/ZL: der, X: medio, L/R: atras/adelante)."
                            : "Modo raton desactivado.");
                        if (cb_.on_mouse_mode) cb_.on_mouse_mode(on);
                    };
                    desk.init(desktop_mod, std::move(dcb));
                    desk_on = true;
                    const std::string mod_name = (desktop_mod == WUPSTREAM_TV) ? "TV" : "HOME";
                    log_msg("Controles de escritorio: " + mod_name + " solo = lanzador; " + mod_name +
                            " + PLUS/MINUS volumen, X silencio, A play/pausa, izq/der pista, R3 captura, "
                            "arriba/abajo brillo, ZL pantalla, L3 modo raton.");
                }
            }
        } else if (sessions == 0 && desktop_enabled && !use_input) {
            log_msg("--desktop-controls necesita los dispositivos virtuales (sin --no-input).");
        }
        sessions++;

        dctx.pad = pad;
        dctx.off = false;
        bool pending_off = screen_off_opt;

        // Gyro bias calibration state
        constexpr int kStillTol = 300;
        constexpr int kNearTol = 1000;
        constexpr int kNearTolFirst = 3000;
        std::array<double, 3> win_sum{0.0, 0.0, 0.0};
        std::array<int, 3> ref{0, 0, 0};
        std::array<float, 3> bias{0.0f, 0.0f, 0.0f};
        int win_n = 0;
        bool calibrated = false;

        const double session_t0 = now_sec();
        double prev_t = session_t0;
        double next_audio_t = session_t0;
        double next_telem_t = session_t0;
        double last_debug_t = session_t0 - 1.0;
        double pulse_until = 0.0;
        double last_batt_t = -100.0;
        std::array<double, 3> acc_deg{0.0, 0.0, 0.0};
        std::array<double, 3> acc_raw{0.0, 0.0, 0.0};
        uint64_t last_dsu_us = 0;
        int last_rumble = 0;
        bool have_prev_in = false;
        int last_batt = -2, last_chg = -1, last_plug = -1, last_bl = -1, last_off = -1;

        PadState last_st{};
        wupstream_input_t prev_in{};
        wupstream_input_t in{};

        std::atomic<bool> video_failed{false};
        std::thread video_thread;

        if (!no_video) {
            {
                std::lock_guard<std::mutex> lk(video_mu_);
                video_quit_ = false;
            }
            video_thread = std::thread([&]() {
                bool sent_any = false;
                PixelFormat fmt = PixelFormat::RGBA;
                for (;;) {
                    {
                        std::unique_lock<std::mutex> lk(video_mu_);
                        video_cv_.wait(lk, [&]() {
                            return have_frame_ || video_quit_ || stop_req_.load() || !sent_any;
                        });
                        if (video_quit_ || stop_req_.load()) break;
                        if (have_frame_) {
                            out_buf.swap(ready_buf_);
                            fmt = ready_fmt_;
                            have_frame_ = false;
                        }
                    }
                    const int lib_fmt = (fmt == PixelFormat::BGRA) ? WUPSTREAM_BGRA : WUPSTREAM_RGBA;
                    if (wupstream_frame(pad, out_buf.data(), kVideoWidth * 4, lib_fmt) < 0) {
                        video_failed.store(true);
                        break;
                    }
                    sent_any = true;
                }
            });
        } else {
            if (wupstream_frame(pad, out_buf.data(), kVideoWidth * 4, WUPSTREAM_RGBA) < 0) {
                dctx.pad = nullptr;
                wupstream_close(pad);
                if (stop_req_.load() || !reconnect) break;
                log_msg("Se perdio la conexion con el GamePad; reconectando...");
                emit_status("lost");
                continue;
            }
        }

        auto next_tick = SteadyClock::now();
        bool input_lost = false;
        bool audio_lost = false;

        while (!stop_req_.load() && !video_failed.load()) {
            if (wupstream_input(pad, &in) != 0) {
                input_lost = true;
                break;
            }
            const auto cur_tp = SteadyClock::now();
            if (cur_tp - next_tick > std::chrono::milliseconds(100)) {
                next_tick = cur_tp;
            }
            const double t = std::chrono::duration<double>(cur_tp.time_since_epoch()).count();
            const double dt = t - prev_t;
            const uint64_t now_us = now_us_mono();
            const long long now_ms = static_cast<long long>(now_us / 1000ull);
            prev_t = t;

            const bool in_changed = !have_prev_in || !input_same(in, prev_in);
            prev_in = in;
            have_prev_in = true;

            if (in.backlight > 0 && !dctx.off) dctx.backlight = in.backlight;
            if (pending_off && in.backlight > 0) {
                wupstream_backlight(pad, 0, 0);
                dctx.off = true;
                pending_off = false;
                log_msg("Pantalla del GamePad apagada.");
            }

            // Drain live control commands
            {
                std::vector<std::string> cmds;
                {
                    std::lock_guard<std::mutex> lk(ctrl_mu_);
                    if (!pending_ctrl_.empty()) cmds.swap(pending_ctrl_);
                }
                for (const auto& block : cmds) {
                    ctrl_apply_lines(ctrl, block);
                }
                if (ctrl.req_abxy) {
                    if (use_input && vinput_) vinput_->set_abxy_letters(ctrl.abxy_letters);
                    ctrl.req_abxy = false;
                }
                if (ctrl.req_rumble_strength) {
                    if (use_input && vinput_) vinput_->set_rumble_strength(ctrl.rumble_strength);
                    ctrl.req_rumble_strength = false;
                }
                if (ctrl.req_backlight > 0) {
                    dctx.backlight = ctrl.req_backlight;
                    dctx.off = false;
                    pending_off = false;
                    wupstream_backlight(pad, dctx.backlight, 0);
                    ctrl.req_backlight = 0;
                }
                if (ctrl.req_screen >= 0) {
                    if (ctrl.req_screen == 2) dctx.off = !dctx.off;
                    else dctx.off = (ctrl.req_screen == 0);
                    pending_off = false;
                    wupstream_backlight(pad, dctx.off ? 0 : dctx.backlight, 0);
                    ctrl.req_screen = -1;
                }
                if (ctrl.req_rumble_pulse) {
                    pulse_until = t + 0.25;
                    ctrl.req_rumble_pulse = false;
                }
            }

            // Battery & backlight notifications
            {
                const int chg = in.charging ? 1 : 0;
                const int plug = in.plugged ? 1 : 0;
                const int off_i = dctx.off ? 1 : 0;
                const bool batt_moved = (last_batt == -2) ||
                                        (in.battery < 0 && last_batt >= 0) ||
                                        (in.battery >= 0 && last_batt < 0) ||
                                        std::abs(in.battery - last_batt) >= 2 ||
                                        (in.battery <= 15 && in.battery != last_batt);
                if (batt_moved || chg != last_chg || plug != last_plug ||
                    dctx.backlight != last_bl || off_i != last_off || (t - last_batt_t >= 15.0)) {
                    if (cb_.on_battery) {
                        cb_.on_battery(BatteryStatus{in.battery, chg != 0, plug != 0, dctx.backlight, dctx.off});
                    }
                    last_batt = in.battery;
                    last_chg = chg;
                    last_plug = plug;
                    last_bl = dctx.backlight;
                    last_off = off_i;
                    last_batt_t = t;
                }
            }

            // Gyro stationary bias estimation
            bool is_near = true;
            for (size_t i = 0; i < 3; ++i) {
                const float centre = calibrated ? bias[i] : 0.0f;
                const float tol = calibrated ? static_cast<float>(kNearTol) : static_cast<float>(kNearTolFirst);
                if (std::fabs(static_cast<float>(in.gyro[i]) - centre) > tol) is_near = false;
            }
            bool still = is_near && (win_n > 0);
            for (size_t i = 0; i < 3; ++i) {
                if (win_n > 0 && std::abs(in.gyro[i] - ref[i]) > kStillTol) still = false;
            }
            if (!still) {
                win_n = 0;
                for (size_t i = 0; i < 3; ++i) {
                    win_sum[i] = 0.0;
                    ref[i] = in.gyro[i];
                }
            }
            if (is_near) {
                for (size_t i = 0; i < 3; ++i) win_sum[i] += in.gyro[i];
                if (++win_n >= cal_win) {
                    for (size_t i = 0; i < 3; ++i) {
                        const float avg = static_cast<float>(win_sum[i] / win_n);
                        bias[i] = calibrated ? (bias[i] + (avg - bias[i]) * 0.5f) : avg;
                        win_sum[i] = 0.0;
                    }
                    if (!calibrated) {
                        char buf[128];
                        std::snprintf(buf, sizeof(buf), "Giroscopio calibrado (sesgo %.0f, %.0f, %.0f).",
                                      bias[0], bias[1], bias[2]);
                        log_msg(buf);
                        if (cb_.on_calibrated) {
                            cb_.on_calibrated(static_cast<int>(std::lround(bias[0])),
                                              static_cast<int>(std::lround(bias[1])),
                                              static_cast<int>(std::lround(bias[2])));
                        }
                    }
                    calibrated = true;
                    win_n = 0;
                }
            }

            if (opts_.gyro_test && calibrated) {
                if (in.buttons & WUPSTREAM_A) {
                    acc_deg = {0.0, 0.0, 0.0};
                    acc_raw = {0.0, 0.0, 0.0};
                }
                for (size_t i = 0; i < 3; ++i) {
                    const double g = static_cast<double>(in.gyro[i]) - static_cast<double>(bias[i]);
                    acc_raw[i] += g * dt;
                    acc_deg[i] += g * ctrl.gyro_dps_per_unit * dt;
                }
                if (t - last_debug_t >= 0.2) {
                    last_debug_t = t;
                    char buf[256];
                    std::snprintf(buf, sizeof(buf),
                                  "girado: x=%7.1f  y=%7.1f  z=%7.1f grados | crudo*s: %8.0f %8.0f %8.0f  (A = cero)",
                                  acc_deg[0], acc_deg[1], acc_deg[2], acc_raw[0], acc_raw[1], acc_raw[2]);
                    log_msg(buf);
                }
            }

            if (use_input) {
                wupstream_input_t eff = in;
                if (desk_on) {
                    eff.buttons &= ~desk.update(in.buttons, t);
                    if (dctx.mouse_pulse) {
                        pulse_until = t + (dctx.mouse_pulse == 2 ? 0.14 : 0.06);
                        dctx.mouse_pulse = 0;
                    }
                }
                PadState st = pad_from_lib(eff, bias, ctrl.gyro_dps_per_unit, ctrl.stick_deadzone);
                pad_apply_touch_rect(st, ctrl.touch_rect);
                for (size_t i = 0; i < 3; ++i) {
                    if (!calibrated || std::fabs(st.gyro[i]) < ctrl.gyro_deadzone) st.gyro[i] = 0.0f;
                }
                remap_and_flip(st.gyro, ctrl.axis_map, ctrl.gyro_sign);
                remap_and_flip(st.accel, ctrl.have_accel_map ? ctrl.accel_map : ctrl.axis_map, ctrl.accel_sign);

                const bool send_dsu = in_changed || (now_us >= last_dsu_us && (now_us - last_dsu_us >= 16000ull));
                if (send_dsu) last_dsu_us = now_us;

                if (desk_on && desk.is_mouse_mode()) {
                    if (!desk.is_modifier_down() && vinput_) vinput_->update_mouse(st, dt);
                    PadState neutral = st;
                    neutral.btn = 0;
                    neutral.lx = neutral.ly = neutral.rx = neutral.ry = 0.0f;
                    if (vinput_) {
                        vinput_->update_gamepad(neutral);
                        vinput_->update_touch(neutral);
                    }
                    dsu_.poll_and_send(neutral, now_us, send_dsu);
                    last_st = neutral;
                } else {
                    if (vinput_) {
                        vinput_->update_gamepad(st);
                        vinput_->update_touch(st);
                    }
                    dsu_.poll_and_send(st, now_us, send_dsu);
                    last_st = st;
                }
            }

            // Rumble motor
            {
                int want = (use_input && vinput_) ? vinput_->poll_rumble(now_ms) : 0;
                if (cfg.rumble_test) {
                    const double el = t - session_t0;
                    if (el >= 0.5 && el < 0.5 + 3.0 * 0.8 && std::fmod(el - 0.5, 0.8) < 0.3) want = 1;
                }
                if (t < pulse_until) want = 1;
                if (want != last_rumble) {
                    wupstream_rumble(pad, want);
                    last_rumble = want;
                }
            }

            // Telemetry callback (60 Hz)
            if (ctrl.telemetry && t >= next_telem_t) {
                next_telem_t += 1.0 / 60.0;
                if (t - next_telem_t > 0.1) next_telem_t = t + 1.0 / 60.0;
                if (cb_.on_telemetry) {
                    TelemetrySample ts{};
                    ts.t_sec = t;
                    ts.buttons = in.buttons;
                    ts.lx = in.lx; ts.ly = in.ly; ts.rx = in.rx; ts.ry = in.ry;
                    ts.touched = (in.touched != 0);
                    ts.tx = in.tx; ts.ty = in.ty;
                    ts.accel = {in.accel[0], in.accel[1], in.accel[2]};
                    ts.gyro = {in.gyro[0], in.gyro[1], in.gyro[2]};
                    ts.bias = {
                        static_cast<int>(std::lround(bias[0])),
                        static_cast<int>(std::lround(bias[1])),
                        static_cast<int>(std::lround(bias[2])),
                    };
                    ts.calibrated = calibrated;
                    cb_.on_telemetry(ts);
                }
            }

            if (opts_.debug_input && !opts_.gyro_test && t - last_debug_t >= 0.2) {
                last_debug_t = t;
                char buf[320];
                std::snprintf(buf, sizeof(buf),
                              "btn=%05x L=(%d,%d) R=(%d,%d) touch=%d(%d,%d) accel=(%d,%d,%d) gyro=(%d,%d,%d)",
                              in.buttons, in.lx, in.ly, in.rx, in.ry, in.touched, in.tx, in.ty,
                              in.accel[0], in.accel[1], in.accel[2], in.gyro[0], in.gyro[1], in.gyro[2]);
                log_msg(buf);
                const uint8_t* r = in.report;
                std::snprintf(buf, sizeof(buf),
                              "  informe crudo: accel(z,x,y)=(%d,%d,%d) gyro(@21,@24,@27)=(%d,%d,%d) botones=%02x %02x %02x",
                              static_cast<int16_t>(r[15] | (r[16] << 8)),
                              static_cast<int16_t>(r[17] | (r[18] << 8)),
                              static_cast<int16_t>(r[19] | (r[20] << 8)),
                              s24le(&r[21]), s24le(&r[24]), s24le(&r[27]), r[2], r[3], r[80]);
                log_msg(buf);
            }

            // Audio exact NTSC 60000/1001 Hz pacing (48000 / (60000/1001) == 800.8 frames/tick)
            if (audio_enabled_.load()) {
                constexpr double kAudioTickSec = 1001.0 / 60000.0;
                while (t >= next_audio_t) {
                    int16_t chunk[802 * 2];
                    const int n = audio_ring_.next_count();
                    audio_ring_.take(chunk, n);
                    if (wupstream_audio(pad, chunk, n)) {
                        audio_lost = true;
                        break;
                    }
                    next_audio_t += kAudioTickSec;
                    if (t - next_audio_t > 0.1) next_audio_t = t + kAudioTickSec;
                }
                if (audio_lost) break;
                if (opts_.debug_audio && t - audio_report >= 5.0) {
                    audio_report = t;
                    const auto st = audio_ring_.stats();
                    char buf[160];
                    std::snprintf(buf, sizeof(buf), "audio: enviado=%lu recortado=%lu vaciados=%lu%s",
                                  st.sent, st.dropped, st.underruns, st.eof ? " (la fuente se cerro)" : "");
                    log_msg(buf);
                }
            }

            next_tick += tick_dur;
            std::this_thread::sleep_until(next_tick);
        }

        if (video_thread.joinable()) {
            {
                std::lock_guard<std::mutex> lk(video_mu_);
                video_quit_ = true;
            }
            video_cv_.notify_all();
            video_thread.join();
        }

        dctx.pad = nullptr;
        if (dctx.mouse_on) {
            if (vinput_) vinput_->release_mouse();
            dctx.mouse_on = false;
            if (desk_on) desk.set_mouse_mode(false);
            if (cb_.on_mouse_mode) cb_.on_mouse_mode(false);
        }
        const bool link_dead = video_failed.load() || input_lost || audio_lost;
        if (!link_dead) {
            if (dctx.off) {
                wupstream_backlight(pad, dctx.backlight, 0);
                dctx.off = false;
            }
            if (last_rumble) wupstream_rumble(pad, 0);
        } else {
            dctx.off = false;
        }
        if (use_input) {
            PadState idle{};
            idle.accel = last_st.accel;
            if (vinput_) {
                vinput_->update_gamepad(idle);
                vinput_->update_touch(idle);
            }
            dsu_.poll_and_send(idle, now_us_mono(), true);
        }
        wupstream_close(pad);

        if (stop_req_.load() || !reconnect) break;
        log_msg("Se perdio la conexion con el GamePad; reconectando...");
        emit_status("lost");
    }

    dsu_.stop();
    if (vinput_) vinput_->close();
    emit_status("closed");
    running_.store(false);

#ifdef _WIN32
    timeEndPeriod(1);
#endif
}

} // namespace wup
