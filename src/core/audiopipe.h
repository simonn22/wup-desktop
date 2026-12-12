// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 simonn22
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>

namespace wup {

// Lock-guarded stereo S16LE 48 kHz audio ring buffer with smooth PI clock-drift compensation
// and 800.8 frames/video-frame pacing (48000 / 59.94 Hz).
class AudioRing {
public:
    static constexpr size_t kRingFrames = 16384; // ~341 ms (power of 2)
    static constexpr size_t kRingMask = kRingFrames - 1;
    static constexpr size_t kPrebufFrames = 1680;  // ~35 ms
    static constexpr size_t kTargetFrames = 1680;  // ~35 ms
    static constexpr size_t kHighFrames = 4800;    // ~100 ms emergency cap
    static constexpr double kDeadbandFrames = 320.0;
    static constexpr double kDriftMax = 0.005;     // +-0.5% max resample adjustment

    static_assert((kRingFrames & (kRingFrames - 1)) == 0, "kRingFrames must be power of two");

    struct Stats {
        unsigned long sent = 0;
        unsigned long dropped = 0;
        unsigned long underruns = 0;
        bool eof = false;
    };

    AudioRing() { reset(); }

    void reset() {
        std::lock_guard<std::mutex> lk(mu_);
        rd_ = 0;
        count_ = 0;
        primed_ = false;
        eof_ = false;
        acc_ = 0;
        frac_ = 0.0;
        rate_ = 1.0;
        err_smooth_ = 0.0;
        err_int_ = 0.0;
        underruns_ = 0;
        dropped_ = 0;
        sent_ = 0;
    }

    void mark_eof() {
        std::lock_guard<std::mutex> lk(mu_);
        eof_ = true;
    }

    void push(const int16_t* samples_lr, size_t frames) {
        if (!samples_lr || frames == 0) return;
        std::lock_guard<std::mutex> lk(mu_);
        if (frames > kRingFrames) {
            samples_lr += (frames - kRingFrames) * 2;
            dropped_ += static_cast<unsigned long>(frames - kRingFrames);
            frames = kRingFrames;
        }
        if (count_ + frames > kRingFrames) {
            const size_t over = count_ + frames - kRingFrames;
            rd_ = (rd_ + over) & kRingMask;
            count_ -= over;
            dropped_ += static_cast<unsigned long>(over);
        }
        const size_t w = (rd_ + count_) & kRingMask;
        const size_t first = std::min(kRingFrames - w, frames);
        std::memcpy(&buf_[w * 2], samples_lr, first * 4);
        if (frames > first) {
            std::memcpy(buf_.data(), samples_lr + first * 2, (frames - first) * 4);
        }
        count_ += frames;
    }

    // Number of stereo frames for the next 59.94 Hz video tick (800 or 801; exact 800.8 average).
    int next_count() noexcept {
        acc_ += 4004;
        const int n = static_cast<int>(acc_ / 5);
        acc_ %= 5;
        return n;
    }

    void take(int16_t* dst_lr, int n) {
        if (!dst_lr || n <= 0) return;
        std::lock_guard<std::mutex> lk(mu_);

        if (primed_ && count_ > kHighFrames) {
            const size_t cut = count_ - kTargetFrames;
            rd_ = (rd_ + cut) & kRingMask;
            count_ -= cut;
            dropped_ += static_cast<unsigned long>(cut);
            frac_ = 0.0;
            rate_ = 1.0;
            err_smooth_ = 0.0;
            err_int_ = 0.0;
        }
        if (!primed_ && count_ >= kPrebufFrames) {
            primed_ = true;
            frac_ = 0.0;
            rate_ = 1.0;
            err_smooth_ = 0.0;
            err_int_ = 0.0;
        }
        if (!primed_) {
            std::memset(dst_lr, 0, static_cast<size_t>(n) * 4);
            return;
        }

        const double err = static_cast<double>(count_) - static_cast<double>(kTargetFrames);
        err_smooth_ = err_smooth_ * 0.90 + err * 0.10;
        if (err_int_ > -1e-5 && err_int_ < 1e-5 &&
            err_smooth_ > -kDeadbandFrames && err_smooth_ < kDeadbandFrames) {
            err_int_ = 0.0;
            rate_ = 1.0;
            if (frac_ < 0.01 || frac_ > 0.99) frac_ = 0.0;
        } else {
            err_int_ = std::clamp(err_int_ + err_smooth_ * 0.0000006, -kDriftMax, kDriftMax);
            const double adj = std::clamp(err_smooth_ * 0.000012 + err_int_, -kDriftMax, kDriftMax);
            rate_ = 1.0 + adj;
        }

        if (rate_ == 1.0 && frac_ == 0.0) {
            if (count_ < static_cast<size_t>(n)) {
                primed_ = false;
                underruns_++;
                std::memset(dst_lr, 0, static_cast<size_t>(n) * 4);
            } else {
                const size_t need = static_cast<size_t>(n);
                const size_t first = std::min(kRingFrames - rd_, need);
                std::memcpy(dst_lr, &buf_[rd_ * 2], first * 4);
                if (need > first) {
                    std::memcpy(dst_lr + first * 2, buf_.data(), (need - first) * 4);
                }
                rd_ = (rd_ + need) & kRingMask;
                count_ -= need;
                sent_ += static_cast<unsigned long>(n);
            }
            return;
        }

        for (int i = 0; i < n; ++i) {
            if (count_ == 0) {
                std::memset(dst_lr + i * 2, 0, static_cast<size_t>(n - i) * 4);
                primed_ = false;
                frac_ = 0.0;
                rate_ = 1.0;
                err_smooth_ = 0.0;
                err_int_ = 0.0;
                underruns_++;
                return;
            }
            const size_t r0 = rd_;
            const size_t r1 = (rd_ + 1) & kRingMask;
            const double f = frac_;
            const double inv = 1.0 - f;
            for (int ch = 0; ch < 2; ++ch) {
                const double s0 = static_cast<double>(buf_[r0 * 2 + ch]);
                const double s1 = (count_ > 1) ? static_cast<double>(buf_[r1 * 2 + ch]) : s0;
                const double mix = s0 * inv + s1 * f;
                long v = static_cast<long>(mix + (mix >= 0.0 ? 0.5 : -0.5));
                v = std::clamp(v, -32768L, 32767L);
                dst_lr[i * 2 + ch] = static_cast<int16_t>(v);
            }
            frac_ += rate_;
            size_t step = static_cast<size_t>(frac_);
            frac_ -= static_cast<double>(step);
            if (step > count_) step = count_;
            rd_ = (rd_ + step) & kRingMask;
            count_ -= step;
        }
        sent_ += static_cast<unsigned long>(n);
    }

    Stats stats() const {
        std::lock_guard<std::mutex> lk(mu_);
        return Stats{sent_, dropped_, underruns_, eof_};
    }

    size_t buffered_frames() const {
        std::lock_guard<std::mutex> lk(mu_);
        return count_;
    }

    double current_rate() const {
        std::lock_guard<std::mutex> lk(mu_);
        return rate_;
    }

private:
    mutable std::mutex mu_;
    std::array<int16_t, kRingFrames * 2> buf_{};
    size_t rd_ = 0;
    size_t count_ = 0;
    bool primed_ = false;
    bool eof_ = false;
    unsigned acc_ = 0;
    double frac_ = 0.0;
    double rate_ = 1.0;
    double err_smooth_ = 0.0;
    double err_int_ = 0.0;
    unsigned long underruns_ = 0;
    unsigned long dropped_ = 0;
    unsigned long sent_ = 0;
};

} // namespace wup
