// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 simonn22
#include "platform/interfaces.h"

#include <algorithm>
#include <array>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstring>

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <linux/uinput.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include "core/rumble.h"

namespace wup {

namespace {

constexpr int kTouchRes = 4095;
constexpr size_t kBatchMax = 24;

struct UiBatch {
    input_event ev[kBatchMax]{};
    size_t n = 0;

    void push(uint16_t type, uint16_t code, int32_t val) {
        if (n >= kBatchMax) return;
        input_event& e = ev[n++];
        std::memset(&e, 0, sizeof(e));
        e.type = type;
        e.code = code;
        e.value = val;
    }

    void flush(int fd) {
        if (n == 0 || fd < 0) {
            n = 0;
            return;
        }
        [[maybe_unused]] const ssize_t r = ::write(fd, ev, n * sizeof(ev[0]));
        n = 0;
    }
};

void ui_abs(int fd, int code, int min_v, int max_v, int fuzz, int flat) {
    uinput_abs_setup a{};
    a.code = static_cast<uint16_t>(code);
    a.absinfo.minimum = min_v;
    a.absinfo.maximum = max_v;
    a.absinfo.fuzz = fuzz;
    a.absinfo.flat = flat;
    ioctl(fd, UI_ABS_SETUP, &a);
}

int ui_create(int fd, const char* name, uint16_t vid, uint16_t pid, int ff_max) {
    uinput_setup us{};
    us.id.bustype = BUS_USB;
    us.id.vendor = vid;
    us.id.product = pid;
    us.id.version = 0x0110;
    us.ff_effects_max = static_cast<uint32_t>(ff_max);
    std::snprintf(us.name, UINPUT_MAX_NAME_SIZE, "%s", name);
    if (ioctl(fd, UI_DEV_SETUP, &us) < 0 || ioctl(fd, UI_DEV_CREATE) < 0) {
        return -1;
    }
    return 0;
}

uint16_t action_to_linux_key(DesktopAction a) noexcept {
    switch (a) {
        case DesktopAction::Launcher:   return KEY_LEFTMETA;
        case DesktopAction::VolumeUp:   return KEY_VOLUMEUP;
        case DesktopAction::VolumeDown: return KEY_VOLUMEDOWN;
        case DesktopAction::VolumeMute: return KEY_MUTE;
        case DesktopAction::PlayPause:  return KEY_PLAYPAUSE;
        case DesktopAction::PrevTrack:  return KEY_PREVIOUSSONG;
        case DesktopAction::NextTrack:  return KEY_NEXTSONG;
        case DesktopAction::Screenshot: return KEY_SYSRQ;
        default: return 0;
    }
}

double mouse_curve(float v) noexcept {
    const double a = std::fabs(static_cast<double>(v));
    const double m = 0.35 * a + 0.65 * a * a;
    return v >= 0.0f ? m : -m;
}

class LinuxVirtualInput final : public IVirtualInput {
public:
    ~LinuxVirtualInput() override { close(); }

    bool init(bool abxy_letters, bool enable_touch, LogCallback on_log) override {
        close();
        abxy_letters_ = abxy_letters;
        rumble_.init(rumble_strength_);

        pad_fd_ = make_gamepad();
        touch_fd_ = enable_touch ? make_touch() : -1;

        if (pad_fd_ < 0 || (enable_touch && touch_fd_ < 0)) {
            if (on_log) {
                on_log("Sin acceso a /dev/uinput: instala la regla udev (config/99-wup-uinput.rules) "
                       "y ejecuta 'sudo modprobe uinput'.");
            }
        }
        if (pad_fd_ >= 0 && on_log) on_log("Mando virtual creado.");
        if (touch_fd_ >= 0 && on_log) on_log("Tactil virtual creado.");
        return pad_fd_ >= 0 || touch_fd_ >= 0;
    }

