/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 simonn22
 */
/*
 * ctrl.h: canal de control en vivo por socket Unix datagrama (AF_UNIX / SOCK_DGRAM).
 *
 * Permite cambiar ajustes en caliente sin reiniciar desktop2pad (ni perder el mando virtual,
 * el monitor virtual ni el audio):
 *   stick-deadzone <0..0.9>
 *   gyro-scale <N>
 *   gyro-deadzone <DPS>
 *   axis-map <XYZ>
 *   accel-map <XYZ|same>
 *   gyro-flip <XYZ|none>
 *   accel-flip <XYZ|none>
 *   abxy-letters <0|1>
 *   rumble-strength <0..100>
 *   rumble-pulse
 *   backlight <1..6>
 *   screen <0|1|toggle>
 *   telemetry <0|1>
 *   touch-rect <x0> <y0> <x1> <y1>
 *
 * Sin dependencias de uinput ni libwupstream para poder probarla sola (tests/test_ctrl.c).
 * GPL-3.0-or-later
 */
#pragma once
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

typedef struct {
    float stick_deadzone;
    float gyro_dps_per_unit;
    float gyro_deadzone;
    int axis_map[3];
    int accel_map[3];
    int have_accel_map;
    float gyro_sign[3];
    float accel_sign[3];
    int abxy_letters;
    int rumble_strength;
    int telemetry;
    float touch_rect[4];     /* x0, y0, x1, y1 normalizados (area util sin bandas negras) */

    /* peticiones puntuales que consume el bucle principal */
    int req_abxy;
    int req_rumble_strength;
    int req_backlight;       /* 0 = nada; 1..6 = aplicar brillo y encender */
    int req_screen;          /* -1 = nada; 0 = apagar; 1 = encender; 2 = alternar */
    int req_rumble_pulse;    /* 1 = pulso corto de prueba */
} ctrl_state_t;

static inline void ctrl_parse_flips(float sign[3], const char *axes)
{
    sign[0] = sign[1] = sign[2] = 1.0f;
    if (!axes || !strcmp(axes, "none") || !strcmp(axes, "-")) return;
    for (; *axes; axes++)
        if (*axes >= 'x' && *axes <= 'z') sign[*axes - 'x'] = -sign[*axes - 'x'];
}

static inline int ctrl_parse_map(int dst[3], const char *m)
{
    if (!m || strlen(m) != 3) return 0;
    for (int i = 0; i < 3; i++) {
        if (m[i] < 'x' || m[i] > 'z') return 0;
        dst[i] = m[i] - 'x';
    }
    return 1;
}

static inline int ctrl_apply_line(ctrl_state_t *st, const char *line)
{
    char cmd[32] = "", arg[64] = "";
    int n = sscanf(line, "%31s %63s", cmd, arg);
    if (n < 1) return 0;

    if (!strcmp(cmd, "rumble-pulse")) {
        st->req_rumble_pulse = 1;
        return 1;
    }
    if (n < 2) return 0;

    if (!strcmp(cmd, "stick-deadzone")) {
        float v = (float)atof(arg);
        if (v < 0.0f) v = 0.0f;
        if (v > 0.9f) v = 0.9f;
        st->stick_deadzone = v;
        return 1;
    }
    if (!strcmp(cmd, "gyro-scale")) {
        float v = (float)atof(arg);
        if (v <= 1.0f) return 0;
        st->gyro_dps_per_unit = 1.0f / v;
        return 1;
    }
    if (!strcmp(cmd, "gyro-deadzone")) {
        float v = (float)atof(arg);
        if (v < 0.0f) v = 0.0f;
        st->gyro_deadzone = v;
        return 1;
    }
    if (!strcmp(cmd, "axis-map")) {
        int tmp[3];
        if (!ctrl_parse_map(tmp, arg)) return 0;
        memcpy(st->axis_map, tmp, sizeof tmp);
        return 1;
    }
    if (!strcmp(cmd, "accel-map")) {
        if (!strcmp(arg, "same") || !strcmp(arg, "-")) {
            st->have_accel_map = 0;
            return 1;
        }
        int tmp[3];
        if (!ctrl_parse_map(tmp, arg)) return 0;
        memcpy(st->accel_map, tmp, sizeof tmp);
        st->have_accel_map = 1;
        return 1;
    }
    if (!strcmp(cmd, "gyro-flip")) {
        ctrl_parse_flips(st->gyro_sign, arg);
        return 1;
    }
    if (!strcmp(cmd, "accel-flip")) {
        ctrl_parse_flips(st->accel_sign, arg);
        return 1;
    }
    if (!strcmp(cmd, "abxy-letters")) {
        st->abxy_letters = atoi(arg) ? 1 : 0;
        st->req_abxy = 1;
        return 1;
    }
    if (!strcmp(cmd, "rumble-strength")) {
        int v = atoi(arg);
        if (v < 0) v = 0;
        if (v > 100) v = 100;
        st->rumble_strength = v;
        st->req_rumble_strength = 1;
        return 1;
    }
    if (!strcmp(cmd, "backlight")) {
        int v = atoi(arg);
        if (v < 1) v = 1;
        if (v > 6) v = 6;
        st->req_backlight = v;
        return 1;
    }
    if (!strcmp(cmd, "screen")) {
        if (!strcmp(arg, "0") || !strcmp(arg, "off")) st->req_screen = 0;
        else if (!strcmp(arg, "1") || !strcmp(arg, "on")) st->req_screen = 1;
        else if (!strcmp(arg, "toggle")) st->req_screen = 2;
        else return 0;
        return 1;
    }
    if (!strcmp(cmd, "telemetry")) {
        st->telemetry = atoi(arg) ? 1 : 0;
        return 1;
    }
    if (!strcmp(cmd, "touch-rect")) {
        float x0, y0, x1, y1;
        if (sscanf(line, "%31s %f %f %f %f", cmd, &x0, &y0, &x1, &y1) != 5) return 0;
        if (x0 < 0.0f || y0 < 0.0f || x1 > 1.0f || y1 > 1.0f) return 0;
        if (x1 - x0 < 0.05f || y1 - y0 < 0.05f) return 0;
        st->touch_rect[0] = x0;
        st->touch_rect[1] = y0;
        st->touch_rect[2] = x1;
        st->touch_rect[3] = y1;
        return 1;
    }
    return 0;
}

static inline int ctrl_open(const char *path)
{
    if (!path || !*path) return -1;
    struct sockaddr_un a;
    memset(&a, 0, sizeof a);
    if (strlen(path) >= sizeof a.sun_path) return -1;
    int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK, 0);
    if (fd < 0) return -1;
    a.sun_family = AF_UNIX;
    snprintf(a.sun_path, sizeof a.sun_path, "%s", path);
    unlink(path);
    if (bind(fd, (struct sockaddr *)&a, sizeof a) < 0) {
        close(fd);
        return -1;
    }
    chmod(path, 0600);
    return fd;
}

static inline int ctrl_poll(int fd, ctrl_state_t *st)
{
    if (fd < 0) return 0;
    int applied = 0;
    char buf[512];
    for (;;) {
        ssize_t n = recv(fd, buf, sizeof buf - 1, 0);
        if (n <= 0) break;
        buf[n] = '\0';
        char *p = buf;
        while (*p) {
            char *nl = strchr(p, '\n');
            if (nl) *nl = '\0';
            applied += ctrl_apply_line(st, p);
            if (!nl) break;
            p = nl + 1;
        }
    }
    return applied;
}

static inline void ctrl_close(int fd, const char *path)
{
    if (fd >= 0) close(fd);
    if (path && *path) unlink(path);
}
