// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 simonn22
#include "core/dsu_server.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>

static_assert(std::endian::native == std::endian::little, "DsuServer requires little-endian host");

#ifdef _WIN32
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <winsock2.h>
#  include <ws2tcpip.h>
using SocketHandle = SOCKET;
static constexpr SocketHandle kInvalidSocket = INVALID_SOCKET;
static inline void close_socket(SocketHandle s) { closesocket(s); }
#else
#  include <arpa/inet.h>
#  include <fcntl.h>
#  include <netinet/in.h>
#  include <sys/socket.h>
#  include <unistd.h>
using SocketHandle = int;
static constexpr SocketHandle kInvalidSocket = -1;
static inline void close_socket(SocketHandle s) { ::close(s); }
#endif

namespace wup {

namespace {

std::array<uint32_t, 256> make_crc_table() noexcept {
    std::array<uint32_t, 256> tab{};
    for (uint32_t i = 0; i < 256; ++i) {
        uint32_t c = i;
        for (int k = 0; k < 8; ++k) {
            c = (c >> 1) ^ (0xEDB88320u & (~(c & 1u) + 1u));
        }
        tab[i] = c;
    }
    return tab;
}

const std::array<uint32_t, 256> kCrcTab = make_crc_table();

inline void put16(uint8_t* p, uint16_t v) { std::memcpy(p, &v, 2); }
inline void put32(uint8_t* p, uint32_t v) { std::memcpy(p, &v, 4); }
inline void put64(uint8_t* p, uint64_t v) { std::memcpy(p, &v, 8); }
inline void putf(uint8_t* p, float v)     { std::memcpy(p, &v, 4); }

inline uint8_t axis8(float v) noexcept {
    const int x = static_cast<int>(128.0f + v * 127.0f);
    return static_cast<uint8_t>(std::clamp(x, 0, 255));
}

size_t dsu_begin(uint8_t* p, uint32_t type) {
    std::memset(p, 0, 20);
    std::memcpy(p, "DSUS", 4);
    put16(p + 4, DsuServer::kProtocolVersion);
    put32(p + 12, DsuServer::kServerId);
    put32(p + 16, type);
    return 20;
}

void dsu_finish(uint8_t* p, size_t len) {
    put16(p + 6, static_cast<uint16_t>(len - 16));
    put32(p + 8, 0);
    put32(p + 8, DsuServer::crc32(p, len));
}

size_t put_slot_info(uint8_t* p, size_t o, int slot, uint8_t batt) {
    static constexpr uint8_t kMac[6] = {0x57, 0x55, 0x50, 0x00, 0x00, 0x01};
    p[o++] = static_cast<uint8_t>(slot);
    p[o++] = (slot == 0) ? 2 : 0; // connected
    p[o++] = (slot == 0) ? 2 : 0; // full gyro model
    p[o++] = (slot == 0) ? 1 : 0; // USB connection
    std::memcpy(p + o, kMac, 6);
    o += 6;
    p[o++] = (slot == 0) ? batt : 0;
    return o;
}

} // namespace

struct DsuServer::Impl {
    struct Client {
        sockaddr_in addr{};
        uint64_t last_us = 0;
        bool used = false;
    };

    SocketHandle sock = kInvalidSocket;
#ifdef _WIN32
    bool wsa_ready = false;
#endif
    std::array<Client, kMaxClients> clients{};
    uint32_t packet_no = 0;
    uint8_t batt_byte = 0x05;
    uint64_t last_poll_us = 0;

