/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 simonn22
 */
/*
 * audiopipe.h: audio PCM crudo (S16LE, estereo, 48 kHz) que llega por un descriptor de
 * fichero (--audio-fd) y sale al ritmo del video del GamePad.
 *
 * Por que hace falta algo mas que "leer y enviar":
 *   - el GamePad refresca a 59,94 Hz y libwupstream_frame() marca ese compas; el audio del PC
 *     viene de OTRO reloj (la tarjeta de sonido), asi que ambos derivan lentamente;
 *   - por cada frame de video hay que mandar 800,8 muestras estereo (48000 / 59,94), es decir
 *     800 u 801 segun el frame (acumulador en quintos);
 *   - un hilo lector rellena un anillo; el hilo principal saca justo lo que toca por frame.
 *
 * Politica (para que los fallos suenen a un pequeno hueco y no a ruido continuo):
 *   - arranque / tras un vaciado: se manda silencio hasta tener PREBUF muestras acumuladas;
 *   - si el anillo no llega (underrun): se completa con silencio y se vuelve a acumular;
 *   - si el anillo crece demasiado (el PC va mas rapido que el pad): se descarta lo mas
 *     viejo hasta dejar PREBUF, para que la latencia no crezca sin limite.
 *
 * Todo funciona en "frames" estereo (4 bytes). GPL-3.0-or-later.
 */
#pragma once
#include <pthread.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>

#define AUDIO_RING   16384      /* ~341 ms */
#define AUDIO_PREBUF 1920       /* ~40 ms de colchon */
#define AUDIO_HIGH   4800       /* ~100 ms: por encima se recorta */

typedef struct {
    int fd;
    pthread_t th;
    pthread_mutex_t mu;
    int16_t buf[AUDIO_RING * 2];
    size_t rd, count;           /* posicion de lectura y frames almacenados */
    int primed;
    volatile int eof;
    unsigned acc;               /* acumulador de 800,8 muestras por frame (en quintos) */
    unsigned long underruns, dropped, sent;
} audio_t;

static void audio_push(audio_t *a, const int16_t *s, size_t frames)
{
    pthread_mutex_lock(&a->mu);
    if (frames > AUDIO_RING) { s += (frames - AUDIO_RING) * 2; a->dropped += frames - AUDIO_RING; frames = AUDIO_RING; }
    if (a->count + frames > AUDIO_RING) {           /* lleno: tira lo mas viejo */
        size_t over = a->count + frames - AUDIO_RING;
        a->rd = (a->rd + over) % AUDIO_RING;
        a->count -= over;
        a->dropped += over;
    }
    size_t w = (a->rd + a->count) % AUDIO_RING;
    for (size_t i = 0; i < frames; i++) {
        a->buf[w * 2] = s[i * 2];
        a->buf[w * 2 + 1] = s[i * 2 + 1];
        if (++w == AUDIO_RING) w = 0;
    }
    a->count += frames;
    pthread_mutex_unlock(&a->mu);
}

static void *audio_reader(void *arg)
{
    audio_t *a = arg;
    uint8_t raw[4096 + 4];
    size_t have = 0;                                /* bytes sueltos de un frame incompleto */
    for (;;) {
        ssize_t r = read(a->fd, raw + have, 4096);
        if (r <= 0) break;
        have += (size_t)r;
        size_t frames = have / 4;
        if (frames) {
            int16_t tmp[1025 * 2];
            memcpy(tmp, raw, frames * 4);           /* alineado: raw es uint8_t */
            audio_push(a, tmp, frames);
            have -= frames * 4;
            memmove(raw, raw + frames * 4, have);
        }
    }
    a->eof = 1;
    return NULL;
}

static int audio_start(audio_t *a, int fd)
{
    memset(a, 0, sizeof *a);
    a->fd = fd;
    pthread_mutex_init(&a->mu, NULL);
    return pthread_create(&a->th, NULL, audio_reader, a);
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
    if (a->primed && a->count > AUDIO_HIGH) {       /* demasiada latencia: recorta */
        size_t cut = a->count - AUDIO_PREBUF;
        a->rd = (a->rd + cut) % AUDIO_RING;
        a->count -= cut;
        a->dropped += cut;
    }
    if (!a->primed && a->count >= AUDIO_PREBUF) a->primed = 1;
    if (a->primed && a->count < (size_t)n) {        /* underrun: vuelve a acumular */
        a->primed = 0;
        a->underruns++;
    }
    if (a->primed) {
        for (int i = 0; i < n; i++) {
            dst[i * 2] = a->buf[a->rd * 2];
            dst[i * 2 + 1] = a->buf[a->rd * 2 + 1];
            if (++a->rd == AUDIO_RING) a->rd = 0;
        }
        a->count -= (size_t)n;
        a->sent += (unsigned long)n;
    } else {
        memset(dst, 0, (size_t)n * 4);
    }
    pthread_mutex_unlock(&a->mu);
}
