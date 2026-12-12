// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 simonn22
#pragma once

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <string>
#include <string_view>

#include "core/padmap.h"
#include "core/types.h"

namespace wup {

inline bool parse_float_c(std::string_view sv, float& out) noexcept {
    while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t')) sv.remove_prefix(1);
    while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r')) sv.remove_suffix(1);
    if (sv.empty()) return false;
    auto [ptr, ec] = std::from_chars(sv.data(), sv.data() + sv.size(), out);
    return ec == std::errc() && ptr == sv.data() + sv.size();
}

struct CtrlState {
    float stick_deadzone = 0.08f;
    float gyro_dps_per_unit = kDefaultGyroToDps;
    float gyro_deadzone = 0.8f;
    std::array<int, 3> axis_map{0, 1, 2};
    std::array<int, 3> accel_map{0, 1, 2};
    bool have_accel_map = false;
    std::array<float, 3> gyro_sign{1.0f, 1.0f, 1.0f};
    std::array<float, 3> accel_sign{1.0f, 1.0f, 1.0f};
    bool abxy_letters = false;
    int rumble_strength = 100;
    bool telemetry = false;
    TouchRect touch_rect{0.0f, 0.0f, 1.0f, 1.0f};

    // One-shot requests consumed by StreamSession
    bool req_abxy = false;
    bool req_rumble_strength = false;
    int req_backlight = 0;   // 0 = none, 1..6 = apply brightness & turn on
    int req_screen = -1;     // -1 = none, 0 = off, 1 = on, 2 = toggle
    bool req_rumble_pulse = false;
};

inline void ctrl_parse_flips(std::array<float, 3>& sign, std::string_view axes) noexcept {
    sign = {1.0f, 1.0f, 1.0f};
    if (axes.empty() || axes == "none" || axes == "-") return;
    for (char c : axes) {
        if (c >= 'x' && c <= 'z') {
            auto& s = sign[static_cast<size_t>(c - 'x')];
            s = -s;
        }
    }
}

inline bool ctrl_parse_map(std::array<int, 3>& dst, std::string_view m) noexcept {
    if (m.size() != 3) return false;
    std::array<int, 3> tmp{};
    for (size_t i = 0; i < 3; ++i) {
        if (m[i] < 'x' || m[i] > 'z') return false;
        tmp[i] = m[i] - 'x';
    }
    dst = tmp;
    return true;
}

inline bool ctrl_apply_line(CtrlState& st, const std::string& line) {
    char cmd[32] = "";
    char arg[64] = "";
    const int n = std::sscanf(line.c_str(), "%31s %63s", cmd, arg);
    if (n < 1) return false;

    const std::string_view c(cmd);
    if (c == "rumble-pulse") {
        st.req_rumble_pulse = true;
        return true;
    }
    if (n < 2) return false;
    const std::string_view a(arg);

    if (c == "stick-deadzone") {
        float v = 0.0f;
        if (!parse_float_c(a, v)) return false;
        st.stick_deadzone = std::clamp(v, 0.0f, 0.9f);
        return true;
    }
    if (c == "gyro-scale") {
        float v = 0.0f;
        if (!parse_float_c(a, v) || v <= 1.0f) return false;
        st.gyro_dps_per_unit = 1.0f / v;
        return true;
    }
    if (c == "gyro-deadzone") {
        float v = 0.0f;
        if (!parse_float_c(a, v)) return false;
        st.gyro_deadzone = std::max(0.0f, v);
        return true;
    }
    if (c == "axis-map") {
        return ctrl_parse_map(st.axis_map, a);
    }
    if (c == "accel-map") {
        if (a == "same" || a == "-") {
            st.have_accel_map = false;
            return true;
        }
        if (!ctrl_parse_map(st.accel_map, a)) return false;
        st.have_accel_map = true;
        return true;
    }
    if (c == "gyro-flip") {
        ctrl_parse_flips(st.gyro_sign, a);
        return true;
    }
    if (c == "accel-flip") {
        ctrl_parse_flips(st.accel_sign, a);
        return true;
    }
    if (c == "abxy-letters") {
        st.abxy_letters = (std::atoi(arg) != 0);
        st.req_abxy = true;
        return true;
    }
    if (c == "rumble-strength") {
        st.rumble_strength = std::clamp(std::atoi(arg), 0, 100);
        st.req_rumble_strength = true;
        return true;
    }
    if (c == "backlight") {
        st.req_backlight = std::clamp(std::atoi(arg), 1, 6);
        return true;
    }
    if (c == "screen") {
        if (a == "0" || a == "off") st.req_screen = 0;
        else if (a == "1" || a == "on") st.req_screen = 1;
        else if (a == "toggle") st.req_screen = 2;
        else return false;
        return true;
    }
    if (c == "telemetry") {
        st.telemetry = (std::atoi(arg) != 0);
        return true;
    }
    if (c == "touch-rect") {
        std::istringstream iss(line);
        iss.imbue(std::locale::classic());
        std::string kw;
        float x0 = 0, y0 = 0, x1 = 1, y1 = 1;
        if (!(iss >> kw >> x0 >> y0 >> x1 >> y1)) return false;
        if (x0 < 0.0f || y0 < 0.0f || x1 > 1.0f || y1 > 1.0f) return false;
        if (x1 - x0 < 0.05f || y1 - y0 < 0.05f) return false;
        st.touch_rect = {x0, y0, x1, y1};
        return true;
    }
    return false;
}

inline int ctrl_apply_lines(CtrlState& st, std::string_view text) {
    int applied = 0;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t nl = text.find('\n', pos);
        if (nl == std::string_view::npos) nl = text.size();
        if (ctrl_apply_line(st, std::string(text.substr(pos, nl - pos)))) {
            applied++;
        }
        pos = nl + 1;
    }
    return applied;
}

} // namespace wup
