// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 simonn22
#pragma once

#include <memory>
#include <string>

#include "platform/interfaces.h"

namespace wup {

std::unique_ptr<IVirtualInput> create_win_virtual_input();
std::unique_ptr<IVideoCapture> create_win_video_capture();
std::unique_ptr<IAudioCapture> create_win_audio_capture();
std::unique_ptr<IDesktopEnv> create_win_desktop_env();

enum class WindowsVddState {
    NotInstalled,
    DisabledOrError,
    Detached,
    Active,
};

struct WindowsVddStatus {
    WindowsVddState state = WindowsVddState::NotInstalled;
    std::string device_name; // Win32 display name (e.g. "\\\\.\\DISPLAY2") when Active or Detached
    std::string detail;      // Friendly device description or PnP problem detail
};

// Inspects active/detached display adapters and PnP Display devices for a Virtual Display Driver
// (VirtualDrivers/MttVDD or SudoVDA).
WindowsVddStatus probe_windows_virtual_display();

// Returns the Win32 device name (e.g. "\\\\.\\DISPLAY2") of an active Virtual Display Driver
// (VirtualDrivers/MttVDD or SudoVDA), or empty string if none is active.
std::string find_windows_virtual_display_device();

} // namespace wup