    void poll_requests(uint64_t now_us) {
        for (auto& c : clients) {
            if (c.used && now_us > c.last_us && (now_us - c.last_us) > kClientTimeoutUs) {
                c.used = false;
            }
        }
        uint8_t buf[256];
        for (;;) {
            sockaddr_in from{};
            socklen_t fl = sizeof(from);
            const auto n = recvfrom(sock, reinterpret_cast<char*>(buf), sizeof(buf), 0,
                                    reinterpret_cast<sockaddr*>(&from), &fl);
            if (n <= 0) break;
            if (n < 20 || std::memcmp(buf, "DSUC", 4) != 0) continue;

            uint16_t payload_len = 0;
            uint32_t rx_crc = 0;
            std::memcpy(&payload_len, buf + 6, 2);
            std::memcpy(&rx_crc, buf + 8, 4);
            const size_t total_len = 16u + static_cast<size_t>(payload_len);
            if (total_len > static_cast<size_t>(n) || total_len < 20u) continue;
            if (rx_crc != 0) {
                uint8_t zero[4] = {0, 0, 0, 0};
                std::memcpy(buf + 8, zero, 4);
                const uint32_t calc_crc = DsuServer::crc32(buf, total_len);
                if (calc_crc != rx_crc) continue;
            }

            uint32_t type = 0;
            std::memcpy(&type, buf + 16, 4);
            uint8_t out[64];

            if (type == 0x100000u) {
                size_t o = dsu_begin(out, type);
                put16(out + o, kProtocolVersion);
                o += 2;
                dsu_finish(out, o);
                sendto(sock, reinterpret_cast<const char*>(out), static_cast<int>(o), 0,
                       reinterpret_cast<const sockaddr*>(&from), sizeof(from));
            } else if (type == 0x100001u && n >= 24) {
                int32_t count = 0;
                std::memcpy(&count, buf + 20, 4);
                for (int i = 0; i < count && i < 4 && 24 + i < n; ++i) {
                    size_t o = dsu_begin(out, type);
                    o = put_slot_info(out, o, buf[24 + i], batt_byte);
                    out[o++] = 0;
                    dsu_finish(out, o);
                    sendto(sock, reinterpret_cast<const char*>(out), static_cast<int>(o), 0,
                           reinterpret_cast<const sockaddr*>(&from), sizeof(from));
                }
            } else if (type == 0x100002u) {
                int slot = -1;
                for (int i = 0; i < kMaxClients; ++i) {
                    if (clients[i].used &&
                        clients[i].addr.sin_addr.s_addr == from.sin_addr.s_addr &&
                        clients[i].addr.sin_port == from.sin_port) {
                        slot = i;
                        break;
                    }
                    if (!clients[i].used && slot < 0) slot = i;
                }
                if (slot >= 0) {
                    clients[slot].addr = from;
                    clients[slot].last_us = now_us;
                    clients[slot].used = true;
                }
            }
        }
    }

