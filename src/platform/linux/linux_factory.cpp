// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 simonn22
#include "platform/interfaces.h"
#include "platform/linux/linux_desktop.h"

namespace wup {

std::unique_ptr<IVirtualInput> create_virtual_input() {
    return create_linux_virtual_input();
}

std::unique_ptr<IVideoCapture> create_video_capture() {
    return create_linux_video_capture();
}

std::unique_ptr<IAudioCapture> create_audio_capture() {
    return create_linux_audio_capture();
}

std::unique_ptr<IDesktopEnv> create_desktop_env() {
    return create_linux_desktop_env();
}

} // namespace wup
