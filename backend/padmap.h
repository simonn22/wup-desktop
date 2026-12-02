/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 simonn22
 */
/*
 * padmap.h: traduce wupstream_input_t (libwupstream/wupstream.h) -> pad_state_t.
 *
 * Datos tomados de la cabecera real:
 *   sticks   lx,ly,rx,ry: 0 en reposo, unos +-1100 a tope, derecha y arriba positivos
 *   tactil   touched, tx 0..853, ty 0..479
 *   accel    crudo, unos 8200 por g (plano sobre la mesa: z cerca de -8200)
 *   gyro     crudo, SIN unidades documentadas -> GYRO_TO_DPS se calibra con --debug-input
 */
#ifndef PADMAP_H
#define PADMAP_H

#include <math.h>
#include <string.h>
#include "wupstream.h"
#include "inputs.h"

#define STICK_FULL_SCALE 1100.0f   /* medido por el autor de la libreria */
#define TOUCH_MAX_X 853.0f
#define TOUCH_MAX_Y 479.0f
#define ACCEL_TO_G  (1.0f / 8200.0f)

/* Giroscopio: estimado con una vuelta completa de 360 grados medida con --debug-input:
 * unas 132 unidades por grado/segundo, casi exactamente 131 (la sensibilidad de un
 * MPU-6050 a +-250 dps). Afinar con --gyro-test si hace falta. */
#ifndef GYRO_TO_DPS
#define GYRO_TO_DPS (1.0f / 131.0f)
#endif

static inline void apply_deadzone(float *x, float *y, float dz)
{
    if (dz <= 0.0f) return;
    float mag2 = (*x) * (*x) + (*y) * (*y);
    if (mag2 <= dz * dz) {
        *x = 0.0f;
        *y = 0.0f;
        return;
    }
    float mag = sqrtf(mag2);
    float scaled = (mag - dz) / (1.0f - dz);
    if (scaled > 1.0f) scaled = 1.0f;
    float k = scaled / mag;
    *x *= k;
    *y *= k;
}

/* gyro_bias: lectura cruda del giroscopio en reposo (en reposo marca ~(-200,10,30)) */
static inline void pad_from_lib(const wupstream_input_t *in, pad_state_t *s,
                                const float gyro_bias[3], float gyro_dps_per_unit,
                                float stick_deadzone)
{
    memset(s, 0, sizeof *s);

#define B(lib, mine) do { if (in->buttons & (lib)) s->btn |= (mine); } while (0)
    B(WUPSTREAM_A, PB_A);       B(WUPSTREAM_B, PB_B);
    B(WUPSTREAM_X, PB_X);       B(WUPSTREAM_Y, PB_Y);
    B(WUPSTREAM_L, PB_L);       B(WUPSTREAM_R, PB_R);
    B(WUPSTREAM_ZL, PB_ZL);     B(WUPSTREAM_ZR, PB_ZR);
    B(WUPSTREAM_PLUS, PB_PLUS); B(WUPSTREAM_MINUS, PB_MINUS);
    B(WUPSTREAM_HOME, PB_HOME);
    B(WUPSTREAM_L3, PB_L3);     B(WUPSTREAM_R3, PB_R3);
    B(WUPSTREAM_UP, PB_UP);     B(WUPSTREAM_DOWN, PB_DOWN);
    B(WUPSTREAM_LEFT, PB_LEFT); B(WUPSTREAM_RIGHT, PB_RIGHT);
#undef B

    /* arriba ya es positivo en la libreria, igual que en pad_state_t */
    s->lx = in->lx / STICK_FULL_SCALE;
    s->ly = in->ly / STICK_FULL_SCALE;
    s->rx = in->rx / STICK_FULL_SCALE;
    s->ry = in->ry / STICK_FULL_SCALE;

    apply_deadzone(&s->lx, &s->ly, stick_deadzone);
    apply_deadzone(&s->rx, &s->ry, stick_deadzone);

    s->touching = in->touched ? 1 : 0;
    s->tx = in->tx / TOUCH_MAX_X;
    s->ty = in->ty / TOUCH_MAX_Y;

    for (int i = 0; i < 3; i++) {
        s->gyro[i]  = (in->gyro[i] - gyro_bias[i]) * gyro_dps_per_unit;
        s->accel[i] = in->accel[i] * ACCEL_TO_G;
    }
    s->battery  = in->battery;
    s->charging = in->charging ? 1 : 0;
    s->plugged  = in->plugged ? 1 : 0;
}

/* Remapea coordenadas tactiles desde el area util del video (sin bandas negras de letterbox/pillarbox)
 * al rango completo 0..1 del escritorio. Los toques sobre las bandas negras se descartan. */
static inline void pad_apply_touch_rect(pad_state_t *s, const float rect[4])
{
    if (!s->touching) return;
    float x0 = rect[0], y0 = rect[1], x1 = rect[2], y1 = rect[3];
    if (x0 <= 0.0f && y0 <= 0.0f && x1 >= 1.0f && y1 >= 1.0f) return;
    float w = x1 - x0, h = y1 - y0;
    if (w <= 0.01f || h <= 0.01f) return;
    float nx = (s->tx - x0) / w;
    float ny = (s->ty - y0) / h;
    if (nx < -0.02f || nx > 1.02f || ny < -0.02f || ny > 1.02f) {
        s->touching = 0;
        return;
    }
    if (nx < 0.0f) nx = 0.0f;
    if (nx > 1.0f) nx = 1.0f;
    if (ny < 0.0f) ny = 0.0f;
    if (ny > 1.0f) ny = 1.0f;
    s->tx = nx;
    s->ty = ny;
}

#endif