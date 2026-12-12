// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 simonn22
//
// Windows virtual input backend:
//   - Virtual Xbox 360 gamepad + rumble via ViGEmBus (dynamically loaded ViGEmClient.dll)
//   - Virtual touchscreen via Win32 InitializeTouchInjection / InjectTouchInput
//   - Desktop controls (multimedia/launcher/screenshot) & mouse mode via Win32 SendInput
#include "platform/windows/win_internal.h"

#ifndef WIN32_LEAN_AND_MEAN
#  define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>

#include "core/rumble.h"

namespace wup {

namespace {

// ------------------------------------------------------------------ Official ViGEmClient C ABI
// Matches ViGEm/Client.h & ViGEm/Common.h (MIT License)
using PVIGEM_CLIENT = void*;
using PVIGEM_TARGET = void*;
using VIGEM_ERROR = uint32_t;
constexpr VIGEM_ERROR kVigemErrorNone = 0x20000000u;

struct XusbReport {
    uint16_t wButtons;
    uint8_t bLeftTrigger;
    uint8_t bRightTrigger;
    int16_t sThumbLX;
    int16_t sThumbLY;
    int16_t sThumbRX;
    int16_t sThumbRY;
};

constexpr uint16_t kXusbDpadUp    = 0x0001;
constexpr uint16_t kXusbDpadDown  = 0x0002;
constexpr uint16_t kXusbDpadLeft  = 0x0004;
constexpr uint16_t kXusbDpadRight = 0x0008;
constexpr uint16_t kXusbStart     = 0x0010;
constexpr uint16_t kXusbBack      = 0x0020;
constexpr uint16_t kXusbLThumb    = 0x0040;
constexpr uint16_t kXusbRThumb    = 0x0080;
constexpr uint16_t kXusbLShoulder = 0x0100;
constexpr uint16_t kXusbRShoulder = 0x0200;
constexpr uint16_t kXusbGuide     = 0x0400;
constexpr uint16_t kXusbA         = 0x1000;
constexpr uint16_t kXusbB         = 0x2000;
constexpr uint16_t kXusbX         = 0x4000;
constexpr uint16_t kXusbY         = 0x8000;

using VigemX360NotifFn = void(__stdcall*)(PVIGEM_CLIENT, PVIGEM_TARGET, uint8_t, uint8_t, uint8_t, void*);

struct VigemApi {
    HMODULE dll = nullptr;
    PVIGEM_CLIENT(__cdecl* vigem_alloc)() = nullptr;
    void(__cdecl* vigem_free)(PVIGEM_CLIENT) = nullptr;
    VIGEM_ERROR(__cdecl* vigem_connect)(PVIGEM_CLIENT) = nullptr;
    void(__cdecl* vigem_disconnect)(PVIGEM_CLIENT) = nullptr;
    PVIGEM_TARGET(__cdecl* vigem_target_x360_alloc)() = nullptr;
    void(__cdecl* vigem_target_free)(PVIGEM_TARGET) = nullptr;
    VIGEM_ERROR(__cdecl* vigem_target_add)(PVIGEM_CLIENT, PVIGEM_TARGET) = nullptr;
    VIGEM_ERROR(__cdecl* vigem_target_remove)(PVIGEM_CLIENT, PVIGEM_TARGET) = nullptr;
    VIGEM_ERROR(__cdecl* vigem_target_x360_update)(PVIGEM_CLIENT, PVIGEM_TARGET, XusbReport) = nullptr;
    VIGEM_ERROR(__cdecl* vigem_target_x360_register_notification)(
        PVIGEM_CLIENT, PVIGEM_TARGET, VigemX360NotifFn, void*) = nullptr;
    void(__cdecl* vigem_target_x360_unregister_notification)(PVIGEM_TARGET) = nullptr;

