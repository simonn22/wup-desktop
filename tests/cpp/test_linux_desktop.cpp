// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 simonn22
#include <cstdio>
#include <map>
#include <string>

#include <QCoreApplication>

#include "platform/linux/linux_desktop.h"

namespace {

int g_fails = 0;

#define CHECK(...) do { \
    if (!(__VA_ARGS__)) { \
        std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); \
        g_fails++; \
    } \
} while (0)

void test_detect_env() {
    std::map<std::string, std::string> kde = {
        {"XDG_SESSION_TYPE", "wayland"},
        {"XDG_CURRENT_DESKTOP", "KDE"},
    };
    auto e = wup::detect_linux_environment(&kde);
    CHECK(e.session_type == "wayland");
    CHECK(e.desktop == "kde");
    CHECK(e.portal_backend == "xdg-desktop-portal-kde");

    std::map<std::string, std::string> hypr = {
        {"WAYLAND_DISPLAY", "wayland-1"},
        {"HYPRLAND_INSTANCE_SIGNATURE", "abc"},
    };
    e = wup::detect_linux_environment(&hypr);
    CHECK(e.session_type == "wayland" && e.desktop == "hyprland");

    std::map<std::string, std::string> x11 = {
        {"DISPLAY", ":0"},
        {"XDG_CURRENT_DESKTOP", "XFCE"},
    };
    e = wup::detect_linux_environment(&x11);
    CHECK(e.session_type == "x11" && e.desktop == "xfce");
}

void test_parsers() {
    const std::string kscreen =
        "Output: 1 DP-1 enabled connected priority 1\n"
        "  Geometry: 0,0 1920x1080\n"
        "Output: 2 HDMI-A-1 disabled\n"
        "  Geometry: 1920,0 1280x720\n"
        "Output: 3 WUP-GamePad enabled\n"
        "  Geometry: 1920,0 854x480\n";
    auto outs = wup::parse_kscreen_output_infos(kscreen);
    CHECK(outs.size() == 2);
    CHECK(outs[0].name == "DP-1" && outs[0].primary && outs[0].width == 1920);
    CHECK(outs[1].name == "WUP-GamePad" && outs[1].x == 1920 && outs[1].width == 854);

    const std::string matched = wup::match_output_by_geometry(outs, std::pair{1920, 0}, std::pair{854, 480});
    CHECK(matched == "WUP-GamePad");

    // KDE Plasma 6 ANSI-colored output with portal Virtual-1 monitor
    const std::string kscreen_p6 =
        "\x1b[01;32mOutput: \x1b[0;0m1 DP-1 11111111-2222-3333-4444-555555555555\n"
        "\tenabled\n"
        "\tconnected\n"
        "\tpriority 1\n"
        "\tGeometry: 0,0 1920x1080\n"
        "\x1b[01;32mOutput: \x1b[0;0m2 Virtual-1 66666666-7777-8888-9999-aaaaaaaaaaaa\n"
        "\tenabled\n"
        "\tconnected\n"
        "\tpriority 2\n"
        "\tGeometry: 1920,0 854x480\n";
    auto outs_p6 = wup::parse_kscreen_output_infos(kscreen_p6);
    CHECK(outs_p6.size() == 2);
    CHECK(outs_p6[1].name == "Virtual-1" && outs_p6[1].width == 854 && outs_p6[1].height == 480);

    const std::string hypr_json = R"([
        {"id": 0, "name": "DP-1", "x": 0, "y": 0, "width": 2560, "height": 1440, "focused": true, "disabled": false},
        {"id": 1, "name": "HDMI-1", "disabled": true}
    ])";
    outs = wup::parse_hyprctl_monitors(hypr_json);
    CHECK(outs.size() == 1 && outs[0].name == "DP-1" && outs[0].width == 2560);

    const std::string sway_json = R"([
        {"name": "eDP-1", "active": true, "focused": true, "rect": {"x": 0, "y": 0, "width": 1920, "height": 1080}}
    ])";
    outs = wup::parse_sway_outputs(sway_json);
    CHECK(outs.size() == 1 && outs[0].name == "eDP-1");

    const std::string xrandr =
        "Screen 0: minimum 8 x 8\n"
        "DP-0 connected primary 1920x1080+0+0 (normal)\n"
        "HDMI-0 connected 854x480+1920+0 (normal)\n";
    outs = wup::parse_xrandr_outputs(xrandr);
    CHECK(outs.size() == 2 && outs[0].primary && outs[1].x == 1920);

    const std::string pactl =
        "Source #1\n"
        "  Name: alsa_output.pci.analog-stereo.monitor\n"
        "  Description: Monitor of Built-in Audio\n";
    auto srcs = wup::parse_pactl_sources(pactl);
    CHECK(srcs.size() == 1 && srcs[0].is_monitor);

    CHECK(wup::firewalld_ports_cover("50010-50024/udp"));
    CHECK(!wup::firewalld_ports_cover("80/tcp 443/tcp"));

    const std::string sway_inp = R"JSON([{"name":"Wii U GamePad Touch (wup-stream)","identifier":"1406:768:touch"}])JSON";
    CHECK(wup::parse_sway_touch_identifier(sway_inp) == "1406:768:touch");

    const std::string hypr_dev = R"JSON({"touch":[{"name":"wii-u-gamepad-touch-(wup-stream)"}]})JSON";
    CHECK(wup::parse_hyprctl_touch_device(hypr_dev) == "wii-u-gamepad-touch-(wup-stream)");

    auto xid = wup::parse_xwininfo_id("xwininfo: Window id: 0x2c00007 \"Cemu\"");
    CHECK(xid.has_value() && *xid == 0x2c00007ull);
}

} // namespace

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    test_detect_env();
    test_parsers();
    if (g_fails == 0) {
        std::printf("ALL test_linux_desktop TESTS PASSED\n");
        return 0;
    }
    return 1;
}
