// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 simonn22
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

#include <QCoreApplication>
#include <QTemporaryDir>

#include "core/audiopipe.h"
#include "core/config.h"
#include "core/ctrl_state.h"
#include "core/default_image.h"
#include "core/desktop_ctrl.h"
#include "core/dsu_server.h"
#include "core/motion_check.h"
#include "core/padmap.h"
#include "core/rumble.h"

namespace {

int g_fails = 0;

#define CHECK(...) do { \
    if (!(__VA_ARGS__)) { \
        std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #__VA_ARGS__); \
        g_fails++; \
    } \
} while (0)

void test_audiopipe() {
    wup::AudioRing ring;
    // Exact 800.8 average over 5 frames = 4004
    int sum5 = 0;
    for (int i = 0; i < 5; ++i) sum5 += ring.next_count();
    CHECK(sum5 == 4004);

    // Prebuffering returns silence until kPrebufFrames
    std::vector<int16_t> silence(801 * 2, 123);
    ring.take(silence.data(), 801);
    CHECK(silence[0] == 0 && silence[800 * 2] == 0);

    // Push enough frames and simulate slight clock drift (+0.1% faster producer)
    std::vector<int16_t> in(802 * 2);
    for (size_t i = 0; i < in.size(); ++i) in[i] = static_cast<int16_t>(i & 0x7FFF);
    ring.push(in.data(), 800);
    ring.push(in.data(), 800);
    ring.push(in.data(), 800); // 2400 >= prebuf

    std::vector<int16_t> out(802 * 2);
    for (int f = 0; f < 600; ++f) {
        const int n = ring.next_count();
        ring.push(in.data(), static_cast<size_t>(n + (f % 10 == 0 ? 1 : 0)));
        ring.take(out.data(), n);
    }
    const auto st = ring.stats();
    CHECK(st.sent > 400000);
    CHECK(st.underruns == 0);
    CHECK(st.dropped == 0);
    CHECK(ring.buffered_frames() < wup::AudioRing::kHighFrames);

    // Full 60s deterministic clock-drift test (0%, +0.2%, -0.2%) with continuous triangle wave
    const double drifts[3] = {0.0, 0.002, -0.002};
    std::vector<int16_t> blk(480 * 2);
    for (int d = 0; d < 3; ++d) {
        ring.reset();
        long seq = 0, prev = -1, exact_gaps = 0, big_jumps = 0, bad = 0, total_out = 0;
        double tprod = 0.0;
        const double prodrate = 48000.0 * (1.0 + drifts[d]);
        for (int frames = 0; frames < 3600; ++frames) {
            const double tcons = (frames + 1) / 59.94;
            while (tprod < tcons) {
                for (int i = 0; i < 480; ++i) {
                    const long ph = seq % 32000;
                    const int16_t s = static_cast<int16_t>(ph < 16000 ? ph : 32000 - ph);
                    blk[i * 2] = s;
                    blk[i * 2 + 1] = s;
                    seq++;
                }
                ring.push(blk.data(), 480);
                tprod += 480.0 / prodrate;
            }
            const int n = ring.next_count();
            ring.take(out.data(), n);
            total_out += n;
            for (int i = 0; i < n; ++i) {
                const int v = out[i * 2];
                if (out[i * 2] != out[i * 2 + 1]) bad++;
                if (v == 0 && prev < 0) continue;
                if (prev >= 0) {
                    const long diff = std::labs(static_cast<long>(v) - prev);
                    if (diff != 1) exact_gaps++;
                    if (diff > 3) big_jumps++;
                }
                prev = v;
            }
        }
        const auto dst = ring.stats();
        CHECK(total_out == 3600L * 8008 / 10);
        CHECK(dst.underruns == 0);
        CHECK(dst.dropped == 0);
        CHECK(bad == 0);
        if (d == 0) CHECK(exact_gaps == 0);
        else CHECK(big_jumps == 0);
    }
}

void test_rumble() {
    wup::RumbleEngine r(100);
    CHECK(r.upload(0, 65535, 0, 1000, 0) == 0);
    CHECK(r.upload(-1, 65535, 0, 1000, 0) < 0);
    r.play(0, 1, 100);
    CHECK(r.step(100) == 1);
    CHECK(r.step(500) == 1);
    CHECK(r.step(1200) == 0); // expired

    // 50% strength PWM duty cycle check
    r.init(50);
    r.upload(0, 65535, 0, 5000, 0);
    r.play(0, 1, 0);
    int on_ticks = 0;
    constexpr int kTicks = 100;
    for (int i = 0; i < kTicks; ++i) {
        on_ticks += r.step(static_cast<long long>(i) * wup::RumbleEngine::kStepMs);
    }
    CHECK(on_ticks >= 45 && on_ticks <= 55);

    // Direct motor mode (Windows ViGEm path)
    r.init(100);
    r.set_direct(255, 0);
    CHECK(r.step(0) == 1);
    r.set_direct(0, 0);
    CHECK(r.step(20) == 0);
}