    void close() override {
        rumble_.init(rumble_strength_);
        release_mouse();
        if (pad_fd_ >= 0)   { ioctl(pad_fd_, UI_DEV_DESTROY);   ::close(pad_fd_);   pad_fd_ = -1; }
        if (touch_fd_ >= 0) { ioctl(touch_fd_, UI_DEV_DESTROY); ::close(touch_fd_); touch_fd_ = -1; }
        if (kbd_fd_ >= 0)   { ioctl(kbd_fd_, UI_DEV_DESTROY);   ::close(kbd_fd_);   kbd_fd_ = -1; }
        if (mouse_fd_ >= 0) { ioctl(mouse_fd_, UI_DEV_DESTROY); ::close(mouse_fd_); mouse_fd_ = -1; }
        touch_event_.clear();
        have_prev_pad_ = false;
        touch_down_ = false;
    }

    bool enable_desktop_controls(LogCallback on_log) override {
        if (kbd_fd_ < 0) kbd_fd_ = make_kbd();
        if (mouse_fd_ < 0) mouse_fd_ = make_mouse();
        if (kbd_fd_ >= 0 && on_log) on_log("Teclado virtual de escritorio creado.");
        if (mouse_fd_ >= 0 && on_log) on_log("Raton virtual de escritorio creado.");
        return kbd_fd_ >= 0;
    }

    void update_gamepad(const PadState& s) override {
        if (pad_fd_ < 0) return;
        if (!have_prev_pad_) {
            prev_pad_ = PadState{};
            last_abs_.fill(INT_MIN);
            have_prev_pad_ = true;
        }

        struct BtnMap { uint32_t pb; uint16_t code; };
        static constexpr BtnMap kMap[2][11] = {
            {
                {PB_A, BTN_B}, {PB_B, BTN_A}, {PB_X, BTN_Y}, {PB_Y, BTN_X},
                {PB_L, BTN_TL}, {PB_R, BTN_TR}, {PB_MINUS, BTN_SELECT}, {PB_PLUS, BTN_START},
                {PB_HOME, BTN_MODE}, {PB_L3, BTN_THUMBL}, {PB_R3, BTN_THUMBR},
            },
            {
                {PB_A, BTN_A}, {PB_B, BTN_B}, {PB_X, BTN_X}, {PB_Y, BTN_Y},
                {PB_L, BTN_TL}, {PB_R, BTN_TR}, {PB_MINUS, BTN_SELECT}, {PB_PLUS, BTN_START},
                {PB_HOME, BTN_MODE}, {PB_L3, BTN_THUMBL}, {PB_R3, BTN_THUMBR},
            },
        };

        UiBatch b;
        const uint32_t changed = s.btn ^ prev_pad_.btn;
        if (changed) {
            const auto& bm = kMap[abxy_letters_ ? 1 : 0];
            for (const auto& entry : bm) {
                if (changed & entry.pb) {
                    b.push(EV_KEY, entry.code, (s.btn & entry.pb) ? 1 : 0);
                }
            }
        }

        const std::array<int, 8> axes = {
            std::clamp(static_cast<int>(s.lx * 32767.0f), -32768, 32767),
            std::clamp(static_cast<int>(-s.ly * 32767.0f), -32768, 32767),
            std::clamp(static_cast<int>(s.rx * 32767.0f), -32768, 32767),
            std::clamp(static_cast<int>(-s.ry * 32767.0f), -32768, 32767),
            (s.btn & PB_ZL) ? 255 : 0,
            (s.btn & PB_ZR) ? 255 : 0,
            ((s.btn & PB_RIGHT) ? 1 : 0) - ((s.btn & PB_LEFT) ? 1 : 0),
            ((s.btn & PB_DOWN) ? 1 : 0) - ((s.btn & PB_UP) ? 1 : 0),
        };
        static constexpr std::array<uint16_t, 8> kCodes = {
            ABS_X, ABS_Y, ABS_RX, ABS_RY, ABS_Z, ABS_RZ, ABS_HAT0X, ABS_HAT0Y
        };
        for (size_t i = 0; i < 8; ++i) {
            if (axes[i] != last_abs_[i]) {
                b.push(EV_ABS, kCodes[i], axes[i]);
                last_abs_[i] = axes[i];
            }
        }

        if (b.n > 0) {
            b.push(EV_SYN, SYN_REPORT, 0);
            b.flush(pad_fd_);
        }
        prev_pad_ = s;
    }