    void send_data(const PadState& s, uint64_t now_us) {
        int active = 0;
        for (auto& c : clients) {
            if (!c.used) continue;
            if (now_us > c.last_us && (now_us - c.last_us) > kClientTimeoutUs) {
                c.used = false;
                continue;
            }
            active++;
        }
        if (active == 0) return;

        uint8_t p[100];
        size_t o = dsu_begin(p, 0x100002u);
        o = put_slot_info(p, o, 0, batt_byte);
        p[o++] = 1; // connected
        put32(p + o, packet_no++);
        o += 4;

        const uint32_t b = s.btn;
        p[o++] = static_cast<uint8_t>(
            ((b & PB_MINUS) ? 0x01 : 0) | ((b & PB_L3) ? 0x02 : 0) |
            ((b & PB_R3) ? 0x04 : 0)    | ((b & PB_PLUS) ? 0x08 : 0) |
            ((b & PB_UP) ? 0x10 : 0)    | ((b & PB_RIGHT) ? 0x20 : 0) |
            ((b & PB_DOWN) ? 0x40 : 0)  | ((b & PB_LEFT) ? 0x80 : 0));
        p[o++] = static_cast<uint8_t>(
            ((b & PB_X) ? 0x80 : 0)  | ((b & PB_A) ? 0x40 : 0) |
            ((b & PB_B) ? 0x20 : 0)  | ((b & PB_Y) ? 0x10 : 0) |
            ((b & PB_R) ? 0x08 : 0)  | ((b & PB_L) ? 0x04 : 0) |
            ((b & PB_ZR) ? 0x02 : 0) | ((b & PB_ZL) ? 0x01 : 0));
        p[o++] = (b & PB_HOME) ? 1 : 0;
        p[o++] = 0; // touchpad button

        p[o++] = axis8(s.lx);
        p[o++] = axis8(s.ly);
        p[o++] = axis8(s.rx);
        p[o++] = axis8(s.ry);

        p[o++] = (b & PB_LEFT) ? 255 : 0;
        p[o++] = (b & PB_DOWN) ? 255 : 0;
        p[o++] = (b & PB_RIGHT) ? 255 : 0;
        p[o++] = (b & PB_UP) ? 255 : 0;
        p[o++] = (b & PB_X) ? 255 : 0;
        p[o++] = (b & PB_A) ? 255 : 0;
        p[o++] = (b & PB_B) ? 255 : 0;
        p[o++] = (b & PB_Y) ? 255 : 0;
        p[o++] = (b & PB_R) ? 255 : 0;
        p[o++] = (b & PB_L) ? 255 : 0;
        p[o++] = (b & PB_ZR) ? 255 : 0;
        p[o++] = (b & PB_ZL) ? 255 : 0;

        p[o++] = s.touching ? 1 : 0;
        p[o++] = 0;
        put16(p + o, static_cast<uint16_t>(std::clamp(static_cast<int>(s.tx * 1919.0f), 0, 1919)));
        o += 2;
        put16(p + o, static_cast<uint16_t>(std::clamp(static_cast<int>(s.ty * 941.0f), 0, 941)));
        o += 2;
        std::memset(p + o, 0, 6);
        o += 6;

        put64(p + o, now_us);
        o += 8;
        for (int i = 0; i < 3; ++i) { putf(p + o, s.accel[static_cast<size_t>(i)]); o += 4; }
        for (int i = 0; i < 3; ++i) { putf(p + o, s.gyro[static_cast<size_t>(i)]);  o += 4; }
        dsu_finish(p, o);

        for (const auto& c : clients) {
            if (!c.used) continue;
            sendto(sock, reinterpret_cast<const char*>(p), static_cast<int>(o), 0,
                   reinterpret_cast<const sockaddr*>(&c.addr), sizeof(c.addr));
        }
    }
};

DsuServer::DsuServer() : impl_(new Impl()) {}

DsuServer::~DsuServer() {
    stop();
    delete impl_;
}

uint32_t DsuServer::crc32(const uint8_t* data, size_t len) noexcept {
    uint32_t c = ~0u;
    for (size_t i = 0; i < len; ++i) {
        c = (c >> 8) ^ kCrcTab[(c ^ data[i]) & 0xFFu];
    }
    return ~c;
}

uint8_t DsuServer::battery_byte(int battery, bool charging, bool plugged) noexcept {
    if (charging) return 0xEE;
    if (plugged && battery >= 95) return 0xEF;
    if (battery < 0) return 0x05;
    if (battery <= 10) return 0x01;
    if (battery <= 30) return 0x02;
    if (battery <= 60) return 0x03;
    if (battery <= 85) return 0x04;
    return 0x05;
}

bool DsuServer::start(uint16_t port) {
    stop();
#ifdef _WIN32
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) return false;
    impl_->wsa_ready = true;
#endif
    SocketHandle s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s == kInvalidSocket) {
        stop();
        return false;
    }

#ifdef _WIN32
    u_long nonblock = 1;
    ioctlsocket(s, FIONBIO, &nonblock);
#else
    int flags = fcntl(s, F_GETFL, 0);
    if (flags >= 0) fcntl(s, F_SETFL, flags | O_NONBLOCK);
#endif

    int one = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&one), sizeof(one));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(s, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0) {
        close_socket(s);
        stop();
        return false;
    }
    impl_->sock = s;
    impl_->last_poll_us = 0;
    return true;
}

void DsuServer::stop() {
    if (!impl_) return;
    if (impl_->sock != kInvalidSocket) {
        close_socket(impl_->sock);
        impl_->sock = kInvalidSocket;
    }
    for (auto& c : impl_->clients) c.used = false;
#ifdef _WIN32
    if (impl_->wsa_ready) {
        WSACleanup();
        impl_->wsa_ready = false;
    }
#endif
}

bool DsuServer::is_running() const noexcept {
    return impl_ && impl_->sock != kInvalidSocket;
}

void DsuServer::poll_and_send(const PadState& state, uint64_t now_us, bool send_data) {
    if (!is_running()) return;
    impl_->batt_byte = battery_byte(state.battery, state.charging, state.plugged);
    if (impl_->last_poll_us == 0 || (now_us >= impl_->last_poll_us && (now_us - impl_->last_poll_us) >= 33000ull)) {
        impl_->last_poll_us = now_us;
        impl_->poll_requests(now_us);
    }
    if (send_data) {
        impl_->send_data(state, now_us);
    }
}

} // namespace wup
