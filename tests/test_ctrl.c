/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 simonn22
 */
/* Prueba del canal de control en vivo (ctrl.h): parseo de comandos y socket AF_UNIX datagrama. */
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include "ctrl.h"

static int fails;
static void check(const char *name, int ok)
{
    printf("%s %s\n", ok ? "OK   " : "FALLA", name);
    fails += !ok;
}

int main(void)
{
    ctrl_state_t st;
    memset(&st, 0, sizeof st);
    st.req_screen = -1;
    st.gyro_sign[0] = st.gyro_sign[1] = st.gyro_sign[2] = 1.0f;
    st.accel_sign[0] = st.accel_sign[1] = st.accel_sign[2] = 1.0f;

    check("stick-deadzone valido", ctrl_apply_line(&st, "stick-deadzone 0.15") == 1
          && fabsf(st.stick_deadzone - 0.15f) < 1e-4f);
    check("stick-deadzone se limita a 0.9", ctrl_apply_line(&st, "stick-deadzone 2.0") == 1
          && fabsf(st.stick_deadzone - 0.9f) < 1e-4f);
    check("gyro-scale valido", ctrl_apply_line(&st, "gyro-scale 130.0") == 1
          && fabsf(st.gyro_dps_per_unit - (1.0f / 130.0f)) < 1e-6f);
    check("gyro-scale <= 1 rechazado", ctrl_apply_line(&st, "gyro-scale 0.5") == 0);
    check("gyro-deadzone valido", ctrl_apply_line(&st, "gyro-deadzone 1.2") == 1
          && fabsf(st.gyro_deadzone - 1.2f) < 1e-4f);

    check("axis-map valido", ctrl_apply_line(&st, "axis-map yzx") == 1
          && st.axis_map[0] == 1 && st.axis_map[1] == 2 && st.axis_map[2] == 0);
    check("axis-map invalido rechazado", ctrl_apply_line(&st, "axis-map abc") == 0);

    check("accel-map independiente", ctrl_apply_line(&st, "accel-map zxy") == 1
          && st.have_accel_map == 1 && st.accel_map[0] == 2 && st.accel_map[1] == 0 && st.accel_map[2] == 1);
    check("accel-map same vuelve a compartir eje", ctrl_apply_line(&st, "accel-map same") == 1
          && st.have_accel_map == 0);

    check("gyro-flip xz", ctrl_apply_line(&st, "gyro-flip xz") == 1
          && st.gyro_sign[0] < 0 && st.gyro_sign[1] > 0 && st.gyro_sign[2] < 0);
    check("gyro-flip none limpia signos", ctrl_apply_line(&st, "gyro-flip none") == 1
          && st.gyro_sign[0] > 0 && st.gyro_sign[1] > 0 && st.gyro_sign[2] > 0);
    check("accel-flip y", ctrl_apply_line(&st, "accel-flip y") == 1
          && st.accel_sign[0] > 0 && st.accel_sign[1] < 0 && st.accel_sign[2] > 0);

    check("abxy-letters 1", ctrl_apply_line(&st, "abxy-letters 1") == 1
          && st.abxy_letters == 1 && st.req_abxy == 1);
    check("rumble-strength 45", ctrl_apply_line(&st, "rumble-strength 45") == 1
          && st.rumble_strength == 45 && st.req_rumble_strength == 1);
    check("rumble-pulse", ctrl_apply_line(&st, "rumble-pulse") == 1 && st.req_rumble_pulse == 1);
    check("backlight 5", ctrl_apply_line(&st, "backlight 5") == 1 && st.req_backlight == 5);
    check("screen toggle", ctrl_apply_line(&st, "screen toggle") == 1 && st.req_screen == 2);
    check("screen off", ctrl_apply_line(&st, "screen 0") == 1 && st.req_screen == 0);
    check("telemetry 1 y 0", ctrl_apply_line(&st, "telemetry 1") == 1 && st.telemetry == 1
          && ctrl_apply_line(&st, "telemetry 0") == 1 && st.telemetry == 0);
    check("touch-rect valido", ctrl_apply_line(&st, "touch-rect 0.1 0.0 0.9 1.0") == 1
          && fabsf(st.touch_rect[0] - 0.1f) < 1e-4f && fabsf(st.touch_rect[2] - 0.9f) < 1e-4f);
    check("touch-rect invalido rechazado", ctrl_apply_line(&st, "touch-rect 0.9 0.0 0.1 1.0") == 0
          && ctrl_apply_line(&st, "touch-rect -0.1 0.0 1.0 1.0") == 0);
    check("comando desconocido devuelve 0", ctrl_apply_line(&st, "foo bar") == 0);

    /* prueba de socket AF_UNIX datagrama con lote multilinea */
    char sock_path[96];
    snprintf(sock_path, sizeof sock_path, "/tmp/wup-test-ctrl-%d.sock", (int)getpid());
    int srv = ctrl_open(sock_path);
    check("ctrl_open crea socket Unix", srv >= 0);
    if (srv >= 0) {
        int cli = socket(AF_UNIX, SOCK_DGRAM, 0);
        struct sockaddr_un dst;
        memset(&dst, 0, sizeof dst);
        dst.sun_family = AF_UNIX;
        snprintf(dst.sun_path, sizeof dst.sun_path, "%s", sock_path);
        const char *msg = "backlight 6\ntelemetry 1\nrumble-strength 80\n";
        ssize_t sent = sendto(cli, msg, strlen(msg), 0, (struct sockaddr *)&dst, sizeof dst);
        close(cli);
        check("envio datagrama multilinea", sent == (ssize_t)strlen(msg));
        int applied = ctrl_poll(srv, &st);
        check("ctrl_poll aplica los 3 comandos del lote", applied == 3
              && st.req_backlight == 6 && st.telemetry == 1 && st.rumble_strength == 80);
        ctrl_close(srv, sock_path);
    }

    printf(fails ? "\n%d FALLOS\n" : "\ntodo correcto\n", fails);
    return fails != 0;
}