void test_desktop_ctrl() {
    std::vector<wup::DesktopAction> actions;
    std::vector<int> bl;
    std::vector<bool> mouse;

    wup::DesktopControls d;
    d.init(WUPSTREAM_TV, {
        [&](wup::DesktopAction a) { actions.push_back(a); },
        [&](int delta) { bl.push_back(delta); },
        [&](bool on) { mouse.push_back(on); },
    });

    // Short tap of modifier -> Launcher
    CHECK(d.update(WUPSTREAM_TV, 1.0) == ~0u);
    CHECK(d.update(0, 1.2) == 0u);
    CHECK(actions.size() == 1 && actions[0] == wup::DesktopAction::Launcher);

    // Chord TV + PLUS (with auto-repeat)
    actions.clear();
    CHECK(d.update(WUPSTREAM_TV, 2.0) == ~0u);
    CHECK(d.update(WUPSTREAM_TV | WUPSTREAM_PLUS, 2.05) == ~0u);
    CHECK(actions.size() == 1 && actions[0] == wup::DesktopAction::VolumeUp);
    d.update(WUPSTREAM_TV | WUPSTREAM_PLUS, 2.50);
    CHECK(actions.size() == 2);
    // Releasing modifier while PLUS still held swallows PLUS until released
    CHECK((d.update(WUPSTREAM_PLUS, 2.55) & WUPSTREAM_PLUS) != 0);
    CHECK(d.update(0, 2.60) == 0u);

    // Brightness + screen toggle + mouse toggle
    d.update(WUPSTREAM_TV | WUPSTREAM_UP, 3.0);
    d.update(WUPSTREAM_TV | WUPSTREAM_ZL, 3.1);
    d.update(WUPSTREAM_TV | WUPSTREAM_L3, 3.2);
    d.update(0, 3.3);
    CHECK(bl.size() == 2 && bl[0] == 1 && bl[1] == 0);
    CHECK(mouse.size() == 1 && mouse[0] == true);
}

void test_ctrl_state() {
    wup::CtrlState st;
    CHECK(wup::ctrl_apply_lines(st,
        "stick-deadzone 0.15\n"
        "gyro-scale 130\n"
        "gyro-deadzone 1.2\n"
        "axis-map yzx\n"
        "accel-map zxy\n"
        "gyro-flip xz\n"
        "accel-flip y\n"
        "abxy-letters 1\n"
        "rumble-strength 65\n"
        "backlight 5\n"
        "screen toggle\n"
        "rumble-pulse\n"
        "touch-rect 0.1 0.0 0.9 1.0\n") == 13);

    CHECK(std::fabs(st.stick_deadzone - 0.15f) < 1e-5f);
    CHECK(std::fabs(st.gyro_dps_per_unit - (1.0f / 130.0f)) < 1e-6f);
    CHECK(st.axis_map == std::array<int, 3>({1, 2, 0}));
    CHECK(st.have_accel_map && st.accel_map == std::array<int, 3>({2, 0, 1}));
    CHECK(st.gyro_sign == std::array<float, 3>({-1.0f, 1.0f, -1.0f}));
    CHECK(st.accel_sign == std::array<float, 3>({1.0f, -1.0f, 1.0f}));
    CHECK(st.abxy_letters && st.req_abxy);
    CHECK(st.rumble_strength == 65 && st.req_rumble_strength);
    CHECK(st.req_backlight == 5);
    CHECK(st.req_screen == 2);
    CHECK(st.req_rumble_pulse);
    CHECK(std::fabs(st.touch_rect.x0 - 0.1f) < 1e-5f);
}

