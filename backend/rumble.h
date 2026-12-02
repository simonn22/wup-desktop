/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 simonn22
 */
/*
 * rumble.h: gestion de efectos FF_RUMBLE y modulacion PWM por software (sigma-delta).
 *
 * El motor del GamePad de Wii U solo admite encendido/apagado (1 bit). En lugar de encenderlo
 * siempre al 100% ante cualquier magnitud distinta de cero, combinamos strong/weak en una
 * intensidad 0..1, la escalamos por la ganancia configurada (--rumble-strength) y modulamos
 * el encendido con un sigma-delta en pasos de ~17 ms (cadencia de red ~60 Hz del GamePad).
 *
 * Sin dependencias de uinput ni libwupstream para poder probarla sola (tests/test_rumble.c).
 * GPL-3.0-or-later
 */
#pragma once
#include <errno.h>
#include <limits.h>
#include <string.h>

#define RUMBLE_MAX_FF    16
#define RUMBLE_STEP_MS   17      /* ~1 frame del GamePad (59,94 Hz) */
#define RUMBLE_MIN_MAG   0.02f   /* por debajo de esto se considera reposo */
#define RUMBLE_MIN_DUTY  0.15f   /* suelo minimo para que un efecto suave mueva el motor ERM */

typedef struct {
    int valid, playing;
    unsigned strong, weak, length_ms, delay_ms;
    long long starts, ends;
} rumble_ff_t;

typedef struct {
    rumble_ff_t ff[RUMBLE_MAX_FF];
    float gain;                  /* 0.0 .. 1.0 */
    float acc;                   /* acumulador sigma-delta */
    long long next_ms;           /* siguiente paso de modulacion */
    int active;                  /* 1 si el motor estaba en ciclo activo */
    int out;                     /* salida actual 0 / 1 */
} rumble_t;

static inline void rumble_init(rumble_t *r, int strength_pct)
{
    memset(r, 0, sizeof *r);
    if (strength_pct < 0) strength_pct = 0;
    if (strength_pct > 100) strength_pct = 100;
    r->gain = (float)strength_pct / 100.0f;
}

static inline void rumble_set_strength(rumble_t *r, int strength_pct)
{
    if (strength_pct < 0) strength_pct = 0;
    if (strength_pct > 100) strength_pct = 100;
    r->gain = (float)strength_pct / 100.0f;
    if (r->gain <= 0.0f) {
        r->active = 0;
        r->acc = 0.0f;
        r->out = 0;
    }
}

static inline int rumble_upload(rumble_t *r, int id, unsigned strong, unsigned weak,
                                unsigned length_ms, unsigned delay_ms)
{
    if (id < 0 || id >= RUMBLE_MAX_FF) return -EINVAL;
    r->ff[id].valid = 1;
    r->ff[id].strong = strong;
    r->ff[id].weak = weak;
    r->ff[id].length_ms = length_ms;
    r->ff[id].delay_ms = delay_ms;
    return 0;
}

static inline int rumble_erase(rumble_t *r, int id)
{
    if (id < 0 || id >= RUMBLE_MAX_FF) return -EINVAL;
    memset(&r->ff[id], 0, sizeof r->ff[id]);
    return 0;
}

static inline void rumble_play(rumble_t *r, int id, int value, long long now_ms)
{
    if (id < 0 || id >= RUMBLE_MAX_FF) return;
    rumble_ff_t *e = &r->ff[id];
    e->playing = e->valid && value > 0;
    if (e->playing) {
        e->starts = now_ms + e->delay_ms;
        e->ends = e->length_ms == 0
            ? LLONG_MAX
            : e->starts + (long long)e->length_ms * (value < 1 ? 1 : value);
    }
}

static inline float rumble_intensity(rumble_t *r, long long now_ms)
{
    float best = 0.0f;
    for (int i = 0; i < RUMBLE_MAX_FF; i++) {
        rumble_ff_t *e = &r->ff[i];
        if (e->playing && now_ms >= e->ends) e->playing = 0;
        if (!e->playing || now_ms < e->starts) continue;
        float s = (float)e->strong / 65535.0f;
        float w = (float)e->weak / 65535.0f * 0.7f;
        float m = s > w ? s : w;
        if (m > best) best = m;
    }
    if (best > 1.0f) best = 1.0f;
    return best;
}

static inline int rumble_step(rumble_t *r, long long now_ms)
{
    float mag = rumble_intensity(r, now_ms);
    if (r->gain <= 0.0f || mag < RUMBLE_MIN_MAG) {
        r->active = 0;
        r->acc = 0.0f;
        r->out = 0;
        return 0;
    }
    float duty = mag * r->gain;
    if (duty >= 0.995f) duty = 1.0f;
    else if (duty < RUMBLE_MIN_DUTY) duty = RUMBLE_MIN_DUTY;

    if (!r->active) {
        r->active = 1;
        r->acc = 1.0f;          /* arranque inmediato en el primer pulso */
        r->next_ms = now_ms;
    }
    if (now_ms >= r->next_ms) {
        if (now_ms - r->next_ms > RUMBLE_STEP_MS * 4)
            r->next_ms = now_ms;
        r->next_ms += RUMBLE_STEP_MS;
        if (r->acc >= 1.0f) {
            r->out = 1;
            r->acc -= 1.0f;
        } else {
            r->out = 0;
        }
        r->acc += duty;
    }
    return r->out;
}
