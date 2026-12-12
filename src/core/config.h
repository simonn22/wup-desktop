// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 simonn22
#pragma once

#include <array>
#include <optional>
#include <string>
#include <vector>

#include "core/types.h"

namespace wup {

struct BuiltinPreset {
    std::string id;
    std::string label;
};

struct Config {
    std::string mode = "monitor";       // "monitor", "window", "virtual", "native", "gamepad"
    bool remember_source = true;
    bool hw_scale = false;
    int video_kbps = 10000;
    int video_crf = 18;
    int input_hz = 180;
    bool abxy_letters = false;
    bool touch = true;
    bool screen_off = false;
    bool reconnect = true;
    bool desktop_controls = false;
    std::string desktop_key = "tv";     // "tv" or "home"
    std::string language;               // "", "es", "en"
    bool minimize_to_tray = false;
    bool audio = false;
    bool audio_sink = false;
    bool audio_sink_default = false;
    std::string audio_device;
    bool rumble_test = false;
    int rumble_strength = 100;
    bool input = true;
    std::string image;
    double gyro_scale = 131.0;
    double gyro_deadzone = 0.8;
    double stick_deadzone = 0.08;
    std::string axis_map = "xyz";
    std::string accel_map;
    std::string gyro_flip;
    std::string accel_flip;
    std::string capture_output;
    std::string touch_output;

    static std::string default_config_dir();
    static std::string default_config_path();
    static std::string default_profiles_dir();
    static std::string default_defaults_path();
    static std::string default_ctrl_endpoint();

    static Config load(const std::string& path = {}, const std::string& defaults_path = {});
    bool overlay_json_file(const std::string& path);
    bool save(const std::string& path = {}) const;
    bool save_motion_defaults(const std::string& defaults_path = {}) const;

    bool apply_builtin_preset(const std::string& id);
    static const std::vector<BuiltinPreset>& builtin_presets();
    static bool is_valid_mode(const std::string& m);
    static bool is_valid_axes_flip(const std::string& s);
    static bool is_valid_axis_map(const std::string& s);
};

std::string profile_slug(const std::string& name);
std::vector<std::string> list_profiles(const std::string& profiles_dir = {});
std::string save_profile(const std::string& name, const Config& cfg, const std::string& profiles_dir = {});
std::optional<Config> load_profile(const std::string& name,
                                   const std::optional<Config>& base_cfg = std::nullopt,
                                   const std::string& profiles_dir = {});
bool delete_profile(const std::string& name, const std::string& profiles_dir = {});

std::vector<std::string> live_config_commands(const Config& cfg);
std::vector<std::string> pressed_button_names(uint32_t wupstream_mask);

class GyroMeter {
public:
    void reset() noexcept {
        raw_seconds_ = {0.0, 0.0, 0.0};
        has_last_t_ = false;
        last_t_ = 0.0;
    }

    void feed(const TelemetrySample& sample) noexcept {
        if (!sample.calibrated) {
            last_t_ = sample.t_sec;
            has_last_t_ = true;
            return;
        }
        if (has_last_t_) {
            const double dt = sample.t_sec - last_t_;
            if (dt > 0.0 && dt < 0.25) {
                for (size_t i = 0; i < 3; ++i) {
                    raw_seconds_[i] += static_cast<double>(sample.gyro[i] - sample.bias[i]) * dt;
                }
            }
        }
        last_t_ = sample.t_sec;
        has_last_t_ = true;
    }

    std::array<double, 3> degrees(double scale) const noexcept {
        if (scale <= 0.0) return {0.0, 0.0, 0.0};
        return {raw_seconds_[0] / scale, raw_seconds_[1] / scale, raw_seconds_[2] / scale};
    }

    size_t dominant_axis() const noexcept {
        size_t best = 0;
        for (size_t i = 1; i < 3; ++i) {
            if (std::abs(raw_seconds_[i]) > std::abs(raw_seconds_[best])) best = i;
        }
        return best;
    }

    std::optional<double> scale_for(double real_degrees) const noexcept {
        if (real_degrees <= 0.0) return std::nullopt;
        const double raw = std::abs(raw_seconds_[dominant_axis()]);
        if (raw < 1.0) return std::nullopt;
        return raw / real_degrees;
    }

    double leakage() const noexcept {
        const size_t d = dominant_axis();
        const double main_val = std::abs(raw_seconds_[d]);
        const double denom = (main_val > 0.0) ? main_val : 1.0;
        double other_max = 0.0;
        for (size_t i = 0; i < 3; ++i) {
            if (i != d) other_max = std::max(other_max, std::abs(raw_seconds_[i]));
        }
        return other_max / denom;
    }

private:
    std::array<double, 3> raw_seconds_{0.0, 0.0, 0.0};
    bool has_last_t_ = false;
    double last_t_ = 0.0;
};

} // namespace wup