    bool load() {
        if (dll) return true;
        dll = LoadLibraryW(L"ViGEmClient.dll");
        if (!dll) return false;
        auto sym = [this](const char* name) { return reinterpret_cast<void*>(GetProcAddress(dll, name)); };
        vigem_alloc = reinterpret_cast<decltype(vigem_alloc)>(sym("vigem_alloc"));
        vigem_free = reinterpret_cast<decltype(vigem_free)>(sym("vigem_free"));
        vigem_connect = reinterpret_cast<decltype(vigem_connect)>(sym("vigem_connect"));
        vigem_disconnect = reinterpret_cast<decltype(vigem_disconnect)>(sym("vigem_disconnect"));
        vigem_target_x360_alloc = reinterpret_cast<decltype(vigem_target_x360_alloc)>(sym("vigem_target_x360_alloc"));
        vigem_target_free = reinterpret_cast<decltype(vigem_target_free)>(sym("vigem_target_free"));
        vigem_target_add = reinterpret_cast<decltype(vigem_target_add)>(sym("vigem_target_add"));
        vigem_target_remove = reinterpret_cast<decltype(vigem_target_remove)>(sym("vigem_target_remove"));
        vigem_target_x360_update = reinterpret_cast<decltype(vigem_target_x360_update)>(sym("vigem_target_x360_update"));
        vigem_target_x360_register_notification = reinterpret_cast<decltype(vigem_target_x360_register_notification)>(
            sym("vigem_target_x360_register_notification"));
        vigem_target_x360_unregister_notification = reinterpret_cast<decltype(vigem_target_x360_unregister_notification)>(
            sym("vigem_target_x360_unregister_notification"));
        if (!vigem_alloc || !vigem_connect || !vigem_target_x360_alloc ||
            !vigem_target_add || !vigem_target_x360_update) {
            FreeLibrary(dll);
            dll = nullptr;
            return false;
        }
        return true;
    }

    void unload() {
        if (dll) {
            FreeLibrary(dll);
            dll = nullptr;
        }
    }
};

WORD action_to_vk(DesktopAction a) noexcept {
    switch (a) {
        case DesktopAction::Launcher:   return VK_LWIN;
        case DesktopAction::VolumeUp:   return VK_VOLUME_UP;
        case DesktopAction::VolumeDown: return VK_VOLUME_DOWN;
        case DesktopAction::VolumeMute: return VK_VOLUME_MUTE;
        case DesktopAction::PlayPause:  return VK_MEDIA_PLAY_PAUSE;
        case DesktopAction::PrevTrack:  return VK_MEDIA_PREV_TRACK;
        case DesktopAction::NextTrack:  return VK_MEDIA_NEXT_TRACK;
        case DesktopAction::Screenshot: return VK_SNAPSHOT;
        default: return 0;
    }
}

double mouse_curve(float v) noexcept {
    const double a = std::fabs(static_cast<double>(v));
    const double m = 0.35 * a + 0.65 * a * a;
    return v >= 0.0f ? m : -m;
}

class WindowsVirtualInput final : public IVirtualInput {
public:
    ~WindowsVirtualInput() override { close(); }

    bool init(bool abxy_letters, bool enable_touch, LogCallback on_log) override {
        close();
        abxy_letters_.store(abxy_letters, std::memory_order_relaxed);
        {
            std::lock_guard<std::mutex> lk(rumble_mu_);
            rumble_.init(rumble_strength_);
        }

        // 1. Virtual Xbox 360 gamepad via ViGEmBus
        if (vigem_.load()) {
            client_ = vigem_.vigem_alloc();
            if (client_ && vigem_.vigem_connect(client_) == kVigemErrorNone) {
                target_ = vigem_.vigem_target_x360_alloc();
                if (target_ && vigem_.vigem_target_add(client_, target_) == kVigemErrorNone) {
                    if (vigem_.vigem_target_x360_register_notification) {
                        vigem_.vigem_target_x360_register_notification(
                            client_, target_, &WindowsVirtualInput::on_vigem_rumble, this);
                    }
                    if (on_log) on_log("Mando virtual Xbox 360 creado (ViGEmBus).");
                } else {
                    if (target_) { vigem_.vigem_target_free(target_); target_ = nullptr; }
                    vigem_.vigem_disconnect(client_);
                    vigem_.vigem_free(client_);
                    client_ = nullptr;
                    if (on_log) on_log("ViGEmBus no pudo conectar el mando virtual.");
                }
            } else {
                if (client_) { vigem_.vigem_free(client_); client_ = nullptr; }
                if (on_log) on_log("ViGEmBus no esta instalado o el servicio no responde.");
            }
        } else {
            if (on_log) on_log("Falta ViGEmClient.dll (reinstala WUP Desktop con soporte de mando virtual).");
        }

        // 2. Virtual touch screen via Win32 Touch Injection
        if (enable_touch) {
            if (InitializeTouchInjection(1, TOUCH_FEEDBACK_DEFAULT)) {
                touch_ready_ = true;
                std::lock_guard<std::mutex> tlk(touch_mu_);
                if (target_w_ <= 0 || target_h_ <= 0) {
                    target_x_ = 0;
                    target_y_ = 0;
                    target_w_ = GetSystemMetrics(SM_CXSCREEN);
                    target_h_ = GetSystemMetrics(SM_CYSCREEN);
                }
                if (on_log) on_log("Tactil virtual creado (Windows Touch Injection).");
            } else {
                if (on_log) on_log("No se pudo inicializar Windows Touch Injection.");
            }
        }
        return (target_ != nullptr) || touch_ready_;
    }

