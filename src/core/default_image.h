// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 simonn22
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "core/types.h"

namespace wup {

// Draws the default 854x480 GamePad silhouette RGBA buffer (used in gamepad-only mode).
void draw_default_gamepad_image(std::vector<uint8_t>& out_rgba);

// Loads either a raw 854x480 .rgba file or any Qt-supported image (PNG/JPG/BMP/WebP),
// letterboxed/scaled to 854x480 RGBA. Returns false on failure (caller can fall back to default).
bool load_static_image_rgba(const std::string& path, std::vector<uint8_t>& out_rgba, std::string& error);

} // namespace wup
