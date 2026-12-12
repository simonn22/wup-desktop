// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 simonn22
#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

#include "core/types.h"
#include "wupstream.h"

namespace wup {

inline constexpr float kStickFullScale = 1100.0f;
inline constexpr float kTouchMaxX = 853.0f;
inline constexpr float kTouchMaxY = 479.0f;
inline constexpr float kAccelToG = 1.0f / 8200.0f;
inline constexpr float kDefaultGyroToDps = 1.0f / 131.0f;

inline void apply_deadzone(float& x, float& y, float dz) noexcept {
    dz = std::clamp(dz, 0.0f, 0.95f);
    if (dz <= 0.0f) {
        x = std::clamp(x, -1.0f, 1.0f);
        y = std::clamp(y, -1.0f, 1.0f);
        return;
    }
    const float mag2 = x * x + y * y;
    if (mag2 <= dz * dz) {
        x = 0.0f;
        y = 0.0f;
        return;
    }
    const float mag = std::sqrt(mag2);
    const float scaled = std::min(1.0f, (mag - dz) / (1.0f - dz));
    const float k = scaled / mag;
    x *= k;
    y *= k;
}

inline PadState pad_from_lib(const wupstream_input_t& in,
                             const std::array<float, 3>& gyro_bias,
                             float gyro_dps_per_unit,
                             float stick_deadzone) noexcept {
    PadState s{};

    auto map_btn = [&](uint32_t lib_bit, PadButton mine) {
        if (in.buttons & lib_bit) s.btn |= mine;
    };
    map_btn(WUPSTREAM_A, PB_A);
    map_btn(WUPSTREAM_B, PB_B);
    map_btn(WUPSTREAM_X, PB_X);
    map_btn(WUPSTREAM_Y, PB_Y);
    map_btn(WUPSTREAM_L, PB_L);
    map_btn(WUPSTREAM_R, PB_R);
    map_btn(WUPSTREAM_ZL, PB_ZL);
    map_btn(WUPSTREAM_ZR, PB_ZR);
    map_btn(WUPSTREAM_PLUS, PB_PLUS);
    map_btn(WUPSTREAM_MINUS, PB_MINUS);
    map_btn(WUPSTREAM_HOME, PB_HOME);
    map_btn(WUPSTREAM_L3, PB_L3);
    map_btn(WUPSTREAM_R3, PB_R3);
    map_btn(WUPSTREAM_UP, PB_UP);
    map_btn(WUPSTREAM_DOWN, PB_DOWN);
    map_btn(WUPSTREAM_LEFT, PB_LEFT);
    map_btn(WUPSTREAM_RIGHT, PB_RIGHT);

    s.lx = static_cast<float>(in.lx) / kStickFullScale;
    s.ly = static_cast<float>(in.ly) / kStickFullScale;
    s.rx = static_cast<float>(in.rx) / kStickFullScale;
    s.ry = static_cast<float>(in.ry) / kStickFullScale;

    apply_deadzone(s.lx, s.ly, stick_deadzone);
    apply_deadzone(s.rx, s.ry, stick_deadzone);

    s.touching = (in.touched != 0);
    s.tx = static_cast<float>(in.tx) / kTouchMaxX;
    s.ty = static_cast<float>(in.ty) / kTouchMaxY;

    for (size_t i = 0; i < 3; ++i) {
        s.gyro[i] = (static_cast<float>(in.gyro[i]) - gyro_bias[i]) * gyro_dps_per_unit;
        s.accel[i] = static_cast<float>(in.accel[i]) * kAccelToG;
    }

    s.battery = in.battery;
    s.charging = (in.charging != 0);
    s.plugged = (in.plugged != 0);
    return s;
}

inline void pad_apply_touch_rect(PadState& s, const TouchRect& rect) noexcept {
    if (!s.touching) return;
    if (rect.x0 <= 0.0f && rect.y0 <= 0.0f && rect.x1 >= 1.0f && rect.y1 >= 1.0f) return;
    const float w = rect.x1 - rect.x0;
    const float h = rect.y1 - rect.y0;
    if (w <= 0.01f || h <= 0.01f) return;

    float nx = (s.tx - rect.x0) / w;
    float ny = (s.ty - rect.y0) / h;
    if (nx < -0.02f || nx > 1.02f || ny < -0.02f || ny > 1.02f) {
        s.touching = false;
        return;
    }
    s.tx = std::clamp(nx, 0.0f, 1.0f);
    s.ty = std::clamp(ny, 0.0f, 1.0f);
}

inline void remap_and_flip(std::array<float, 3>& v,
                           const std::array<int, 3>& map,
                           const std::array<float, 3>& sign) noexcept {
    const std::array<float, 3> t = v;
    v[0] = t[static_cast<size_t>(map[0])] * sign[0];
    v[1] = t[static_cast<size_t>(map[1])] * sign[1];
    v[2] = t[static_cast<size_t>(map[2])] * sign[2];
}

inline TouchRect compute_touch_rect(int src_w, int src_h,
                                    int dst_w = kVideoWidth,
                                    int dst_h = kVideoHeight) noexcept {
    if (src_w <= 0 || src_h <= 0 || dst_w <= 0 || dst_h <= 0) {
        return {0.0f, 0.0f, 1.0f, 1.0f};
    }
    const double src_ar = static_cast<double>(src_w) / static_cast<double>(src_h);
    const double dst_ar = static_cast<double>(dst_w) / static_cast<double>(dst_h);
    if (std::abs(src_ar - dst_ar) < 0.01) {
        return {0.0f, 0.0f, 1.0f, 1.0f};
    }
    if (src_ar > dst_ar) {
        const float active_h = static_cast<float>(dst_ar / src_ar);
        const float margin = (1.0f - active_h) * 0.5f;
        return {0.0f, margin, 1.0f, 1.0f - margin};
    }
    const float active_w = static_cast<float>(src_ar / dst_ar);
    const float margin = (1.0f - active_w) * 0.5f;
    return {margin, 0.0f, 1.0f - margin, 1.0f};
}

} // namespace wup