    void close() override {
        release_mouse();
        if (touch_down_ && touch_ready_) {
            POINTER_TOUCH_INFO contact{};
            contact.pointerInfo.pointerType = PT_TOUCH;
            contact.pointerInfo.pointerId = 0;
            contact.pointerInfo.pointerFlags = POINTER_FLAG_UP;
            InjectTouchInput(1, &contact);
            touch_down_ = false;
        }
        touch_ready_ = false;

        if (target_ && client_) {
            if (vigem_.vigem_target_x360_unregister_notification) {
                vigem_.vigem_target_x360_unregister_notification(target_);
            }
            vigem_.vigem_target_remove(client_, target_);
            vigem_.vigem_target_free(target_);
            target_ = nullptr;
        }
        if (client_) {
            vigem_.vigem_disconnect(client_);
            vigem_.vigem_free(client_);
            client_ = nullptr;
        }
        vigem_.unload();
    }

    bool enable_desktop_controls(LogCallback on_log) override {
        desktop_ready_ = true;
        if (on_log) on_log("Controles de escritorio y modo raton listos (Win32 SendInput).");
        return true;
    }

    void update_gamepad(const PadState& s) override {
        if (!target_ || !client_) return;

        XusbReport rep{};
        if (abxy_letters_.load(std::memory_order_relaxed)) {
            if (s.btn & PB_A) rep.wButtons |= kXusbA;
            if (s.btn & PB_B) rep.wButtons |= kXusbB;
            if (s.btn & PB_X) rep.wButtons |= kXusbX;
            if (s.btn & PB_Y) rep.wButtons |= kXusbY;
        } else {
            // Xbox positional layout: GamePad B (bottom)->A, A (right)->B, Y (left)->X, X (top)->Y
            if (s.btn & PB_B) rep.wButtons |= kXusbA;
            if (s.btn & PB_A) rep.wButtons |= kXusbB;
            if (s.btn & PB_Y) rep.wButtons |= kXusbX;
            if (s.btn & PB_X) rep.wButtons |= kXusbY;
        }
        if (s.btn & PB_L)     rep.wButtons |= kXusbLShoulder;
        if (s.btn & PB_R)     rep.wButtons |= kXusbRShoulder;
        if (s.btn & PB_PLUS)  rep.wButtons |= kXusbStart;
        if (s.btn & PB_MINUS) rep.wButtons |= kXusbBack;
        if (s.btn & PB_HOME)  rep.wButtons |= kXusbGuide;
        if (s.btn & PB_L3)    rep.wButtons |= kXusbLThumb;
        if (s.btn & PB_R3)    rep.wButtons |= kXusbRThumb;
        if (s.btn & PB_UP)    rep.wButtons |= kXusbDpadUp;
        if (s.btn & PB_DOWN)  rep.wButtons |= kXusbDpadDown;
        if (s.btn & PB_LEFT)  rep.wButtons |= kXusbDpadLeft;
        if (s.btn & PB_RIGHT) rep.wButtons |= kXusbDpadRight;

        rep.bLeftTrigger  = (s.btn & PB_ZL) ? 255 : 0;
        rep.bRightTrigger = (s.btn & PB_ZR) ? 255 : 0;
        rep.sThumbLX = static_cast<int16_t>(std::clamp(static_cast<int>(s.lx * 32767.0f), -32768, 32767));
        rep.sThumbLY = static_cast<int16_t>(std::clamp(static_cast<int>(s.ly * 32767.0f), -32768, 32767));
        rep.sThumbRX = static_cast<int16_t>(std::clamp(static_cast<int>(s.rx * 32767.0f), -32768, 32767));
        rep.sThumbRY = static_cast<int16_t>(std::clamp(static_cast<int>(s.ry * 32767.0f), -32768, 32767));

        if (have_last_rep_ && std::memcmp(&rep, &last_rep_, sizeof(rep)) == 0) return;
        vigem_.vigem_target_x360_update(client_, target_, rep);
        last_rep_ = rep;
        have_last_rep_ = true;
    }

