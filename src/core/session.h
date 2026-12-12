// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 simonn22
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "core/audiopipe.h"
#include "core/config.h"
#include "core/ctrl_state.h"
#include "core/desktop_ctrl.h"
#include "core/dsu_server.h"
#include "core/types.h"
#include "platform/interfaces.h"

namespace wup {

struct SessionOptions {
    Config config;
    bool gamepad_only = false;
    bool telemetry = false;
    bool debug_input = false;
    bool debug_audio = false;
    bool gyro_test = false;
    std::string target_ip;      // empty = auto-discover first GamePad on LAN
    uint16_t dsu_port = kDsuPort;
};

struct SessionCallbacks {
    std::function<void(const std::string&)> on_log;
    std::function<void(const std::string&)> on_status; // "searching", "connected", "lost", "nopad", "closed", "audio on"
    std::function<void(const BatteryStatus&)> on_battery;
    std::function<void(const TelemetrySample&)> on_telemetry;
    std::function<void(bool)> on_mouse_mode;
    std::function<void(int, int, int)> on_calibrated;
    std::function<void(const std::string&)> on_touch_ready; // touch device id for mapping
};

class StreamSession {
public:
    StreamSession(std::unique_ptr<IVirtualInput> vinput = nullptr);
    ~StreamSession();

    StreamSession(const StreamSession&) = delete;
    StreamSession& operator=(const StreamSession&) = delete;

    // Configures libwupstream encoder environment variables. Call on the main thread
    // before spawning worker/capture threads (POSIX setenv is not thread-safe).
    static void configure_encoder_env(const Config& cfg);

    // Starts the session worker thread. Returns false if already running.
    bool start(const SessionOptions& opts, SessionCallbacks callbacks);

    // Requests clean stop and joins threads.
    void stop();

    bool is_running() const noexcept { return running_.load(); }
    int exit_code() const noexcept { return exit_code_.load(); }

    // Called by IVideoCapture callback (thread-safe, in-memory double-buffered).
    void push_video_frame(const uint8_t* pixels, PixelFormat fmt, int src_w = 0, int src_h = 0);

    // Called by IAudioCapture callback (thread-safe).
    void push_audio_samples(const int16_t* samples_lr, size_t frames);
    void mark_audio_enabled(bool enabled);
    void mark_audio_eof();

    // Thread-safe live config / control updates (same syntax as ctrl.h).
    void apply_control_commands(const std::string& multiline_cmd);
    void apply_live_config(const Config& cfg);
    void set_touch_target_rect(int x, int y, int w, int h);

private:
    void run_loop();
    void log_msg(const std::string& msg);
    void emit_status(const std::string& s);

    std::unique_ptr<IVirtualInput> vinput_;
    DsuServer dsu_;
    AudioRing audio_ring_;

    SessionOptions opts_;
    SessionCallbacks cb_;

    std::atomic<bool> running_{false};
    std::atomic<bool> stop_req_{false};
    std::atomic<bool> audio_enabled_{false};
    std::atomic<int> exit_code_{0};
    std::thread worker_;

    // Video triple-buffer synchronization (write_buf_ filled outside video_mu_)
    std::mutex video_write_mu_;
    std::vector<uint8_t> write_buf_;
    std::mutex video_mu_;
    std::condition_variable video_cv_;
    std::vector<uint8_t> ready_buf_;
    PixelFormat ready_fmt_ = PixelFormat::RGBA;
    bool have_frame_ = false;
    bool video_quit_ = false;
    int last_src_w_ = 0;
    int last_src_h_ = 0;

    // Live control queue
    std::mutex ctrl_mu_;
    std::vector<std::string> pending_ctrl_;
};

} // namespace wup