    void update_touch(const PadState& s) override {
        if (touch_fd_ < 0) return;
        UiBatch b;
        if (s.touching) {
            const int x = std::clamp(static_cast<int>(s.tx * kTouchRes), 0, kTouchRes);
            const int y = std::clamp(static_cast<int>(s.ty * kTouchRes), 0, kTouchRes);
            if (!touch_down_) {
                b.push(EV_ABS, ABS_MT_SLOT, 0);
                b.push(EV_ABS, ABS_MT_TRACKING_ID, (touch_track_++) & 0xffff);
                b.push(EV_KEY, BTN_TOUCH, 1);
                touch_down_ = true;
                last_tx_ = last_ty_ = -1;
            }
            if (x != last_tx_ || y != last_ty_) {
                b.push(EV_ABS, ABS_MT_POSITION_X, x);
                b.push(EV_ABS, ABS_MT_POSITION_Y, y);
                b.push(EV_ABS, ABS_X, x);
                b.push(EV_ABS, ABS_Y, y);
                last_tx_ = x;
                last_ty_ = y;
            }
            if (b.n > 0) {
                b.push(EV_SYN, SYN_REPORT, 0);
                b.flush(touch_fd_);
            }
        } else if (touch_down_) {
            b.push(EV_ABS, ABS_MT_SLOT, 0);
            b.push(EV_ABS, ABS_MT_TRACKING_ID, -1);
            b.push(EV_KEY, BTN_TOUCH, 0);
            b.push(EV_SYN, SYN_REPORT, 0);
            b.flush(touch_fd_);
            touch_down_ = false;
        }
    }

    void tap_desktop_action(DesktopAction action) override {
        const uint16_t code = action_to_linux_key(action);
        if (kbd_fd_ < 0 || code == 0) return;
        UiBatch b;
        b.push(EV_KEY, code, 1);
        b.push(EV_SYN, SYN_REPORT, 0);
        b.push(EV_KEY, code, 0);
        b.push(EV_SYN, SYN_REPORT, 0);
        b.flush(kbd_fd_);
    }

    void update_mouse(const PadState& s, double dt) override {
        if (mouse_fd_ < 0) return;
        dt = std::clamp(dt, 0.001, 0.05);
        UiBatch b;
        constexpr double kCursorSpeed = 950.0;
        constexpr double kWheelSpeed = 14.0;

        mx_acc_ += mouse_curve(s.lx) * kCursorSpeed * dt;
        my_acc_ += -mouse_curve(s.ly) * kCursorSpeed * dt;
        const int dx = static_cast<int>(mx_acc_); mx_acc_ -= dx;
        const int dy = static_cast<int>(my_acc_); my_acc_ -= dy;
        if (dx) b.push(EV_REL, REL_X, dx);
        if (dy) b.push(EV_REL, REL_Y, dy);

        wy_acc_ += mouse_curve(s.ry) * kWheelSpeed * dt;
        wx_acc_ += mouse_curve(s.rx) * kWheelSpeed * dt;
        const int wy = static_cast<int>(wy_acc_); wy_acc_ -= wy;
        const int wx = static_cast<int>(wx_acc_); wx_acc_ -= wx;
        if (wy) b.push(EV_REL, REL_WHEEL, wy);
        if (wx) b.push(EV_REL, REL_HWHEEL, wx);

        static constexpr std::array<uint16_t, 5> kMouseBtns = {
            BTN_LEFT, BTN_RIGHT, BTN_MIDDLE, BTN_SIDE, BTN_EXTRA
        };
        const std::array<int, 5> want = {
            (s.btn & (PB_A | PB_ZR)) ? 1 : 0,
            (s.btn & (PB_B | PB_ZL)) ? 1 : 0,
            (s.btn & PB_X) ? 1 : 0,
            (s.btn & PB_L) ? 1 : 0,
            (s.btn & PB_R) ? 1 : 0,
        };
        for (size_t i = 0; i < 5; ++i) {
            if (want[i] != mbtn_[i]) {
                b.push(EV_KEY, kMouseBtns[i], want[i]);
                mbtn_[i] = want[i];
            }
        }
        if (b.n > 0) {
            b.push(EV_SYN, SYN_REPORT, 0);
            b.flush(mouse_fd_);
        }
    }

