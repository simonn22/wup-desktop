/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 simonn22
 */
/*
 * audiopipe.h: audio PCM crudo (S16LE, estereo, 48 kHz) que llega por un descriptor de
 * fichero (--audio-fd) y sale al ritmo del video del GamePad.
 *
 * Por que hace falta algo mas que "leer y enviar":
 *   - el GamePad refresca a 59,94 Hz y el audio del PC viene de OTRO reloj (la tarjeta de
 *     sonido), asi que ambos derivan lentamente;
 *   - por cada frame de video hay que mandar 800,8 muestras estereo (48000 / 59,94), es decir
 *     800 u 801 segun el frame (acumulador en quintos);
 *   - un hilo lector rellena un anillo; el hilo principal saca justo lo que toca por frame.
 *
 * Compensacion de deriva y baja latencia:
 *   - objetivo de llenado AUDIO_TARGET (~25 ms): latencia reducida respecto al colchon clasico;
 *   - si el nivel se aleja del objetivo (relojes desacompasados), un remuestreo lineal suave
 *     ajusta la velocidad en +-0,5% max. (inaudible), evitando recortes bruscos y vaciados;
 *   - sin deriva (dentro de +-1 ms del objetivo), copia bit-exacta con memcpy;
 *   - solo en picos extremos (> AUDIO_HIGH, p. ej. suspension del proceso) se recorta.
 *
 * Todo funciona en "frames" estereo (4 bytes). GPL-3.0-or-later.
 */
#pragma once
#include <pthread.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>

#define AUDIO_RING      16384   /* ~341 ms (potencia de 2) */
#define AUDIO_MASK      (AUDIO_RING - 1)
#define AUDIO_PREBUF    1680    /* ~35 ms de colchon inicial (>2 frames de 801 para absorber rafagas) */
#define AUDIO_TARGET    1680    /* ~35 ms de nivel objetivo constante de baja latencia */
#define AUDIO_HIGH      4800    /* ~100 ms: tope de emergencia */
#define AUDIO_DEADBAND  320.0   /* +-6,6 ms sin tocar la velocidad (absorbe rafagas de 10 ms) */
#define AUDIO_DRIFT_MAX 0.005   /* +-0,5% (5000 ppm) maximo de compensacion */

_Static_assert((AUDIO_RING & (AUDIO_RING - 1)) == 0, "AUDIO_RING must be power of two");

typedef struct {
    int fd;
    pthread_t th;
    pthread_mutex_t mu;
    int16_t buf[AUDIO_RING * 2];
    size_t rd, count;           /* posicion de lectura y frames almacenados */
    int primed;
    int eof;
    unsigned acc;               /* acumulador de 800,8 muestras por frame (en quintos) */
    double frac;                /* fase fraccional [0..1) del remuestreador */
    double rate;                /* paso de entrada por muestra de salida (~1.0) */
    double err_smooth;          /* error de nivel suavizado exponencialmente */
    double err_int;             /* termino integral del controlador PI de deriva */
    unsigned long underruns, dropped, sent;
} audio_t;

static void audio_push(audio_t *a, const int16_t *s, size_t frames)
{
    pthread_mutex_lock(&a->mu);
    if (frames > AUDIO_RING) { s += (frames - AUDIO_RING) * 2; a->dropped += frames - AUDIO_RING; frames = AUDIO_RING; }
    if (a->count + frames > AUDIO_RING) {           /* lleno: tira lo mas viejo */
        size_t over = a->count + frames - AUDIO_RING;
        a->rd = (a->rd + over) & AUDIO_MASK;
        a->count -= over;
        a->dropped += over;
    }
    size_t w = (a->rd + a->count) & AUDIO_MASK;
    size_t first = AUDIO_RING - w;
    if (first > frames) first = frames;
    memcpy(&a->buf[w * 2], s, first * 4);
    if (frames > first)
        memcpy(a->buf, s + first * 2, (frames - first) * 4);
    a->count += frames;
    pthread_mutex_unlock(&a->mu);
}

static void *audio_reader(void *arg)
{
    audio_t *a = arg;
    union {
        int16_t s16[1025 * 2];
        uint8_t u8[4096 + 4];
    } raw;
    size_t have = 0;                                /* bytes sueltos de un frame incompleto */
    for (;;) {
        ssize_t r = read(a->fd, raw.u8 + have, 4096);
        if (r <= 0) break;
        have += (size_t)r;
        size_t frames = have >> 2;
        if (frames) {
            audio_push(a, raw.s16, frames);
            size_t used = frames << 2;
            have -= used;
            if (have) memmove(raw.u8, raw.u8 + used, have);
        }
    }
    pthread_mutex_lock(&a->mu);
    a->eof = 1;
    pthread_mutex_unlock(&a->mu);
    return NULL;
}

static int audio_start(audio_t *a, int fd)
{
    memset(a, 0, sizeof *a);
    a->fd = fd;
    a->rate = 1.0;
    pthread_mutex_init(&a->mu, NULL);
    int rc = pthread_create(&a->th, NULL, audio_reader, a);
    if (rc == 0) pthread_detach(a->th);
    return rc;
}