void test_padmap_and_touch_rect() {
    const auto r16_9 = wup::compute_touch_rect(1920, 1080);
    CHECK(r16_9.x0 == 0.0f && r16_9.y0 == 0.0f && r16_9.x1 == 1.0f && r16_9.y1 == 1.0f);

    // 4:3 inside 16:9 -> pillarbox
    const auto r4_3 = wup::compute_touch_rect(1024, 768);
    CHECK(r4_3.x0 > 0.1f && r4_3.x1 < 0.9f && r4_3.y0 == 0.0f && r4_3.y1 == 1.0f);

    wup::PadState s{};
    s.touching = true;
    s.tx = 0.02f; // inside black pillarbox bar
    s.ty = 0.5f;
    wup::pad_apply_touch_rect(s, r4_3);
    CHECK(!s.touching);

    s.touching = true;
    s.tx = 0.5f;
    s.ty = 0.5f;
    wup::pad_apply_touch_rect(s, r4_3);
    CHECK(s.touching && std::fabs(s.tx - 0.5f) < 1e-4f);
}

void test_config_profiles_and_gyrometer() {
    QTemporaryDir tmp;
    CHECK(tmp.isValid());
    const std::string cfg_path = tmp.filePath("config.json").toStdString();
    const std::string def_path = tmp.filePath("defaults.json").toStdString();
    const std::string prof_dir = tmp.filePath("profiles").toStdString();

    wup::Config def;
    def.axis_map = "yzx";
    def.gyro_scale = 129.8;
    CHECK(def.save_motion_defaults(def_path));

    wup::Config loaded = wup::Config::load(cfg_path, def_path);
    CHECK(loaded.axis_map == "yzx");
    CHECK(std::fabs(loaded.gyro_scale - 129.8) < 0.01);

    loaded.mode = "virtual";
    loaded.abxy_letters = true;
    CHECK(loaded.save(cfg_path));

    wup::Config reloaded = wup::Config::load(cfg_path, def_path);
    CHECK(reloaded.mode == "virtual" && reloaded.abxy_letters);

    // Profiles + built-in presets
    const std::string slug = wup::save_profile("Mi Juego!", reloaded, prof_dir);
    CHECK(!slug.empty());
    const auto names = wup::list_profiles(prof_dir);
    CHECK(names.size() == 1 && names[0] == slug);

    auto cemu = wup::load_profile("cemu", reloaded, prof_dir);
    CHECK(cemu.has_value() && cemu->abxy_letters && cemu->audio_sink);
    CHECK(wup::delete_profile(slug, prof_dir));
    CHECK(wup::list_profiles(prof_dir).empty());

    // GyroMeter
    wup::GyroMeter gm;
    wup::TelemetrySample ts{};
    ts.calibrated = true;
    ts.gyro = {1310, 0, 0};
    ts.bias = {0, 0, 0};
    ts.t_sec = 0.0;
    gm.feed(ts);
    ts.t_sec = 0.1;
    gm.feed(ts); // 131 raw*s -> 1 deg at scale 131
    CHECK(gm.dominant_axis() == 0);
    auto sc = gm.scale_for(1.0);
    CHECK(sc.has_value() && std::fabs(*sc - 131.0) < 0.1);
}

void test_dsu_roundtrip() {
    constexpr uint16_t kTestPort = 26769;
    wup::DsuServer srv;
    CHECK(srv.start(kTestPort));

    wup::DsuClient cli(kTestPort);
    CHECK(cli.is_open());
    cli.subscribe();

    wup::PadState st{};
    st.accel = {0.0f, -1.0f, 0.0f};
    st.gyro = {12.5f, -3.0f, 4.25f};
    st.battery = 80;

    // Poll request then send packet
    srv.poll_and_send(st, 1000000ull, false);
    srv.poll_and_send(st, 1020000ull, true);

    auto sample = cli.read();
    CHECK(sample.has_value());
    if (sample) {
        CHECK(std::fabs(sample->accel.y - (-1.0)) < 1e-4);
        CHECK(std::fabs(sample->gyro.x - 12.5) < 1e-4);
    }
    cli.close();
    srv.stop();
}

void test_default_image() {
    std::vector<uint8_t> img;
    wup::draw_default_gamepad_image(img);
    CHECK(img.size() == wup::kFrameBytes);
    CHECK(img[3] == 255);
}

void test_motion_selftest() {
    const int rc = wup::motion_check_selftest();
    CHECK(rc == 0);
}

} // namespace

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    test_audiopipe();
    test_rumble();
    test_desktop_ctrl();
    test_ctrl_state();
    test_padmap_and_touch_rect();
    test_config_profiles_and_gyrometer();
    test_dsu_roundtrip();
    test_default_image();
    test_motion_selftest();

    if (g_fails == 0) {
        std::printf("ALL wup_core TESTS PASSED\n");
        return 0;
    }
    std::fprintf(stderr, "%d FAILURE(S)\n", g_fails);
    return 1;
}
