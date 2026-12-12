// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 simonn22
#pragma once

#include <array>
#include <cstdint>

#include "core/types.h"

namespace wup {

// Cemuhook DSU UDP server on 127.0.0.1:26760 (cross-platform POSIX + Winsock2).
class DsuServer {
public:
    static constexpr uint16_t kDefaultPort = kDsuPort;
    static constexpr uint16_t kProtocolVersion = 1001;
    static constexpr uint32_t kServerId = 0x57555053u; // "WUPS"
    static constexpr int kMaxClients = 4;
    static constexpr uint64_t kClientTimeoutUs = 5000000ull;

    DsuServer();
    ~DsuServer();

    DsuServer(const DsuServer&) = delete;
    DsuServer& operator=(const DsuServer&) = delete;

    bool start(uint16_t port = kDefaultPort);
    void stop();
    bool is_running() const noexcept;

    void poll_and_send(const PadState& state, uint64_t now_us, bool send_data);

    static uint32_t crc32(const uint8_t* data, size_t len) noexcept;
    static uint8_t battery_byte(int battery, bool charging, bool plugged) noexcept;

private:
    struct Impl;
    Impl* impl_ = nullptr;
};

} // namespace wup
