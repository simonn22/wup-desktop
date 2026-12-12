// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 simonn22
#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "core/types.h"

namespace wup {

struct OutputInfo {
    std::string name;
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
    double scale = 1.0;
    bool primary = false;
    bool is_virtual = false;
};

struct WindowInfo {
    uint64_t handle = 0;
    std::string title;
    std::string app_id;
};

struct AudioSourceInfo {
    std::string id;
    std::string description;
    bool is_monitor = false;
    bool is_process = false;
};

struct DoctorCheck {
    std::string name;
    bool ok = true;
    bool warn = false;
    std::string detail;
    std::string hint;
};

struct DesktopCapabilities {
    std::string os_name;            // "Linux" / "Windows"
    std::string session_type;       // "wayland", "x11", "win32"
    std::string desktop_name;       // "kde", "gnome", "hyprland", "sway", "windows", ...
    bool supports_virtual_monitor = false;
    bool supports_native_virtual = false;
    bool supports_window_capture = true;
    bool supports_hw_scale = false;
    bool supports_audio_sink = false;
    bool supports_per_app_audio = false;
    bool supports_touch_mapping = true;
    bool supports_remember_source = false;
};

struct VideoCaptureConfig {
    std::string mode = "monitor";   // "monitor", "window", "virtual", "native"
    std::string output_name;        // preferred monitor (empty = portal / primary)
    uint64_t window_handle = 0;     // preferred window (0 = picker / active)
    bool remember_source = true;
    bool hw_scale = false;
    bool virtual_native = false;
    // Optional notification when capture stream stops unexpectedly (EOS / window closed / error).
    std::function<void(const std::string& reason)> on_ended;
    // Optional notification when backend resolves the captured output name and desktop rect.
    std::function<void(const std::string& name, int x, int y, int w, int h)> on_output_rect;
};

struct AudioCaptureConfig {
    std::string device;             // source id or process pid/name on Windows (empty = default loopback)
    bool create_virtual_sink = false;
    bool virtual_sink_default = false;
};

using VideoFrameCallback = std::function<void(const uint8_t* pixels, PixelFormat fmt, int src_w, int src_h)>;
using AudioSamplesCallback = std::function<void(const int16_t* samples_lr, size_t frames)>;
using LogCallback = std::function<void(const std::string&)>;

class IVideoCapture {
public:
    virtual ~IVideoCapture() = default;
    virtual bool start(const VideoCaptureConfig& cfg,
                       VideoFrameCallback on_frame,
                       LogCallback on_log) = 0;
    virtual void stop() = 0;
    virtual std::string captured_output_name() const { return {}; }
    virtual TouchRect active_touch_rect() const { return {0.0f, 0.0f, 1.0f, 1.0f}; }
};

class IAudioCapture {
public:
    virtual ~IAudioCapture() = default;
    virtual bool start(const AudioCaptureConfig& cfg,
                       AudioSamplesCallback on_samples,
                       LogCallback on_log) = 0;
    virtual void stop() = 0;
};

class IVirtualInput {
public:
    virtual ~IVirtualInput() = default;
    virtual bool init(bool abxy_letters, bool enable_touch, LogCallback on_log) = 0;
    virtual void close() = 0;
    virtual bool enable_desktop_controls(LogCallback on_log) = 0;

    virtual void update_gamepad(const PadState& state) = 0;
    virtual void update_touch(const PadState& state) = 0;
    virtual void tap_desktop_action(DesktopAction action) = 0;
    virtual void update_mouse(const PadState& state, double dt_sec) = 0;
    virtual void release_mouse() = 0;

    virtual int poll_rumble(long long now_ms) = 0;
    virtual void set_rumble_strength(int strength_pct) = 0;
    virtual void set_abxy_letters(bool abxy_letters) = 0;
    virtual void set_touch_target_rect(int x, int y, int width, int height) {
        (void)x; (void)y; (void)width; (void)height;
    }
    virtual std::string touch_device_id() const { return {}; }
};

class IDesktopEnv {
public:
    virtual ~IDesktopEnv() = default;
    virtual DesktopCapabilities capabilities() const = 0;
    virtual std::vector<OutputInfo> list_outputs() = 0;
    virtual std::vector<WindowInfo> list_windows() = 0;
    virtual std::vector<AudioSourceInfo> list_audio_sources() = 0;
    virtual bool map_touch_to_output(const std::string& output_name,
                                     const std::string& touch_dev_id,
                                     std::string& message) = 0;
    virtual void unmap_touch() = 0;
    virtual std::string manual_touch_hint() const = 0;
    virtual std::vector<DoctorCheck> run_doctor() = 0;
    virtual void cleanup_leftovers(LogCallback on_log) = 0;
};

std::unique_ptr<IVirtualInput> create_virtual_input();
std::unique_ptr<IVideoCapture> create_video_capture();
std::unique_ptr<IAudioCapture> create_audio_capture();
std::unique_ptr<IDesktopEnv> create_desktop_env();

} // namespace wup
