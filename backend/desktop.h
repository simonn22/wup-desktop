/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 simonn22
 */
/*
 * desktop.h: controles de escritorio con el GamePad (--desktop-controls).
 *
 * Una tecla del pad hace de MODIFICADOR (por defecto TV, que ningun juego usa; o HOME con
 * --desktop-key home). Mientras esta pulsada, el resto de botones NO llegan al mando virtual y
 * disparan acciones de escritorio:
 *
 *   modificador solo (pulsar y soltar)   lanzador de aplicaciones (tecla Meta)
 *   modificador + PLUS / MINUS           volumen +/- (se repite si se mantiene)
 *   modificador + X                      silenciar
 *   modificador + A                      reproducir / pausa
 *   modificador + IZQUIERDA / DERECHA    pista anterior / siguiente
 *   modificador + R3                     captura de pantalla (Impr Pant)
 *   modificador + ARRIBA / ABAJO         brillo de la pantalla del GamePad (si esta apagada, la enciende)
 *   modificador + ZL                     apagar / encender la pantalla del GamePad
 *   modificador + L3                     activar / desactivar modo raton (stick izq: cursor, der: rueda, A/ZR: izq, B/ZL: der)
 *
 * La logica no sabe nada de uinput ni de la libreria: las acciones salen por dos funciones que se
 * le dan al crearla, asi se puede probar sola (tests/test_desktop.c).
 * GPL-3.0-or-later
 */
#pragma once
#include <linux/input-event-codes.h>
#include <stdint.h>
#include "wupstream.h"

#define DESK_TAP_MAX_S   0.6    /* mas largo que esto, soltar el modificador no abre el lanzador */
#define DESK_REPEAT_AT_S 0.4    /* cuanto hay que mantener antes de repetir */
#define DESK_REPEAT_S    0.1

typedef struct {
    uint32_t mod;               /* WUPSTREAM_TV o WUPSTREAM_HOME */
    void (*key)(void *ctx, int linux_key);
    void (*backlight)(void *ctx, int delta);   /* delta +1/-1: brillo; 0: apagar/encender */
    void (*mouse)(void *ctx, int enabled);     /* 1 = modo raton activo, 0 = desactivado */
    void *ctx;
    int down, used, mouse_on;
    double t_down;
    uint32_t prev, swallow, rep;
    double rep_at;
} desk_t;

typedef struct { uint32_t btn; int key; int backlight; int repeat; int toggle; int mouse_toggle; } desk_chord_t;

static const desk_chord_t desk_chords[] = {
    { WUPSTREAM_PLUS,  KEY_VOLUMEUP,       0,  1, 0, 0 },
    { WUPSTREAM_MINUS, KEY_VOLUMEDOWN,     0,  1, 0, 0 },
    { WUPSTREAM_X,     KEY_MUTE,           0,  0, 0, 0 },
    { WUPSTREAM_A,     KEY_PLAYPAUSE,      0,  0, 0, 0 },
    { WUPSTREAM_LEFT,  KEY_PREVIOUSSONG,   0,  0, 0, 0 },
    { WUPSTREAM_RIGHT, KEY_NEXTSONG,       0,  0, 0, 0 },
    { WUPSTREAM_R3,    KEY_SYSRQ,          0,  0, 0, 0 },
    { WUPSTREAM_UP,    0,                  +1, 0, 0, 0 },
    { WUPSTREAM_DOWN,  0,                  -1, 0, 0, 0 },
    { WUPSTREAM_ZL,    0,                  0,  0, 1, 0 },
    { WUPSTREAM_L3,    0,                  0,  0, 0, 1 },
};
#define DESK_NCHORDS (sizeof desk_chords / sizeof desk_chords[0])

static void desk_init(desk_t *d, uint32_t mod, void (*key)(void *, int), void (*bl)(void *, int), void *ctx)
{
    *d = (desk_t){ .mod = mod, .key = key, .backlight = bl, .ctx = ctx };
}

static inline void desk_set_mouse_cb(desk_t *d, void (*mouse)(void *, int))
{
    d->mouse = mouse;
}

static void desk_fire(desk_t *d, const desk_chord_t *c)
{
    if (c->key && d->key) d->key(d->ctx, c->key);
    if ((c->backlight || c->toggle) && d->backlight) d->backlight(d->ctx, c->backlight);
    if (c->mouse_toggle) {
        d->mouse_on = !d->mouse_on;
        if (d->mouse) d->mouse(d->ctx, d->mouse_on);
    }
}

/* Llamar una vez por vuelta con los botones crudos (WUPSTREAM_*) y la hora en segundos.
 * Devuelve los botones que NO deben llegar al mando virtual. */
static uint32_t desk_update(desk_t *d, uint32_t buttons, double now)
{
    int mod_now = (buttons & d->mod) != 0;
    uint32_t btn = buttons & ~d->mod;

    if (mod_now && !d->down) {
        d->down = 1; d->used = 0; d->t_down = now; d->rep = 0;
    }
    if (d->down) {
        uint32_t pressed = btn & ~d->prev;
        for (size_t i = 0; i < DESK_NCHORDS; i++) {
            const desk_chord_t *c = &desk_chords[i];
            if (!(pressed & c->btn)) continue;
            desk_fire(d, c);
            d->used = 1;
            if (c->repeat) { d->rep = c->btn; d->rep_at = now + DESK_REPEAT_AT_S; }
        }
        if (d->rep) {
            if (!(btn & d->rep)) d->rep = 0;
            else if (now >= d->rep_at) {
                for (size_t i = 0; i < DESK_NCHORDS; i++)
                    if (desk_chords[i].btn == d->rep) desk_fire(d, &desk_chords[i]);
                d->rep_at = now + DESK_REPEAT_S;
            }
        }
        if (!mod_now) {                                   /* se solto el modificador */
            if (!d->used && now - d->t_down < DESK_TAP_MAX_S && d->key) d->key(d->ctx, KEY_LEFTMETA);
            d->down = 0; d->rep = 0;
            d->swallow = btn;                             /* lo que siga pulsado no llega como "nuevo" al juego */
        }
    }
    d->swallow &= btn;
    d->prev = btn;
    return d->down ? ~0u : d->swallow;
}
