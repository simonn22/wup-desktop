/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 simonn22
 */
/* Prueba de la logica de vibracion PWM por software (rumble.h), sin uinput ni GamePad. */
#include <stdio.h>
#include "rumble.h"

static int fails;
static void check(const char *name, int ok)
{
    printf("%s %s\n", ok ? "OK   " : "FALLA", name);
    fails += !ok;
}

static int measure_duty(rumble_t *r, long long t0, int steps)
{
    int on = 0;
    for (int i = 0; i < steps; i++)
        on += rumble_step(r, t0 + (long long)i * RUMBLE_STEP_MS);
    return on;
}

int main(void)
{
    rumble_t r;

    rumble_init(&r, 100);
    check("en reposo devuelve 0", rumble_step(&r, 0) == 0);
    check("id fuera de rango devuelve -EINVAL", rumble_upload(&r, -1, 1000, 0, 100, 0) == -EINVAL
          && rumble_upload(&r, RUMBLE_MAX_FF, 1000, 0, 100, 0) == -EINVAL);

    /* efecto con retardo y duracion */
    rumble_upload(&r, 0, 65535, 0, 100, 50);
    rumble_play(&r, 0, 1, 1000);
    check("antes del retardo sigue apagado", rumble_step(&r, 1040) == 0);
    check("al empezar el efecto arranca inmediatamente", rumble_step(&r, 1050) == 1);
    check("al terminar la duracion se apaga", rumble_step(&r, 1150) == 0);

    /* efecto infinito (length=0) y parada explicita */
    rumble_init(&r, 100);
    rumble_upload(&r, 1, 65535, 0, 0, 0);
    rumble_play(&r, 1, 1, 0);
    int full = measure_duty(&r, 0, 60);
    check("100% fuerza con strong=65535 -> encendido continuo (60/60)", full == 60);
    rumble_play(&r, 1, 0, 2000);
    check("parada con value=0 apaga el motor", rumble_step(&r, 2000) == 0);

    /* modulacion PWM 50% */
    rumble_init(&r, 100);
    rumble_upload(&r, 0, 32768, 0, 0, 0);
    rumble_play(&r, 0, 1, 0);
    check("50% arranca en el primer pulso", rumble_step(&r, 0) == 1);
    int half = 1 + measure_duty(&r, RUMBLE_STEP_MS, 99);
    check("strong=32768 -> ciclo ~50% (47..53 de 100)", half >= 47 && half <= 53);

    /* modulacion PWM 25% */
    rumble_init(&r, 100);
    rumble_upload(&r, 0, 16384, 0, 0, 0);
    rumble_play(&r, 0, 1, 0);
    int quarter = measure_duty(&r, 0, 100);
    check("strong=16384 -> ciclo ~25% (22..28 de 100)", quarter >= 22 && quarter <= 28);

    /* motor debil ponderado al 70% */
    rumble_init(&r, 100);
    rumble_upload(&r, 0, 0, 65535, 0, 0);
    rumble_play(&r, 0, 1, 0);
    int weak = measure_duty(&r, 0, 100);
    check("weak=65535 -> ciclo ~70% (67..73 de 100)", weak >= 67 && weak <= 73);

    /* ganancia global al 50% */
    rumble_init(&r, 50);
    rumble_upload(&r, 0, 65535, 0, 0, 0);
    rumble_play(&r, 0, 1, 0);
    int scaled = measure_duty(&r, 0, 100);
    check("strength=50 con strong=65535 -> ciclo ~50% (47..53 de 100)", scaled >= 47 && scaled <= 53);

    /* fuerza 0 desactiva vibracion */
    rumble_set_strength(&r, 0);
    check("strength=0 apaga cualquier vibracion", measure_duty(&r, 5000, 20) == 0);

    /* efecto muy suave respeta el suelo minimo (15%) */
    rumble_init(&r, 100);
    rumble_upload(&r, 0, 2000, 0, 0, 0);
    rumble_play(&r, 0, 1, 0);
    int subtle = measure_duty(&r, 0, 100);
    check("efecto suave respeta suelo minimo (~15%, 13..18 de 100)", subtle >= 13 && subtle <= 18);

    /* varios efectos simultaneos toman el mayor */
    rumble_init(&r, 100);
    rumble_upload(&r, 0, 16384, 0, 0, 0);
    rumble_upload(&r, 1, 65535, 0, 0, 0);
    rumble_play(&r, 0, 1, 0);
    rumble_play(&r, 1, 1, 0);
    check("efectos simultaneos toman la mayor intensidad", measure_duty(&r, 0, 40) == 40);
    rumble_erase(&r, 1);
    int after_erase = measure_duty(&r, 2000, 100);
    check("al borrar el efecto fuerte vuelve al debil (~25%)", after_erase >= 22 && after_erase <= 28);

    printf(fails ? "\n%d FALLOS\n" : "\ntodo correcto\n", fails);
    return fails != 0;
}
