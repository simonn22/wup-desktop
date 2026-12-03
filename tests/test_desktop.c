/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 simonn22
 */
/* Prueba de la logica de controles de escritorio, sin uinput ni GamePad.
 * Compilar: gcc -I../backend -I<dir de wupstream.h> -o test_desktop test_desktop.c */
#include <stdio.h>
#include <string.h>
#include "desktop.h"

static int keys[64], nk, bls[64], nb, mice[64], nm;
static void on_key(void *c, int k) { (void)c; keys[nk++] = k; }
static void on_bl(void *c, int d) { (void)c; bls[nb++] = d; }
static void on_mouse(void *c, int on) { (void)c; mice[nm++] = on; }
static int fails;
static void check(const char *n, int ok) { printf("%s %s\n", ok ? "OK   " : "FALLA", n); fails += !ok; }
static void reset(desk_t *d, uint32_t mod) { nk = nb = nm = 0; desk_init(d, mod, on_key, on_bl, NULL); desk_set_mouse_cb(d, on_mouse); }
#define TV WUPSTREAM_TV

int main(void)
{
    desk_t d;

    reset(&d, TV);
    uint32_t h = desk_update(&d, 0, 0.0);
    check("sin modificador no oculta nada", h == 0);
    desk_update(&d, WUPSTREAM_A, 0.1);
    check("sin modificador A no dispara nada", nk == 0);
    desk_update(&d, 0, 0.2);

    reset(&d, TV);
    desk_update(&d, TV, 1.0); desk_update(&d, 0, 1.2);
    check("pulsar y soltar el modificador -> Meta", nk == 1 && keys[0] == KEY_LEFTMETA);

    reset(&d, TV);
    desk_update(&d, TV, 1.0); desk_update(&d, TV, 1.8); desk_update(&d, 0, 1.9);
    check("mantenerlo mas de 0,6 s sin nada -> no abre el lanzador", nk == 0);

    reset(&d, TV);
    h = desk_update(&d, TV, 1.0);
    check("con el modificador pulsado se oculta todo al juego", h == ~0u);
    desk_update(&d, TV | WUPSTREAM_PLUS, 1.1);
    check("modificador + PLUS -> volumen +", nk == 1 && keys[0] == KEY_VOLUMEUP);
    desk_update(&d, TV, 1.15); desk_update(&d, 0, 1.2);
    check("tras un acorde, soltar el modificador no abre el lanzador", nk == 1);

    reset(&d, TV);
    desk_update(&d, TV, 0.0); desk_update(&d, TV | WUPSTREAM_MINUS, 0.1);
    for (double t = 0.2; t < 0.95; t += 0.02) desk_update(&d, TV | WUPSTREAM_MINUS, t);
    int rep = nk;
    check("mantener MINUS repite (1 + ~5 repeticiones)", rep >= 5 && rep <= 8);
    desk_update(&d, TV, 1.0);
    int after = nk; desk_update(&d, TV, 1.3);
    check("al soltar MINUS deja de repetir", nk == after);

    reset(&d, TV);
    desk_update(&d, TV, 0.0);
    desk_update(&d, TV | WUPSTREAM_X, 0.1); desk_update(&d, TV, 0.15);
    desk_update(&d, TV | WUPSTREAM_A, 0.2); desk_update(&d, TV, 0.25);
    desk_update(&d, TV | WUPSTREAM_LEFT, 0.3); desk_update(&d, TV, 0.35);
    desk_update(&d, TV | WUPSTREAM_RIGHT, 0.4); desk_update(&d, TV, 0.45);
    desk_update(&d, TV | WUPSTREAM_R3, 0.5); desk_update(&d, TV, 0.55);
    check("X, A, izq, der, R3 -> mute, play, prev, next, Impr Pant",
          nk == 5 && keys[0] == KEY_MUTE && keys[1] == KEY_PLAYPAUSE && keys[2] == KEY_PREVIOUSSONG &&
          keys[3] == KEY_NEXTSONG && keys[4] == KEY_SYSRQ);
    desk_update(&d, TV | WUPSTREAM_UP, 0.6); desk_update(&d, TV, 0.65);
    desk_update(&d, TV | WUPSTREAM_DOWN, 0.7); desk_update(&d, TV, 0.75);
    check("ARRIBA / ABAJO -> brillo +1 / -1 (una vez por pulsacion)", nb == 2 && bls[0] == 1 && bls[1] == -1);

    reset(&d, TV);
    desk_update(&d, TV, 0.0); desk_update(&d, TV | WUPSTREAM_ZL, 0.1); desk_update(&d, TV, 0.15);
    check("modificador + ZL -> alternar pantalla (delta 0)", nb == 1 && bls[0] == 0 && nk == 0);

    reset(&d, TV);
    desk_update(&d, TV, 0.0); desk_update(&d, TV | WUPSTREAM_L3, 0.1); desk_update(&d, TV, 0.15); desk_update(&d, 0, 0.2);
    check("modificador + L3 -> activa modo raton sin abrir lanzador", nm == 1 && mice[0] == 1 && d.mouse_on == 1 && nk == 0);
    desk_update(&d, TV, 0.3); desk_update(&d, TV | WUPSTREAM_L3, 0.4); desk_update(&d, TV, 0.45); desk_update(&d, 0, 0.5);
    check("segundo modificador + L3 -> desactiva modo raton", nm == 2 && mice[1] == 0 && d.mouse_on == 0 && nk == 0);

    /* un boton ya pulsado antes del modificador no cuenta como acorde */
    reset(&d, TV);
    desk_update(&d, WUPSTREAM_PLUS, 0.0); desk_update(&d, TV | WUPSTREAM_PLUS, 0.1);
    check("boton mantenido de antes no dispara acorde", nk == 0);
    desk_update(&d, 0, 0.2);

    /* lo que sigue pulsado al soltar el modificador no llega como pulsacion nueva al juego */
    reset(&d, TV);
    desk_update(&d, TV, 0.0); desk_update(&d, TV | WUPSTREAM_X, 0.1);
    h = desk_update(&d, WUPSTREAM_X, 0.2);
    check("X sigue oculto tras soltar el modificador", (h & WUPSTREAM_X) && !(h & WUPSTREAM_A));
    h = desk_update(&d, 0, 0.3);
    check("y vuelve al juego cuando se suelta", h == 0);

    /* modo HOME */
    reset(&d, WUPSTREAM_HOME);
    h = desk_update(&d, WUPSTREAM_HOME, 0.0);
    check("modo home: HOME se oculta al juego", (h & WUPSTREAM_HOME) != 0);
    desk_update(&d, 0, 0.1);
    check("modo home: toque -> Meta", nk == 1 && keys[0] == KEY_LEFTMETA);

    printf(fails ? "\n%d FALLOS\n" : "\ntodo correcto\n", fails);
    return fails != 0;
}
