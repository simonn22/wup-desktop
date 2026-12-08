// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 simonn22
#include "platform/interfaces.h"
#include "platform/windows/win_internal.h"

namespace wup {

std::unique_ptr<IVirtualInput> create_virtual_input() {
    return create_win_virtual_input();
}

std::unique_ptr<IVideoCapture> create_video_capture() {
    return create_win_video_capture();
}

std::unique_ptr<IAudioCapture> create_audio_capture() {
    return create_win_audio_capture();
}

std::unique_ptr<IDesktopEnv> create_desktop_env() {
    return create_win_desktop_env();
}

} // namespace wup
