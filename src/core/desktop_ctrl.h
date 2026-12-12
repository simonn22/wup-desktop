// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 simonn22
#pragma once

#include <array>
#include <cstdint>
#include <functional>

#include "core/types.h"
#include "wupstream.h"

namespace wup {

// Platform-independent desktop-controls state machine (--desktop-controls).
// Modifier (TV or HOME) held + button fires desktop actions and swallows buttons from the virtual gamepad.
class DesktopControls {
public:
    static constexpr double kTapMaxSec = 0.6;
    static constexpr double kRepeatAtSec = 0.4;
    static constexpr double kRepeatSec = 0.1;

    struct Callbacks {
        std::function<void(DesktopAction)> on_action;
        std::function<void(int)> on_backlight; // +1/-1 brightness, 0 toggle screen
        std::function<void(bool)> on_mouse_mode;
    };

    void init(uint32_t modifier_bit, Callbacks cb) {
        mod_ = modifier_bit;
        cb_ = std::move(cb);
        down_ = false;
        used_ = false;
        mouse_on_ = false;
        t_down_ = 0.0;
        prev_ = 0;
        swallow_ = 0;
        rep_ = 0;
        rep_at_ = 0.0;
    }

    bool is_modifier_down() const noexcept { return down_; }
    bool is_mouse_mode() const noexcept { return mouse_on_; }
    void set_mouse_mode(bool on) noexcept { mouse_on_ = on; }

    // Returns bitmask of raw WUPSTREAM_* buttons that must NOT reach the virtual gamepad.
    uint32_t update(uint32_t buttons, double now_sec) {
        const bool mod_now = (buttons & mod_) != 0;
        const uint32_t btn = buttons & ~mod_;

        if (mod_now && !down_) {
            down_ = true;
            used_ = false;
            t_down_ = now_sec;
            rep_ = 0;
        }
        if (down_) {
            const uint32_t pressed = btn & ~prev_;
            for (const auto& c : kChords) {
                if (!(pressed & c.btn)) continue;
                fire(c);
                used_ = true;
                if (c.repeat) {
                    rep_ = c.btn;
                    rep_at_ = now_sec + kRepeatAtSec;
                }
            }
            if (rep_) {
                if (!(btn & rep_)) {
                    rep_ = 0;
                } else if (now_sec >= rep_at_) {
                    for (const auto& c : kChords) {
                        if (c.btn == rep_) fire(c);
                    }
                    rep_at_ = now_sec + kRepeatSec;
                }
            }
            if (!mod_now) {
                if (!used_ && (now_sec - t_down_) < kTapMaxSec && cb_.on_action) {
                    cb_.on_action(DesktopAction::Launcher);
                }
                down_ = false;
                rep_ = 0;
                swallow_ = btn;
            }
        }
        swallow_ &= btn;
        prev_ = btn;
        return down_ ? ~0u : swallow_;
    }

private:
    struct Chord {
        uint32_t btn;
        DesktopAction action;
        int backlight;
        bool repeat;
        bool toggle;
        bool mouse_toggle;
    };

    static constexpr std::array<Chord, 11> kChords = {{
        {WUPSTREAM_PLUS,  DesktopAction::VolumeUp,   0,  true,  false, false},
        {WUPSTREAM_MINUS, DesktopAction::VolumeDown, 0,  true,  false, false},
        {WUPSTREAM_X,     DesktopAction::VolumeMute, 0,  false, false, false},
        {WUPSTREAM_A,     DesktopAction::PlayPause,  0,  false, false, false},
        {WUPSTREAM_LEFT,  DesktopAction::PrevTrack,  0,  false, false, false},
        {WUPSTREAM_RIGHT, DesktopAction::NextTrack,  0,  false, false, false},
        {WUPSTREAM_R3,    DesktopAction::Screenshot, 0,  false, false, false},
        {WUPSTREAM_UP,    DesktopAction::None,       +1, false, false, false},
        {WUPSTREAM_DOWN,  DesktopAction::None,       -1, false, false, false},
        {WUPSTREAM_ZL,    DesktopAction::None,       0,  false, true,  false},
        {WUPSTREAM_L3,    DesktopAction::None,       0,  false, false, true},
    }};

    void fire(const Chord& c) {
        if (c.action != DesktopAction::None && cb_.on_action) {
            cb_.on_action(c.action);
        }
        if ((c.backlight != 0 || c.toggle) && cb_.on_backlight) {
            cb_.on_backlight(c.backlight);
        }
        if (c.mouse_toggle) {
            mouse_on_ = !mouse_on_;
            if (cb_.on_mouse_mode) cb_.on_mouse_mode(mouse_on_);
        }
    }

    uint32_t mod_ = WUPSTREAM_TV;
    Callbacks cb_{};
    bool down_ = false;
    bool used_ = false;
    bool mouse_on_ = false;
    double t_down_ = 0.0;
    uint32_t prev_ = 0;
    uint32_t swallow_ = 0;
    uint32_t rep_ = 0;
    double rep_at_ = 0.0;
};

} // namespace wup
