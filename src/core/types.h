// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 simonn22
#pragma once

#include <array>
#include <cstdint>
#include <string>

namespace wup {

inline constexpr int kVideoWidth = 854;
inline constexpr int kVideoHeight = 480;
inline constexpr size_t kFrameBytes = static_cast<size_t>(kVideoWidth) * kVideoHeight * 4;
inline constexpr int kAudioRate = 48000;
inline constexpr int kAudioChannels = 2;
inline constexpr uint16_t kDsuPort = 26760;

enum PadButton : uint32_t {
    PB_A     = 1u << 0,
    PB_B     = 1u << 1,
    PB_X     = 1u << 2,
    PB_Y     = 1u << 3,
    PB_L     = 1u << 4,
    PB_R     = 1u << 5,
    PB_ZL    = 1u << 6,
    PB_ZR    = 1u << 7,
    PB_PLUS  = 1u << 8,
    PB_MINUS = 1u << 9,
    PB_HOME  = 1u << 10,
    PB_L3    = 1u << 11,
    PB_R3    = 1u << 12,
    PB_UP    = 1u << 13,
    PB_DOWN  = 1u << 14,
    PB_LEFT  = 1u << 15,
    PB_RIGHT = 1u << 16,
};

enum class PixelFormat : int {
    RGBA = 0,
    BGRA = 1,
};

enum class DesktopAction : int {
    None = 0,
    Launcher,
    VolumeUp,
    VolumeDown,
    VolumeMute,
    PlayPause,
    PrevTrack,
    NextTrack,
    Screenshot,
};

struct PadState {
    uint32_t btn = 0;
    float lx = 0.0f;
    float ly = 0.0f;
    float rx = 0.0f;
    float ry = 0.0f;
    bool touching = false;
    float tx = 0.0f;
    float ty = 0.0f;
    std::array<float, 3> gyro{0.0f, 0.0f, 0.0f};
    std::array<float, 3> accel{0.0f, 0.0f, 0.0f};
    int battery = -1;
    bool charging = false;
    bool plugged = false;
};

struct TelemetrySample {
    double t_sec = 0.0;
    uint32_t buttons = 0;
    int lx = 0, ly = 0, rx = 0, ry = 0;
    bool touched = false;
    int tx = 0, ty = 0;
    std::array<int, 3> accel{0, 0, 0};
    std::array<int, 3> gyro{0, 0, 0};
    std::array<int, 3> bias{0, 0, 0};
    bool calibrated = false;
};

struct BatteryStatus {
    int battery = -1;
    bool charging = false;
    bool plugged = false;
    int backlight = 3;
    bool screen_off = false;
};

struct TouchRect {
    float x0 = 0.0f;
    float y0 = 0.0f;
    float x1 = 1.0f;
    float y1 = 1.0f;
};

} // namespace wup