    void release_mouse() override {
        mx_acc_ = my_acc_ = wx_acc_ = wy_acc_ = 0.0;
        if (mouse_fd_ < 0) return;
        static constexpr std::array<uint16_t, 5> kMouseBtns = {
            BTN_LEFT, BTN_RIGHT, BTN_MIDDLE, BTN_SIDE, BTN_EXTRA
        };
        UiBatch b;
        for (size_t i = 0; i < 5; ++i) {
            if (mbtn_[i]) {
                b.push(EV_KEY, kMouseBtns[i], 0);
                mbtn_[i] = 0;
            }
        }
        if (b.n > 0) {
            b.push(EV_SYN, SYN_REPORT, 0);
            b.flush(mouse_fd_);
        }
    }

    int poll_rumble(long long now_ms) override {
        process_ff(now_ms);
        return rumble_.step(now_ms);
    }

    void set_rumble_strength(int strength_pct) override {
        rumble_strength_ = std::clamp(strength_pct, 0, 100);
        rumble_.set_strength(rumble_strength_);
    }

    void set_abxy_letters(bool abxy_letters) override {
        if (abxy_letters == abxy_letters_) return;
        // Release any currently held ABXY keys under the previous mapping so none get stuck.
        if (pad_fd_ >= 0 && have_prev_pad_) {
            const uint32_t held_abxy = prev_pad_.btn & (PB_A | PB_B | PB_X | PB_Y);
            if (held_abxy) {
                struct AbxyPair { uint32_t pb; uint16_t code; };
                static constexpr AbxyPair kAbxy[2][4] = {
                    {{PB_A, BTN_B}, {PB_B, BTN_A}, {PB_X, BTN_Y}, {PB_Y, BTN_X}},
                    {{PB_A, BTN_A}, {PB_B, BTN_B}, {PB_X, BTN_X}, {PB_Y, BTN_Y}},
                };
                UiBatch b;
                for (const auto& entry : kAbxy[abxy_letters_ ? 1 : 0]) {
                    if (held_abxy & entry.pb) b.push(EV_KEY, entry.code, 0);
                }
                if (b.n > 0) {
                    b.push(EV_SYN, SYN_REPORT, 0);
                    b.flush(pad_fd_);
                }
                prev_pad_.btn &= ~(PB_A | PB_B | PB_X | PB_Y);
            }
        }
        abxy_letters_ = abxy_letters;
    }

