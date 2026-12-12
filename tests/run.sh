#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 simonn22
set -eu
cd "$(dirname "$0")/.."

BUILD_DIR="${BUILD_DIR:-build-linux}"
if [ ! -d "$BUILD_DIR" ]; then
    cmake --preset linux-release
fi
cmake --build "$BUILD_DIR"
ctest --test-dir "$BUILD_DIR" --output-on-failure
