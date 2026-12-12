// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 simonn22
#pragma once

#include <algorithm>
#include <array>
#include <cerrno>
#include <climits>

namespace wup {

// Software sigma-delta PWM rumble modulator for the 1-bit Wii U GamePad ERM motor.
class RumbleEngine {
public:
    static constexpr int kMaxEffects = 16;
    static constexpr long long kStepMs = 17;
    static constexpr float kMinMag = 0.02f;
    static constexpr float kMinDuty = 0.15f;

    struct Effect {
        bool valid = false;
        bool playing = false;
        unsigned strong = 0;
        unsigned weak = 0;
        unsigned length_ms = 0;
        unsigned delay_ms = 0;
        long long starts = 0;
        long long ends = 0;
    };

    explicit RumbleEngine(int strength_pct = 100) { init(strength_pct); }

    void init(int strength_pct) noexcept {
        ff_.fill(Effect{});
        gain_ = static_cast<float>(std::clamp(strength_pct, 0, 100)) / 100.0f;
        acc_ = 0.0f;
        next_ms_ = 0;
        active_ = false;
        out_ = false;
        direct_mag_ = 0.0f;
    }

    void set_strength(int strength_pct) noexcept {
        gain_ = static_cast<float>(std::clamp(strength_pct, 0, 100)) / 100.0f;
        if (gain_ <= 0.0f) {
            active_ = false;
            acc_ = 0.0f;
            out_ = false;
        }
    }

    int upload(int id, unsigned strong, unsigned weak, unsigned length_ms, unsigned delay_ms) noexcept {
        if (id < 0 || id >= kMaxEffects) return -EINVAL;
        auto& e = ff_[static_cast<size_t>(id)];
        e.valid = true;
        e.strong = strong;
        e.weak = weak;
        e.length_ms = length_ms;
        e.delay_ms = delay_ms;
        return 0;
    }

    int erase(int id) noexcept {
        if (id < 0 || id >= kMaxEffects) return -EINVAL;
        ff_[static_cast<size_t>(id)] = Effect{};
        return 0;
    }

    void play(int id, int value, long long now_ms) noexcept {
        if (id < 0 || id >= kMaxEffects) return;
        auto& e = ff_[static_cast<size_t>(id)];
        e.playing = e.valid && value > 0;
        if (e.playing) {
            e.starts = now_ms + static_cast<long long>(e.delay_ms);
            e.ends = (e.length_ms == 0)
                ? LLONG_MAX
                : e.starts + static_cast<long long>(e.length_ms) * (value < 1 ? 1 : value);
        }
    }

    // Direct 0..255 motor magnitudes (used on Windows ViGEm X360/DS4 notifications).
    void set_direct(uint8_t large_motor, uint8_t small_motor) noexcept {
        const float s = static_cast<float>(large_motor) / 255.0f;
        const float w = static_cast<float>(small_motor) / 255.0f * 0.7f;
        direct_mag_ = std::clamp(std::max(s, w), 0.0f, 1.0f);
    }

    float intensity(long long now_ms) noexcept {
        float best = direct_mag_;
        for (auto& e : ff_) {
            if (e.playing && now_ms >= e.ends) e.playing = false;
            if (!e.playing || now_ms < e.starts) continue;
            const float s = static_cast<float>(e.strong) / 65535.0f;
            const float w = static_cast<float>(e.weak) / 65535.0f * 0.7f;
            const float m = std::max(s, w);
            if (m > best) best = m;
        }
        return std::min(best, 1.0f);
    }

    int step(long long now_ms) noexcept {
        const float mag = intensity(now_ms);
        if (gain_ <= 0.0f || mag < kMinMag) {
            active_ = false;
            acc_ = 0.0f;
            out_ = false;
            return 0;
        }
        float duty = mag * gain_;
        if (duty >= 0.995f) duty = 1.0f;
        else if (duty < kMinDuty) duty = kMinDuty;

        if (!active_) {
            active_ = true;
            acc_ = 1.0f;
            next_ms_ = now_ms;
        }
        if (now_ms >= next_ms_) {
            if (now_ms - next_ms_ > kStepMs * 4) next_ms_ = now_ms;
            next_ms_ += kStepMs;
            if (acc_ >= 1.0f) {
                out_ = true;
                acc_ -= 1.0f;
            } else {
                out_ = false;
            }
            acc_ += duty;
        }
        return out_ ? 1 : 0;
    }

private:
    std::array<Effect, kMaxEffects> ff_{};
    float gain_ = 1.0f;
    float acc_ = 0.0f;
    long long next_ms_ = 0;
    bool active_ = false;
    bool out_ = false;
    float direct_mag_ = 0.0f;
};

} // namespace wup