    std::string touch_device_id() const override {
        return touch_event_;
    }

private:
    int make_gamepad() {
        int fd = ::open("/dev/uinput", O_RDWR | O_NONBLOCK);
        if (fd < 0) return -1;

        ioctl(fd, UI_SET_EVBIT, EV_KEY);
        static constexpr int kKeys[] = {
            BTN_SOUTH, BTN_EAST, BTN_NORTH, BTN_WEST, BTN_TL, BTN_TR,
            BTN_SELECT, BTN_START, BTN_MODE, BTN_THUMBL, BTN_THUMBR
        };
        for (int k : kKeys) ioctl(fd, UI_SET_KEYBIT, k);

        ioctl(fd, UI_SET_EVBIT, EV_ABS);
        for (int a : {ABS_X, ABS_Y, ABS_RX, ABS_RY}) {
            ioctl(fd, UI_SET_ABSBIT, a);
            ui_abs(fd, a, -32768, 32767, 16, 128);
        }
        for (int a : {ABS_Z, ABS_RZ}) {
            ioctl(fd, UI_SET_ABSBIT, a);
            ui_abs(fd, a, 0, 255, 0, 0);
        }
        for (int a : {ABS_HAT0X, ABS_HAT0Y}) {
            ioctl(fd, UI_SET_ABSBIT, a);
            ui_abs(fd, a, -1, 1, 0, 0);
        }
        ioctl(fd, UI_SET_EVBIT, EV_FF);
        ioctl(fd, UI_SET_FFBIT, FF_RUMBLE);

        if (ui_create(fd, "Wii U GamePad (wup-stream)", 0x045e, 0x028e, RumbleEngine::kMaxEffects) < 0) {
            ::close(fd);
            return -1;
        }
        return fd;
    }

    int make_touch() {
        int fd = ::open("/dev/uinput", O_WRONLY | O_NONBLOCK);
        if (fd < 0) return -1;

        ioctl(fd, UI_SET_EVBIT, EV_KEY);
        ioctl(fd, UI_SET_KEYBIT, BTN_TOUCH);
        ioctl(fd, UI_SET_PROPBIT, INPUT_PROP_DIRECT);
        ioctl(fd, UI_SET_EVBIT, EV_ABS);
        ioctl(fd, UI_SET_ABSBIT, ABS_X);               ui_abs(fd, ABS_X, 0, kTouchRes, 0, 0);
        ioctl(fd, UI_SET_ABSBIT, ABS_Y);               ui_abs(fd, ABS_Y, 0, kTouchRes, 0, 0);
        ioctl(fd, UI_SET_ABSBIT, ABS_MT_SLOT);         ui_abs(fd, ABS_MT_SLOT, 0, 1, 0, 0);
        ioctl(fd, UI_SET_ABSBIT, ABS_MT_TRACKING_ID);  ui_abs(fd, ABS_MT_TRACKING_ID, -1, 65535, 0, 0);
        ioctl(fd, UI_SET_ABSBIT, ABS_MT_POSITION_X);   ui_abs(fd, ABS_MT_POSITION_X, 0, kTouchRes, 0, 0);
        ioctl(fd, UI_SET_ABSBIT, ABS_MT_POSITION_Y);   ui_abs(fd, ABS_MT_POSITION_Y, 0, kTouchRes, 0, 0);

        if (ui_create(fd, "Wii U GamePad Touch (wup-stream)", 0x057e, 0x0300, 0) < 0) {
            ::close(fd);
            return -1;
        }

        char sn[64] = "";
        if (ioctl(fd, UI_GET_SYSNAME(sizeof(sn)), sn) >= 0) {
            char dir[160];
            std::snprintf(dir, sizeof(dir), "/sys/devices/virtual/input/%s", sn);
            for (int tries = 0; tries < 40; ++tries) {
                DIR* d = opendir(dir);
                if (d) {
                    while (dirent* e = readdir(d)) {
                        if (std::strncmp(e->d_name, "event", 5) == 0) {
                            touch_event_ = e->d_name;
                            closedir(d);
                            return fd;
                        }
                    }
                    closedir(d);
                }
                usleep(50000);
            }
        }
        return fd;
    }

    int make_kbd() {
        int fd = ::open("/dev/uinput", O_WRONLY | O_NONBLOCK);
        if (fd < 0) return -1;
        ioctl(fd, UI_SET_EVBIT, EV_KEY);
        for (int k : {KEY_LEFTMETA, KEY_VOLUMEUP, KEY_VOLUMEDOWN, KEY_MUTE,
                      KEY_PLAYPAUSE, KEY_NEXTSONG, KEY_PREVIOUSSONG, KEY_SYSRQ}) {
            ioctl(fd, UI_SET_KEYBIT, k);
        }
        if (ui_create(fd, "WUP GamePad Escritorio", 0x057e, 0x0343, 0) < 0) {
            ::close(fd);
            return -1;
        }
        return fd;
    }

