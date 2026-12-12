// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 simonn22
#pragma once

#include <map>
#include <optional>
#include <string>
#include <vector>

#include "platform/interfaces.h"

namespace wup {

struct LinuxEnvInfo {
    std::string session_type;   // "wayland", "x11", "unknown"
    std::string desktop;        // "kde", "gnome", "hyprland", "sway", "cosmic", "wlroots", "xfce", ...
    std::string raw_desktop;
    std::string label;
    std::string portal_backend;
};

// Pure testable helpers (ported from desktop.py / doctor.py)
LinuxEnvInfo detect_linux_environment(const std::map<std::string, std::string>* custom_env = nullptr);
std::vector<OutputInfo> parse_kscreen_output_infos(const std::string& text);
std::vector<OutputInfo> parse_hyprctl_monitors(const std::string& text);
std::vector<OutputInfo> parse_sway_outputs(const std::string& text);
std::vector<OutputInfo> parse_wlr_randr(const std::string& text);
std::vector<OutputInfo> parse_xrandr_outputs(const std::string& text);
std::string parse_sway_touch_identifier(const std::string& text);
std::string parse_hyprctl_touch_device(const std::string& text);
std::vector<std::pair<std::string, std::string>> parse_xinput_list(const std::string& text);
std::optional<uint64_t> parse_xwininfo_id(const std::string& text);
std::vector<AudioSourceInfo> parse_pactl_sources(const std::string& text);
bool firewalld_ports_cover(const std::string& ports_text);
std::string match_output_by_geometry(const std::vector<OutputInfo>& outputs,
                                     std::optional<std::pair<int, int>> pos,
                                     std::optional<std::pair<int, int>> size);

// Virtual monitor & audio sink helpers used by LinuxVideoCapture / LinuxAudioCapture
struct LinuxVirtualMonitor {
    std::string backend;      // "krfb", "sway", "hyprland"
    std::string output_name;
    long long pid = 0;
    bool destroyed = false;

    void destroy();
    ~LinuxVirtualMonitor() { destroy(); }
};

std::unique_ptr<LinuxVirtualMonitor> create_linux_native_virtual_monitor(
    const LinuxEnvInfo& env, int width, int height, std::string& error);

struct LinuxVirtualAudioSink {
    bool set_default = false;
    std::string module_id;
    std::string prev_default;
    std::string monitor_source;

    bool create(std::string& error);
    void destroy();
    ~LinuxVirtualAudioSink() { destroy(); }
};

std::string linux_default_audio_monitor();
std::optional<uint64_t> linux_pick_x11_window(std::string& error);

std::unique_ptr<IVirtualInput> create_linux_virtual_input();
std::unique_ptr<IVideoCapture> create_linux_video_capture();
std::unique_ptr<IAudioCapture> create_linux_audio_capture();
std::unique_ptr<IDesktopEnv> create_linux_desktop_env();

} // namespace wup