    void update_touch(const PadState& s) override {
        if (!touch_ready_) return;
        int tx0 = 0, ty0 = 0, tw = 0, th = 0;
        {
            std::lock_guard<std::mutex> tlk(touch_mu_);
            tx0 = target_x_;
            ty0 = target_y_;
            tw = target_w_;
            th = target_h_;
        }
        if (tw <= 0 || th <= 0) return;
        const int px = tx0 + std::clamp(static_cast<int>(s.tx * tw), 0, tw - 1);
        const int py = ty0 + std::clamp(static_cast<int>(s.ty * th), 0, th - 1);

        POINTER_TOUCH_INFO contact{};
        contact.pointerInfo.pointerType = PT_TOUCH;
        contact.pointerInfo.pointerId = 0;
        contact.pointerInfo.ptPixelLocation.x = px;
        contact.pointerInfo.ptPixelLocation.y = py;
        contact.touchFlags = TOUCH_FLAG_NONE;
        contact.touchMask = TOUCH_MASK_CONTACTAREA | TOUCH_MASK_PRESSURE;
        contact.pressure = 32000;
        contact.rcContact.left = px - 2;
        contact.rcContact.right = px + 2;
        contact.rcContact.top = py - 2;
        contact.rcContact.bottom = py + 2;

        if (s.touching) {
            if (!touch_down_) {
                contact.pointerInfo.pointerFlags = POINTER_FLAG_DOWN | POINTER_FLAG_INRANGE | POINTER_FLAG_INCONTACT;
                InjectTouchInput(1, &contact);
                touch_down_ = true;
                last_tx_ = px;
                last_ty_ = py;
            } else if (px != last_tx_ || py != last_ty_) {
                contact.pointerInfo.pointerFlags = POINTER_FLAG_UPDATE | POINTER_FLAG_INRANGE | POINTER_FLAG_INCONTACT;
                InjectTouchInput(1, &contact);
                last_tx_ = px;
                last_ty_ = py;
            }
        } else if (touch_down_) {
            contact.pointerInfo.ptPixelLocation.x = last_tx_;
            contact.pointerInfo.ptPixelLocation.y = last_ty_;
            contact.pointerInfo.pointerFlags = POINTER_FLAG_UP;
            InjectTouchInput(1, &contact);
            touch_down_ = false;
        }
    }

    void tap_desktop_action(DesktopAction action) override {
        const WORD vk = action_to_vk(action);
        if (!desktop_ready_ || vk == 0) return;
        INPUT in[2]{};
        in[0].type = INPUT_KEYBOARD;
        in[0].ki.wVk = vk;
        in[1].type = INPUT_KEYBOARD;
        in[1].ki.wVk = vk;
        in[1].ki.dwFlags = KEYEVENTF_KEYUP;
        SendInput(2, in, sizeof(INPUT));
    }

    void update_mouse(const PadState& s, double dt) override {
        if (!desktop_ready_) return;
        dt = std::clamp(dt, 0.001, 0.05);
        constexpr double kCursorSpeed = 950.0;
        constexpr double kWheelSpeed = 14.0;

        mx_acc_ += mouse_curve(s.lx) * kCursorSpeed * dt;
        my_acc_ += -mouse_curve(s.ly) * kCursorSpeed * dt;
        const int dx = static_cast<int>(mx_acc_); mx_acc_ -= dx;
        const int dy = static_cast<int>(my_acc_); my_acc_ -= dy;

        wy_acc_ += mouse_curve(s.ry) * wheel_speed(kWheelSpeed) * dt;
        wx_acc_ += mouse_curve(s.rx) * wheel_speed(kWheelSpeed) * dt;
        const int wy = static_cast<int>(wy_acc_); wy_acc_ -= wy;
        const int wx = static_cast<int>(wx_acc_); wx_acc_ -= wx;

        INPUT batch[8]{};
        UINT count = 0;

        if (dx != 0 || dy != 0) {
            batch[count].type = INPUT_MOUSE;
            batch[count].mi.dx = dx;
            batch[count].mi.dy = dy;
            batch[count].mi.dwFlags = MOUSEEVENTF_MOVE;
            count++;
        }
        if (wy != 0) {
            batch[count].type = INPUT_MOUSE;
            batch[count].mi.dwFlags = MOUSEEVENTF_WHEEL;
            batch[count].mi.mouseData = static_cast<DWORD>(wy * WHEEL_DELTA);
            count++;
        }
        if (wx != 0) {
            batch[count].type = INPUT_MOUSE;
            batch[count].mi.dwFlags = MOUSEEVENTF_HWHEEL;
            batch[count].mi.mouseData = static_cast<DWORD>(wx * WHEEL_DELTA);
            count++;
        }

        const std::array<int, 5> want = {
            (s.btn & (PB_A | PB_ZR)) ? 1 : 0,
            (s.btn & (PB_B | PB_ZL)) ? 1 : 0,
            (s.btn & PB_X) ? 1 : 0,
            (s.btn & PB_L) ? 1 : 0,
            (s.btn & PB_R) ? 1 : 0,
        };
        struct BtnFlags { DWORD down; DWORD up; DWORD data; };
        static constexpr std::array<BtnFlags, 5> kFlags = {{
            {MOUSEEVENTF_LEFTDOWN,   MOUSEEVENTF_LEFTUP,   0},
            {MOUSEEVENTF_RIGHTDOWN,  MOUSEEVENTF_RIGHTUP,  0},
            {MOUSEEVENTF_MIDDLEDOWN, MOUSEEVENTF_MIDDLEUP, 0},
            {MOUSEEVENTF_XDOWN,      MOUSEEVENTF_XUP,      XBUTTON1},
            {MOUSEEVENTF_XDOWN,      MOUSEEVENTF_XUP,      XBUTTON2},
        }};
        for (size_t i = 0; i < 5 && count < 8; ++i) {
            if (want[i] != mbtn_[i]) {
                batch[count].type = INPUT_MOUSE;
                batch[count].mi.dwFlags = want[i] ? kFlags[i].down : kFlags[i].up;
                batch[count].mi.mouseData = kFlags[i].data;
                count++;
                mbtn_[i] = want[i];
            }
        }
        if (count > 0) SendInput(count, batch, sizeof(INPUT));
    }