    int make_mouse() {
        int fd = ::open("/dev/uinput", O_WRONLY | O_NONBLOCK);
        if (fd < 0) return -1;
        ioctl(fd, UI_SET_EVBIT, EV_KEY);
        for (int b : {BTN_LEFT, BTN_RIGHT, BTN_MIDDLE, BTN_SIDE, BTN_EXTRA}) {
            ioctl(fd, UI_SET_KEYBIT, b);
        }
        ioctl(fd, UI_SET_EVBIT, EV_REL);
        for (int r : {REL_X, REL_Y, REL_WHEEL, REL_HWHEEL}) {
            ioctl(fd, UI_SET_RELBIT, r);
        }
        if (ui_create(fd, "WUP GamePad Raton", 0x057e, 0x0344, 0) < 0) {
            ::close(fd);
            return -1;
        }
        return fd;
    }

    void process_ff(long long now_ms) {
        if (pad_fd_ < 0) return;
        input_event ev[32];
        for (;;) {
            const ssize_t n = ::read(pad_fd_, ev, sizeof(ev));
            if (n <= 0) return;
            const size_t count = static_cast<size_t>(n) / sizeof(ev[0]);
            for (size_t i = 0; i < count; ++i) {
                const input_event& e = ev[i];
                if (e.type == EV_UINPUT && e.code == UI_FF_UPLOAD) {
                    uinput_ff_upload up{};
                    up.request_id = static_cast<uint32_t>(e.value);
                    if (ioctl(pad_fd_, UI_BEGIN_FF_UPLOAD, &up) < 0) continue;
                    if (up.effect.type == FF_RUMBLE) {
                        up.retval = rumble_.upload(up.effect.id,
                                                   up.effect.u.rumble.strong_magnitude,
                                                   up.effect.u.rumble.weak_magnitude,
                                                   up.effect.replay.length,
                                                   up.effect.replay.delay);
                    } else {
                        up.retval = -EINVAL;
                    }
                    ioctl(pad_fd_, UI_END_FF_UPLOAD, &up);
                } else if (e.type == EV_UINPUT && e.code == UI_FF_ERASE) {
                    uinput_ff_erase er{};
                    er.request_id = static_cast<uint32_t>(e.value);
                    if (ioctl(pad_fd_, UI_BEGIN_FF_ERASE, &er) < 0) continue;
                    er.retval = rumble_.erase(static_cast<int>(er.effect_id));
                    ioctl(pad_fd_, UI_END_FF_ERASE, &er);
                } else if (e.type == EV_FF) {
                    rumble_.play(e.code, e.value, now_ms);
                }
            }
        }
    }

    int pad_fd_ = -1;
    int touch_fd_ = -1;
    int kbd_fd_ = -1;
    int mouse_fd_ = -1;
    bool abxy_letters_ = false;
    int rumble_strength_ = 100;
    RumbleEngine rumble_{100};

    PadState prev_pad_{};
    bool have_prev_pad_ = false;
    std::array<int, 8> last_abs_{};

    bool touch_down_ = false;
    int touch_track_ = 1;
    int last_tx_ = -1;
    int last_ty_ = -1;
    std::string touch_event_;

    std::array<int, 5> mbtn_{};
    double mx_acc_ = 0.0, my_acc_ = 0.0, wx_acc_ = 0.0, wy_acc_ = 0.0;
};

} // namespace

std::unique_ptr<IVirtualInput> create_linux_virtual_input() {
    return std::make_unique<LinuxVirtualInput>();
}

} // namespace wup