static inline void audio_stats(audio_t *a, unsigned long *sent, unsigned long *dropped,
                               unsigned long *underruns, int *eof)
{
    pthread_mutex_lock(&a->mu);
    if (sent) *sent = a->sent;
    if (dropped) *dropped = a->dropped;
    if (underruns) *underruns = a->underruns;
    if (eof) *eof = a->eof;
    pthread_mutex_unlock(&a->mu);
}

/* Cuantas muestras estereo toca mandar con el siguiente frame de video (800 u 801). */
static int audio_next_count(audio_t *a)
{
    a->acc += 4004;                                 /* 800,8 = 4004 / 5 */
    int n = (int)(a->acc / 5);
    a->acc %= 5;
    return n;
}

/* Rellena dst con exactamente n frames estereo (silencio si no hay datos). */
static void audio_take(audio_t *a, int16_t *dst, int n)
{
    pthread_mutex_lock(&a->mu);
    if (a->primed && a->count > AUDIO_HIGH) {       /* tope de emergencia: recorta al objetivo */
        size_t cut = a->count - AUDIO_TARGET;
        a->rd = (a->rd + cut) & AUDIO_MASK;
        a->count -= cut;
        a->dropped += cut;
        a->frac = 0.0;
        a->rate = 1.0;
        a->err_smooth = 0.0;
        a->err_int = 0.0;
    }
    if (!a->primed && a->count >= AUDIO_PREBUF) {
        a->primed = 1;
        a->frac = 0.0;
        a->rate = 1.0;
        a->err_smooth = 0.0;
        a->err_int = 0.0;
    }
    if (!a->primed) {
        memset(dst, 0, (size_t)n * 4);
        pthread_mutex_unlock(&a->mu);
        return;
    }

    double err = (double)a->count - (double)AUDIO_TARGET;
    a->err_smooth = a->err_smooth * 0.90 + err * 0.10;
    if (a->err_int > -1e-5 && a->err_int < 1e-5 &&
        a->err_smooth > -AUDIO_DEADBAND && a->err_smooth < AUDIO_DEADBAND) {
        a->err_int = 0.0;
        a->rate = 1.0;
        if (a->frac < 0.01 || a->frac > 0.99) a->frac = 0.0;
    } else {
        a->err_int += a->err_smooth * 0.0000006;
        if (a->err_int > AUDIO_DRIFT_MAX) a->err_int = AUDIO_DRIFT_MAX;
        if (a->err_int < -AUDIO_DRIFT_MAX) a->err_int = -AUDIO_DRIFT_MAX;
        double adj = a->err_smooth * 0.000012 + a->err_int;
        if (adj > AUDIO_DRIFT_MAX) adj = AUDIO_DRIFT_MAX;
        if (adj < -AUDIO_DRIFT_MAX) adj = -AUDIO_DRIFT_MAX;
        a->rate = 1.0 + adj;
    }

    if (a->rate == 1.0 && a->frac == 0.0) {         /* sin deriva: copia directa bit-exacta */
        if (a->count < (size_t)n) {
            a->primed = 0;
            a->underruns++;
            memset(dst, 0, (size_t)n * 4);
        } else {
            size_t need = (size_t)n;
            size_t first = AUDIO_RING - a->rd;
            if (first > need) first = need;
            memcpy(dst, &a->buf[a->rd * 2], first * 4);
            if (need > first)
                memcpy(dst + first * 2, a->buf, (need - first) * 4);
            a->rd = (a->rd + need) & AUDIO_MASK;
            a->count -= need;
            a->sent += (unsigned long)n;
        }
        pthread_mutex_unlock(&a->mu);
        return;
    }

    /* Compensacion suave mediante interpolacion lineal */
    for (int i = 0; i < n; i++) {
        if (a->count == 0) {
            memset(dst + i * 2, 0, (size_t)(n - i) * 4);
            a->primed = 0;
            a->frac = 0.0;
            a->rate = 1.0;
            a->err_smooth = 0.0;
            a->err_int = 0.0;
            a->underruns++;
            pthread_mutex_unlock(&a->mu);
            return;
        }
        size_t r0 = a->rd;
        size_t r1 = (a->rd + 1) & AUDIO_MASK;
        double f = a->frac;
        double inv = 1.0 - f;
        for (int ch = 0; ch < 2; ch++) {
            double s0 = (double)a->buf[r0 * 2 + ch];
            double s1 = (a->count > 1) ? (double)a->buf[r1 * 2 + ch] : s0;
            double mix = s0 * inv + s1 * f;
            long v = (long)(mix + (mix >= 0.0 ? 0.5 : -0.5));
            if (v > 32767) v = 32767;
            if (v < -32768) v = -32768;
            dst[i * 2 + ch] = (int16_t)v;
        }
        a->frac += a->rate;
        size_t step = (size_t)a->frac;
        a->frac -= (double)step;
        if (step > a->count) step = a->count;
        a->rd = (a->rd + step) & AUDIO_MASK;
        a->count -= step;
    }
    a->sent += (unsigned long)n;
    pthread_mutex_unlock(&a->mu);
}