    void release_mouse() override {
        mx_acc_ = my_acc_ = wx_acc_ = wy_acc_ = 0.0;
        struct BtnUp { DWORD up; DWORD data; };
        static constexpr std::array<BtnUp, 5> kUp = {{
            {MOUSEEVENTF_LEFTUP,   0},
            {MOUSEEVENTF_RIGHTUP,  0},
            {MOUSEEVENTF_MIDDLEUP, 0},
            {MOUSEEVENTF_XUP,      XBUTTON1},
            {MOUSEEVENTF_XUP,      XBUTTON2},
        }};
        INPUT batch[5]{};
        UINT count = 0;
        for (size_t i = 0; i < 5; ++i) {
            if (mbtn_[i]) {
                batch[count].type = INPUT_MOUSE;
                batch[count].mi.dwFlags = kUp[i].up;
                batch[count].mi.mouseData = kUp[i].data;
                count++;
                mbtn_[i] = 0;
            }
        }
        if (count > 0) SendInput(count, batch, sizeof(INPUT));
    }

    int poll_rumble(long long now_ms) override {
        std::lock_guard<std::mutex> lk(rumble_mu_);
        return rumble_.step(now_ms);
    }

    void set_rumble_strength(int strength_pct) override {
        std::lock_guard<std::mutex> lk(rumble_mu_);
        rumble_strength_ = std::clamp(strength_pct, 0, 100);
        rumble_.set_strength(rumble_strength_);
    }

    void set_abxy_letters(bool abxy_letters) override {
        abxy_letters_.store(abxy_letters, std::memory_order_relaxed);
    }

    void set_touch_target_rect(int x, int y, int width, int height) override {
        if (width > 0 && height > 0) {
            std::lock_guard<std::mutex> tlk(touch_mu_);
            target_x_ = x;
            target_y_ = y;
            target_w_ = width;
            target_h_ = height;
        }
    }

private:
    static double wheel_speed(double v) noexcept { return v; }

    static void __stdcall on_vigem_rumble(PVIGEM_CLIENT, PVIGEM_TARGET,
                                          uint8_t large_motor, uint8_t small_motor,
                                          uint8_t, void* user_data) {
        auto* self = static_cast<WindowsVirtualInput*>(user_data);
        if (!self) return;
        std::lock_guard<std::mutex> lk(self->rumble_mu_);
        self->rumble_.set_direct(large_motor, small_motor);
    }

    VigemApi vigem_;
    PVIGEM_CLIENT client_ = nullptr;
    PVIGEM_TARGET target_ = nullptr;
    XusbReport last_rep_{};
    bool have_last_rep_ = false;

    std::atomic<bool> abxy_letters_{false};
    bool touch_ready_ = false;
    bool touch_down_ = false;
    int last_tx_ = 0, last_ty_ = 0;
    std::mutex touch_mu_;
    int target_x_ = 0, target_y_ = 0, target_w_ = 0, target_h_ = 0;

    bool desktop_ready_ = false;
    std::array<int, 5> mbtn_{};
    double mx_acc_ = 0.0, my_acc_ = 0.0, wx_acc_ = 0.0, wy_acc_ = 0.0;

    std::mutex rumble_mu_;
    int rumble_strength_ = 100;
    RumbleEngine rumble_{100};
};

} // namespace

std::unique_ptr<IVirtualInput> create_win_virtual_input() {
    return std::make_unique<WindowsVirtualInput>();
}

} // namespace wup
