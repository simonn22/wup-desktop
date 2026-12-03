/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 simonn22
 */
#ifndef INPUTS_H
#define INPUTS_H
#include <stdint.h>

/* Botones del GamePad, ya independientes de libwupstream */
enum {
    PB_A = 1u << 0,  PB_B = 1u << 1,  PB_X = 1u << 2,  PB_Y = 1u << 3,
    PB_L = 1u << 4,  PB_R = 1u << 5,  PB_ZL = 1u << 6, PB_ZR = 1u << 7,
    PB_PLUS = 1u << 8, PB_MINUS = 1u << 9, PB_HOME = 1u << 10,
    PB_L3 = 1u << 11, PB_R3 = 1u << 12,
    PB_UP = 1u << 13, PB_DOWN = 1u << 14, PB_LEFT = 1u << 15, PB_RIGHT = 1u << 16
};

/* Estado normalizado:
 *  sticks: -1..1 con ARRIBA = +1 y DERECHA = +1
 *  touch:  tx, ty en 0..1 (0,0 = esquina superior izquierda)
 *  gyro:   grados/segundo (pitch, yaw, roll)
 *  accel:  g (x, y, z)                                                   */
typedef struct {
    uint32_t btn;
    float lx, ly, rx, ry;
    int touching;
    float tx, ty;
    float gyro[3];
    float accel[3];
    int battery;                 /* 0..100, o -1 si desconocido */
    int charging, plugged;       /* 0 / 1 */
} pad_state_t;

/* abxy_letters: 1 = A/B/X/Y siguen las letras impresas del GamePad;
 *               0 = siguen las posiciones de un mando Xbox (lo habitual en PC).
 * touch_info:   si no es NULL, ruta donde se escribe "eventN" del tactil.
 * enable_touch: 0 = no crear el tactil virtual (p. ej. en modo solo mando).
 * Devuelve 0 aunque falle algun dispositivo (se avisa por stderr).        */
int  inputs_init(int abxy_letters, const char *touch_info, int enable_touch);
void inputs_update(const pad_state_t *s);
void inputs_update_at(const pad_state_t *s, uint64_t now_us, int send_dsu);
/* 1 mientras el modulador PWM pida activar el motor del GamePad (atiende las peticiones del
 * kernel; llamarla en cada vuelta del bucle). 0 si no hay mando virtual o fuerza = 0. */
int  inputs_rumble(void);
int  inputs_rumble_at(long long now_ms);
void inputs_set_rumble_strength(int strength_pct);  /* 0..100 (por defecto 100) */
void inputs_set_abxy_letters(int abxy_letters);     /* 0 = Xbox, 1 = letras impresas */
void inputs_close(void);

/* Teclado y raton virtuales para los controles de escritorio (volumen, lanzador, modo raton...). */
int  inputs_enable_desktop(void);
void inputs_key_tap(int linux_key_code);     /* pulsa y suelta una tecla de <linux/input-event-codes.h> */
void inputs_mouse_update(const pad_state_t *s, double dt);
void inputs_mouse_release(void);

#endif
