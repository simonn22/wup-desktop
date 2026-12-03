/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 simonn22
 */
/*
 * desktop2pad: manda video al GamePad con libwupstream y publica lo que el GamePad
 * envia (botones, sticks, tactil, giroscopio) como mando virtual, pantalla tactil
 * virtual y servidor DSU.
 *
 * Video:
 *   (por defecto)        lee frames RGBA 854x480 por stdin
 *   --no-video           modo solo mando: no lee stdin y muestra una imagen fija
 *   --image FILE         imagen fija para --no-video: RGBA crudo 854x480 (si no, una por defecto)
 * Audio:
 *   --audio-fd N         lee PCM S16LE estereo a 48 kHz del descriptor N y lo manda al GamePad
 *                        (800,8 muestras por frame de video); sin esta opcion no se manda audio
 *   --debug-audio        cada 5 s imprime en stderr cuanto audio se envio / se recorto / faltó
 * Conexion:
 *   --no-reconnect       si se pierde el GamePad (o no aparece en 30 s), terminar; por defecto
 *                        se sigue buscando y se reconecta solo, conservando mando/tactil virtuales
 * Pantalla:
 *   --screen-off         apaga la luz de la pantalla del GamePad en modo solo mando (--no-video);
 *                        se enciende sola al cerrar el programa
 * Controles de escritorio (ver desktop.h):
 *   --desktop-controls   una tecla del pad hace de modificador: volumen, lanzador, multimedia...
 *   --desktop-key K      tv (por defecto) o home
 * Entradas:
 *   --no-input           solo video, sin dispositivos virtuales
 *   --no-touch           no crear la pantalla tactil virtual
 *   --abxy-letters       A/B/X/Y segun las letras impresas (por defecto: posiciones Xbox)
 *   --stick-deadzone D   zona muerta radial de los sticks de 0.0 a 0.9 (por defecto 0.08)
 *   --rumble-strength N  intensidad de vibracion PWM de 0 a 100% (por defecto 100; 0 = apagada)
 *   --touch-info RUTA    escribe ahi el "eventN" del tactil virtual
 * Giroscopio:
 *   --gyro-scale N       unidades crudas por grado/segundo (por defecto 131)
 *   --gyro-deadzone D    zona muerta en grados/segundo (por defecto 0.8)
 *   --axis-map XYZ       de que eje del pad sale cada giro (pitch, yaw, roll); por defecto "xyz"
 *   --accel-map XYZ      lo mismo para el acelerometro (ejes x, y, z); por defecto, el de --axis-map.
 *                        El acelerometro y el giroscopio del pad no tienen por que compartir orden de
 *                        ejes: si arreglas el giro con --axis-map y la gravedad sale torcida, usa esto
 *   --gyro-flip XYZ      invierte esos ejes (ya reasignados) del giroscopio, p. ej. "xz"
 *   --accel-flip XYZ     lo mismo para el acelerometro
 * Diagnostico:
 *   --telemetry          imprime en stdout una linea "T ..." por frame (la usa la GUI)
 *   --ctrl-sock RUTA     socket Unix datagrama para cambiar ajustes en vivo (ver ctrl.h)
 *   --rumble-test        al conectar, hace vibrar el GamePad 3 veces (prueba del motor)
 *   --debug-input        imprime los campos de entrada ~5 veces por segundo en stderr
 *   --gyro-test          imprime los grados girados (A pone a cero) para afinar la escala
 *
 * GPL-3.0-or-later (enlaza libwupstream, que incluye x264).
 */
#define _POSIX_C_SOURCE 200809L
#include <math.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <time.h>
#include <unistd.h>

#include "padmap.h"
#include "audiopipe.h"
#include "desktop.h"
#include "ctrl.h"

#define W 854
#define H 480
#define FRAME_BYTES ((size_t)W * H * 4)

static uint8_t *ready;
static int have_frame = 0;
static int video_quit = 0;
static atomic_int eof = 0;
static volatile sig_atomic_t stop = 0;
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t frame_cv = PTHREAD_COND_INITIALIZER;

static void on_signal(int sig) { (void)sig; stop = 1; }

typedef struct { wupstream *pad; int backlight; int off; int mouse_on; int mouse_pulse; } dctx_t;   /* level: ultimo brillo 1..6; off: apagada por nosotros */
static void desk_key(void *c, int k) { (void)c; inputs_key_tap(k); }
static void desk_mouse(void *c, int on)
{
    dctx_t *d = c;
    d->mouse_on = on;
    d->mouse_pulse = on ? 2 : 1;
    if (!on) inputs_mouse_release();
    fprintf(stderr, "Modo raton %s.\n",
            on ? "activado (stick izq: cursor, der: rueda, A/ZR: izq, B/ZL: der, X: medio, L/R: atras/adelante)"
               : "desactivado");
    printf("S mouse %d\n", on);
}
static void desk_bl(void *c, int delta)
{
    dctx_t *d = c;
    if (!d->pad) return;
    if (delta == 0 || d->off) {              /* alternar; o, con la pantalla apagada, cualquier brillo la enciende */
        d->off = (delta == 0) ? !d->off : 0;
        wupstream_backlight(d->pad, d->off ? 0 : d->backlight, 0);
        return;
    }
    int l = d->backlight + delta;
    if (l < 1) l = 1;
    if (l > 6) l = 6;
    if (l != d->backlight) { wupstream_backlight(d->pad, l, 0); d->backlight = l; }
}

static void parse_flip_signs(float sign[3], const char *axes)
{
    sign[0] = sign[1] = sign[2] = 1.0f;
    for (; axes && *axes; axes++)
        if (*axes >= 'x' && *axes <= 'z') sign[*axes - 'x'] = -sign[*axes - 'x'];
}
static inline void remap_and_flip(float v[3], const int map[3], const float sign[3])
{
    float t0 = v[0], t1 = v[1], t2 = v[2];
    const float t[3] = { t0, t1, t2 };
    v[0] = t[map[0]] * sign[0];
    v[1] = t[map[1]] * sign[1];
    v[2] = t[map[2]] * sign[2];
}
/* Decodifica el movimiento directamente del informe crudo de 128 bytes, con los
 * desplazamientos que usa el fork de Azahar para Barista: acelerometro en int16
 * (z en 15, x en 17, y en 19) y giroscopio en enteros de 24 bits con signo (21, 24, 27).
 * Solo se usa en --debug-input, para comprobar que coincide con in.accel / in.gyro. */
static int s24le(const uint8_t *p)
{
    int v = p[0] | (p[1] << 8) | (p[2] << 16);
    return (v & 0x800000) ? v - 0x1000000 : v;
}
static double now_s(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}
static void ts_add_ns(struct timespec *ts, long ns)
{
    ts->tv_nsec += ns;
    while (ts->tv_nsec >= 1000000000L) {
        ts->tv_nsec -= 1000000000L;
        ts->tv_sec++;
    }
}

/* ------------------------------------------------------- imagen fija */

static void rrect(uint8_t *img, int cx, int cy, int hw, int hh, int r, const uint8_t c[3])
{
    for (int y = cy - hh; y <= cy + hh; y++) {
        if (y < 0 || y >= H) continue;
        for (int x = cx - hw; x <= cx + hw; x++) {
            if (x < 0 || x >= W) continue;
            int dx = abs(x - cx) - (hw - r), dy = abs(y - cy) - (hh - r);
            if (dx < 0) dx = 0;
            if (dy < 0) dy = 0;
            if (dx * dx + dy * dy <= r * r) {
                uint8_t *p = img + ((size_t)y * W + x) * 4;
                p[0] = c[0]; p[1] = c[1]; p[2] = c[2]; p[3] = 255;
            }
        }
    }
}
static void disc(uint8_t *img, int cx, int cy, int r, const uint8_t c[3]) { rrect(img, cx, cy, r, r, r, c); }

/* Silueta de un mando sobre fondo oscuro: lo que se ve en el pad en modo solo mando */
static void draw_default(uint8_t *img)
{
    static const uint8_t bg[3] = { 22, 24, 30 }, body[3] = { 58, 62, 74 }, screen[3] = { 14, 16, 20 },
                         dark[3] = { 36, 38, 46 }, light[3] = { 150, 154, 168 };
    for (size_t i = 0; i < (size_t)W * H; i++) {
        img[i * 4] = bg[0]; img[i * 4 + 1] = bg[1]; img[i * 4 + 2] = bg[2]; img[i * 4 + 3] = 255;
    }
    rrect(img, 427, 250, 340, 190, 90, body);
    rrect(img, 427, 235, 190, 110, 14, screen);
    disc(img, 120, 150, 44, dark);  disc(img, 120, 150, 28, light);     /* stick izquierdo */
    rrect(img, 120, 300, 16, 44, 4, dark); rrect(img, 120, 300, 44, 16, 4, dark);   /* cruceta */
    disc(img, 734, 150, 44, dark);  disc(img, 734, 150, 28, light);     /* stick derecho (en el Wii U esta debajo) */
    disc(img, 734 + 34, 300, 18, light); disc(img, 734 - 34, 300, 18, light);       /* A / Y */
    disc(img, 734, 300 - 34, 18, light); disc(img, 734, 300 + 34, 18, light);       /* X / B */
    disc(img, 427, 395, 9, light);                                                  /* HOME */
}

static int load_image(const char *path, uint8_t *dst)
{
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); return -1; }
    size_t n = fread(dst, 1, FRAME_BYTES, f);
    fclose(f);
    if (n != FRAME_BYTES) { fprintf(stderr, "%s: no es un RGBA crudo de 854x480 (%zu bytes)\n", path, n); return -1; }
    return 0;
}

/* --------------------------------------------------------------- video */

static int read_full(int fd, uint8_t *buf, size_t n)
{
    size_t got = 0;
    while (got < n) {
        ssize_t r = read(fd, buf + got, n - got);
        if (r <= 0) return -1;
        got += (size_t)r;
    }
    return 0;
}

static void *reader(void *arg)
{
    (void)arg;
    uint8_t *back = malloc(FRAME_BYTES);
    while (read_full(STDIN_FILENO, back, FRAME_BYTES) == 0) {
        pthread_mutex_lock(&lock);
        uint8_t *t = ready; ready = back; back = t;
        have_frame = 1;
        pthread_cond_signal(&frame_cv);
        pthread_mutex_unlock(&lock);
    }
    pthread_mutex_lock(&lock);
    eof = 1;
    pthread_cond_broadcast(&frame_cv);
    pthread_mutex_unlock(&lock);
    free(back);
    return NULL;
}

typedef struct {
    wupstream *pad;
    uint8_t *out;
    int pix_fmt;
    atomic_int failed;
} video_ctx_t;

static inline int input_same(const wupstream_input_t *a, const wupstream_input_t *b)
{
    return a->buttons == b->buttons &&
           a->lx == b->lx && a->ly == b->ly && a->rx == b->rx && a->ry == b->ry &&
           a->touched == b->touched && a->tx == b->tx && a->ty == b->ty &&
           a->accel[0] == b->accel[0] && a->accel[1] == b->accel[1] && a->accel[2] == b->accel[2] &&
           a->gyro[0] == b->gyro[0] && a->gyro[1] == b->gyro[1] && a->gyro[2] == b->gyro[2];
}

static void *video_sender(void *arg)
{
    video_ctx_t *vc = arg;
    int sent_any = 0;
    for (;;) {
        pthread_mutex_lock(&lock);
        while (!have_frame && !video_quit && !eof && !stop && sent_any)
            pthread_cond_wait(&frame_cv, &lock);
        if (video_quit || eof || stop) {
            pthread_mutex_unlock(&lock);
            break;
        }
        if (have_frame) {
            uint8_t *t = vc->out; vc->out = ready; ready = t;
            have_frame = 0;
        }
        pthread_mutex_unlock(&lock);
        if (wupstream_frame(vc->pad, vc->out, W * 4, vc->pix_fmt) < 0) {
            vc->failed = 1;
            break;
        }
        sent_any = 1;
    }
    return NULL;
}

int main(int argc, char **argv)
{
    int use_input = 1, use_touch = 1, letters = 0, debug = 0, gyro_test = 0, no_video = 0, telemetry = 0;
    int rumble_test = 0, audio_fd = -1, debug_audio = 0, reconnect = 1, desktop = 0, screen_off = 0;
    int pix_fmt = WUPSTREAM_RGBA, input_hz = 180, rumble_strength = 100;
    uint32_t desktop_mod = WUPSTREAM_TV;
    const char *gyro_flip = NULL, *accel_flip = NULL, *touch_info = NULL, *image_path = NULL;
    const char *ctrl_sock = NULL;
    int axis_map[3] = { 0, 1, 2 }, accel_map[3] = { 0, 1, 2 }, have_accel_map = 0;
    float gyro_sign[3] = { 1.0f, 1.0f, 1.0f }, accel_sign[3] = { 1.0f, 1.0f, 1.0f };
    float gyro_dps_per_unit = GYRO_TO_DPS, gyro_deadzone = 0.8f, stick_deadzone = 0.08f;

    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--no-input")) use_input = 0;
        else if (!strcmp(argv[i], "--no-touch")) use_touch = 0;
        else if (!strcmp(argv[i], "--no-video")) no_video = 1;
        else if (!strcmp(argv[i], "--telemetry")) telemetry = 1;
        else if (!strcmp(argv[i], "--abxy-letters")) letters = 1;
        else if (!strcmp(argv[i], "--debug-input")) debug = 1;
        else if (!strcmp(argv[i], "--gyro-test")) gyro_test = 1;
        else if (!strcmp(argv[i], "--rumble-test")) rumble_test = 1;
        else if (!strcmp(argv[i], "--no-reconnect")) reconnect = 0;
        else if (!strcmp(argv[i], "--desktop-controls")) desktop = 1;
        else if (!strcmp(argv[i], "--screen-off")) screen_off = 1;
        else if (!strcmp(argv[i], "--desktop-key") && i + 1 < argc) {
            const char *k = argv[++i];
            if (!strcmp(k, "tv")) desktop_mod = WUPSTREAM_TV;
            else if (!strcmp(k, "home")) desktop_mod = WUPSTREAM_HOME;
            else { fprintf(stderr, "--desktop-key espera tv o home\n"); return 2; }
        }
        else if (!strcmp(argv[i], "--debug-audio")) debug_audio = 1;
        else if (!strcmp(argv[i], "--audio-fd") && i + 1 < argc) audio_fd = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--image") && i + 1 < argc) image_path = argv[++i];
        else if (!strcmp(argv[i], "--gyro-scale") && i + 1 < argc) {
            float n = (float)atof(argv[++i]);
            if (n > 1.0f) gyro_dps_per_unit = 1.0f / n;
        }
        else if (!strcmp(argv[i], "--gyro-deadzone") && i + 1 < argc) gyro_deadzone = (float)atof(argv[++i]);
        else if (!strcmp(argv[i], "--stick-deadzone") && i + 1 < argc) {
            stick_deadzone = (float)atof(argv[++i]);
            if (stick_deadzone < 0.0f) stick_deadzone = 0.0f;
            if (stick_deadzone > 0.9f) stick_deadzone = 0.9f;
        }
        else if (!strcmp(argv[i], "--accel-map") && i + 1 < argc) {
            const char *m = argv[++i];
            if (strlen(m) == 3 && strchr("xyz", m[0]) && strchr("xyz", m[1]) && strchr("xyz", m[2])) {
                for (int k = 0; k < 3; k++) accel_map[k] = m[k] - 'x';
                have_accel_map = 1;
            } else { fprintf(stderr, "--accel-map espera tres letras entre x, y, z (p. ej. xyz)\n"); return 2; }
        }
        else if (!strcmp(argv[i], "--axis-map") && i + 1 < argc) {
            const char *m = argv[++i];
            if (strlen(m) == 3 && strchr("xyz", m[0]) && strchr("xyz", m[1]) && strchr("xyz", m[2]))
                for (int k = 0; k < 3; k++) axis_map[k] = m[k] - 'x';
            else { fprintf(stderr, "--axis-map espera tres letras entre x, y, z (p. ej. xyz)\n"); return 2; }
        }
        else if (!strcmp(argv[i], "--gyro-flip") && i + 1 < argc) gyro_flip = argv[++i];
        else if (!strcmp(argv[i], "--accel-flip") && i + 1 < argc) accel_flip = argv[++i];
        else if (!strcmp(argv[i], "--touch-info") && i + 1 < argc) touch_info = argv[++i];
        else if (!strcmp(argv[i], "--ctrl-sock") && i + 1 < argc) ctrl_sock = argv[++i];
        else if (!strcmp(argv[i], "--pixel-format") && i + 1 < argc) {
            const char *pf = argv[++i];
            if (!strcmp(pf, "rgba")) pix_fmt = WUPSTREAM_RGBA;
            else if (!strcmp(pf, "bgra")) pix_fmt = WUPSTREAM_BGRA;
            else { fprintf(stderr, "--pixel-format espera rgba o bgra\n"); return 2; }
        }
        else if (!strcmp(argv[i], "--input-hz") && i + 1 < argc) {
            input_hz = atoi(argv[++i]);
            if (input_hz < 30) input_hz = 30;
            if (input_hz > 250) input_hz = 250;
        }
        else if (!strcmp(argv[i], "--rumble-strength") && i + 1 < argc) {
            rumble_strength = atoi(argv[++i]);
            if (rumble_strength < 0) rumble_strength = 0;
            if (rumble_strength > 100) rumble_strength = 100;
        }
        else { fprintf(stderr, "Opcion desconocida: %s\n", argv[i]); return 2; }
    }

    parse_flip_signs(gyro_sign, gyro_flip);
    parse_flip_signs(accel_sign, accel_flip);

    ctrl_state_t ctrl = {
        .stick_deadzone = stick_deadzone,
        .gyro_dps_per_unit = gyro_dps_per_unit,
        .gyro_deadzone = gyro_deadzone,
        .axis_map = { axis_map[0], axis_map[1], axis_map[2] },
        .accel_map = { accel_map[0], accel_map[1], accel_map[2] },
        .have_accel_map = have_accel_map,
        .gyro_sign = { gyro_sign[0], gyro_sign[1], gyro_sign[2] },
        .accel_sign = { accel_sign[0], accel_sign[1], accel_sign[2] },
        .abxy_letters = letters,
        .rumble_strength = rumble_strength,
        .telemetry = telemetry,
        .touch_rect = { 0.0f, 0.0f, 1.0f, 1.0f },
        .req_screen = -1,
    };
    int ctrl_fd = ctrl_open(ctrl_sock);

    setvbuf(stdout, NULL, _IOLBF, 0);
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    /* Prioridad ligeramente mas alta si los limites del sistema lo permiten (reduce tirones bajo carga de juego). */
    (void)setpriority(PRIO_PROCESS, 0, -5);

    uint8_t *out = calloc(1, FRAME_BYTES);
    if (!no_video) {
        ready = calloc(1, FRAME_BYTES);
    } else {
        if (!image_path || load_image(image_path, out) != 0) draw_default(out);
    }

    pthread_t th;
    if (!no_video && pthread_create(&th, NULL, reader, NULL) == 0)
        pthread_detach(th);                 /* consume stdin aunque no haya pad */

    audio_t aud;
    int use_audio = 0;
    if (audio_fd >= 0) {
        if (audio_start(&aud, audio_fd) == 0) { use_audio = 1; printf("S audio on\n"); }
        else fprintf(stderr, "No pude arrancar el hilo de audio; sigo sin sonido.\n");
    }
    double audio_report = now_s();

    desk_t desk;
    dctx_t dctx = { NULL, 3, 0, 0, 0 };
    if (screen_off && !no_video) {
        fprintf(stderr, "--screen-off solo tiene sentido en modo solo mando; lo ignoro.\n");
        screen_off = 0;
    }
    int desk_on = 0;
    int sessions = 0, said_searching = 0;
    const long tick_ns = (long)(1000000000.0 / input_hz + 0.5);
    const int cal_win = (int)(input_hz * 0.75 + 0.5) < 15 ? 15 : (int)(input_hz * 0.75 + 0.5);

    while (!stop && !eof) {
        if (!said_searching) {
            fprintf(stderr, "Buscando un GamePad (pulsa - para abrir Stream en el Homebrew Menu)...\n");
            printf("S searching\n");
            said_searching = 1;
        }
        wupstream *pad = wupstream_open(NULL, reconnect ? 3000 : 30000, "WUP Desktop");
        if (!pad) {
            if (!reconnect) {
                fprintf(stderr, "No se encontro ningun GamePad en la red.\n");
                printf("S nopad\n");
                return 1;
            }
            continue;                       /* se sigue buscando; stop/eof se miran arriba */
        }
        said_searching = 0;
        fprintf(stderr, sessions ? "GamePad reconectado.\n" : "GamePad conectado.\n");
        printf("S connected\n");

        if (!sessions) {                    /* los dispositivos virtuales se crean una vez y sobreviven */
            if (use_input) {
                inputs_set_rumble_strength(ctrl.rumble_strength);
                inputs_init(ctrl.abxy_letters, touch_info, use_touch);
                if (desktop && inputs_enable_desktop() == 0) {
                    desk_init(&desk, desktop_mod, desk_key, desk_bl, &dctx);
                    desk_set_mouse_cb(&desk, desk_mouse);
                    desk_on = 1;
                    fprintf(stderr, "Controles de escritorio: %s solo = lanzador; %s + PLUS/MINUS volumen, "
                            "X silencio, A play/pausa, izq/der pista, R3 captura, arriba/abajo brillo, ZL pantalla, L3 modo raton.\n",
                            desktop_mod == WUPSTREAM_TV ? "TV" : "HOME", desktop_mod == WUPSTREAM_TV ? "TV" : "HOME");
                }
            } else if (desktop) {
                fprintf(stderr, "--desktop-controls necesita los dispositivos virtuales (sin --no-input).\n");
            }
        }
        sessions++;
        dctx.pad = pad;
        dctx.off = 0;
        int pending_off = screen_off;       /* se apaga tras leer el brillo real del pad, para poder restaurarlo */

        wupstream_input_t in;
        /* El giroscopio tiene sesgo en reposo (~-200 en x). Se estima SOLO cuando el mando esta
         * quieto, y "quieto" exige dos cosas:
         *   1) las tres lecturas no se desvian mas de +-300 unidades durante una ventana de ~0,75 s
         *   2) estan cerca del sesgo ya conocido (+-1000, ~7,6 grados/s; antes de la primera
         *      calibracion, cerca de 0 con +-3000).
         * Sin (2), un giro sostenido a velocidad constante pasaria por "reposo" y el sesgo se
         * tragaria la rotacion. Si te mueves, la ventana se reinicia: da igual que cojas el mando
         * al arrancar. Mientras esta quieto el sesgo se sigue afinando solo (deriva termica).
         * Todo esto se reinicia en cada conexion. */
        enum { STILL_TOL = 300, NEAR_TOL = 1000, NEAR_TOL_FIRST = 3000 };
        double win_sum[3] = { 0, 0, 0 };
        int win_n = 0, ref[3] = { 0, 0, 0 }, calibrated = 0;
        float bias[3] = { 0, 0, 0 };
        double session_t0 = now_s(), prev_t = session_t0, acc_deg[3] = { 0, 0, 0 }, acc_raw[3] = { 0, 0, 0 };
        double next_audio_t = session_t0, next_telem_t = session_t0, last_debug_t = session_t0 - 1.0;
        double pulse_until = 0.0, last_batt_t = -100.0;
        uint64_t last_ctrl_us = 0, last_dsu_us = 0;
        int last_rumble = 0, have_prev_in = 0;
        int last_batt = -2, last_chg = -1, last_plug = -1, last_bl = -1, last_off = -1;
        struct timespec next_tick;
        clock_gettime(CLOCK_MONOTONIC, &next_tick);
        pad_state_t last_st;
        wupstream_input_t prev_in;
        memset(&last_st, 0, sizeof last_st);
        memset(&prev_in, 0, sizeof prev_in);

        pthread_t vth;
        video_ctx_t vctx = { .pad = pad, .out = out, .pix_fmt = pix_fmt, .failed = 0 };
        int have_vth = 0;
        if (!no_video) {
            pthread_mutex_lock(&lock);
            video_quit = 0;
            pthread_mutex_unlock(&lock);
            if (pthread_create(&vth, NULL, video_sender, &vctx) == 0)
                have_vth = 1;
        } else {
            /* En modo solo mando enviamos la imagen fija 1 sola vez; libwupstream la repite sin reconvertir. */
            if (wupstream_frame(pad, out, W * 4, WUPSTREAM_RGBA) < 0) {
                dctx.pad = NULL;
                wupstream_close(pad);
                if (stop || eof || !reconnect) break;
                fprintf(stderr, "Se perdio la conexion con el GamePad; reconectando...\n");
                printf("S lost\n");
                continue;
            }
            clock_gettime(CLOCK_MONOTONIC, &next_tick);
        }

        while (!eof && !stop && !vctx.failed && wupstream_input(pad, &in) == 0) {
            struct timespec cur_ts;
            clock_gettime(CLOCK_MONOTONIC, &cur_ts);
            if ((cur_ts.tv_sec - next_tick.tv_sec) * 1000000000LL +
                (cur_ts.tv_nsec - next_tick.tv_nsec) > 100000000LL)
                next_tick = cur_ts;
            double t = cur_ts.tv_sec + cur_ts.tv_nsec * 1e-9, dt = t - prev_t;
            uint64_t now_us = (uint64_t)cur_ts.tv_sec * 1000000ull + (uint64_t)cur_ts.tv_nsec / 1000ull;
            long long now_ms = (long long)(now_us / 1000ull);
            prev_t = t;
            int in_changed = !have_prev_in || !input_same(&in, &prev_in);
            prev_in = in;
            have_prev_in = 1;
            if (in.backlight > 0 && !dctx.off) dctx.backlight = in.backlight;
            if (pending_off && in.backlight > 0) {
                wupstream_backlight(pad, 0, 0);
                dctx.off = 1; pending_off = 0;
                fprintf(stderr, "Pantalla del GamePad apagada.\n");
            }

            if (ctrl_fd >= 0 && (last_ctrl_us == 0 || now_us - last_ctrl_us >= 20000ull)) {
                last_ctrl_us = now_us;
                if (ctrl_poll(ctrl_fd, &ctrl) > 0) {
                    if (ctrl.req_abxy) {
                        if (use_input) inputs_set_abxy_letters(ctrl.abxy_letters);
                        ctrl.req_abxy = 0;
                    }
                    if (ctrl.req_rumble_strength) {
                        if (use_input) inputs_set_rumble_strength(ctrl.rumble_strength);
                        ctrl.req_rumble_strength = 0;
                    }
                    if (ctrl.req_backlight > 0) {
                        dctx.backlight = ctrl.req_backlight;
                        dctx.off = 0;
                        pending_off = 0;
                        wupstream_backlight(pad, dctx.backlight, 0);
                        ctrl.req_backlight = 0;
                    }
                    if (ctrl.req_screen >= 0) {
                        if (ctrl.req_screen == 2) dctx.off = !dctx.off;
                        else dctx.off = (ctrl.req_screen == 0) ? 1 : 0;
                        pending_off = 0;
                        wupstream_backlight(pad, dctx.off ? 0 : dctx.backlight, 0);
                        ctrl.req_screen = -1;
                    }
                    if (ctrl.req_rumble_pulse) {
                        pulse_until = t + 0.25;
                        ctrl.req_rumble_pulse = 0;
                    }
                }
            }

            {
                int chg = in.charging ? 1 : 0, plug = in.plugged ? 1 : 0;
                int batt_moved = (last_batt == -2) || (in.battery < 0 && last_batt >= 0) ||
                                 (in.battery >= 0 && last_batt < 0) || abs(in.battery - last_batt) >= 2 ||
                                 (in.battery <= 15 && in.battery != last_batt);
                if (batt_moved || chg != last_chg || plug != last_plug ||
                    dctx.backlight != last_bl || dctx.off != last_off || (t - last_batt_t >= 15.0)) {
                    printf("S battery %d %d %d %d %d\n", in.battery, chg, plug, dctx.backlight, dctx.off);
                    last_batt = in.battery; last_chg = chg; last_plug = plug;
                    last_bl = dctx.backlight; last_off = dctx.off; last_batt_t = t;
                }
            }

            int near = 1;
            for (int i = 0; i < 3; i++) {
                float centre = calibrated ? bias[i] : 0.0f;
                if (fabsf(in.gyro[i] - centre) > (calibrated ? NEAR_TOL : NEAR_TOL_FIRST)) near = 0;
            }
            int still = near && win_n > 0;
            for (int i = 0; i < 3; i++)
                if (win_n > 0 && abs(in.gyro[i] - ref[i]) > STILL_TOL) still = 0;
            if (!still) {
                win_n = 0;
                for (int i = 0; i < 3; i++) { win_sum[i] = 0; ref[i] = in.gyro[i]; }
            }
            if (near) {
                for (int i = 0; i < 3; i++) win_sum[i] += in.gyro[i];
                if (++win_n >= cal_win) {
                    for (int i = 0; i < 3; i++) {
                        float avg = (float)(win_sum[i] / win_n);
                        bias[i] = calibrated ? bias[i] + (avg - bias[i]) * 0.5f : avg;
                        win_sum[i] = 0;
                    }
                    if (!calibrated) {
                        fprintf(stderr, "Giroscopio calibrado (sesgo %.0f, %.0f, %.0f).\n", bias[0], bias[1], bias[2]);
                        printf("S calibrated %.0f %.0f %.0f\n", bias[0], bias[1], bias[2]);
                    }
                    calibrated = 1;
                    win_n = 0;
                }
            }

            if (gyro_test && calibrated) {
                if (in.buttons & WUPSTREAM_A) memset(acc_deg, 0, sizeof acc_deg), memset(acc_raw, 0, sizeof acc_raw);
                for (int i = 0; i < 3; i++) {
                    double g = in.gyro[i] - bias[i];
                    acc_raw[i] += g * dt;
                    acc_deg[i] += g * ctrl.gyro_dps_per_unit * dt;
                }
                if (t - last_debug_t >= 0.2) {
                    last_debug_t = t;
                    fprintf(stderr, "girado: x=%7.1f  y=%7.1f  z=%7.1f grados | crudo*s: %8.0f %8.0f %8.0f  (A = cero)\n",
                            acc_deg[0], acc_deg[1], acc_deg[2], acc_raw[0], acc_raw[1], acc_raw[2]);
                }
            }
            if (use_input) {
                /* Controles de escritorio: los botones de un acorde no llegan al juego */
                wupstream_input_t eff = in;
                if (desk_on) {
                    eff.buttons &= ~desk_update(&desk, in.buttons, t);
                    if (dctx.mouse_pulse) {
                        pulse_until = t + (dctx.mouse_pulse == 2 ? 0.14 : 0.06);
                        dctx.mouse_pulse = 0;
                    }
                }
                pad_state_t st;
                pad_from_lib(&eff, &st, bias, ctrl.gyro_dps_per_unit, ctrl.stick_deadzone);
                pad_apply_touch_rect(&st, ctrl.touch_rect);
                for (int i = 0; i < 3; i++)
                    if (!calibrated || (st.gyro[i] < ctrl.gyro_deadzone && st.gyro[i] > -ctrl.gyro_deadzone)) st.gyro[i] = 0;
                remap_and_flip(st.gyro, ctrl.axis_map, ctrl.gyro_sign);
                remap_and_flip(st.accel, ctrl.have_accel_map ? ctrl.accel_map : ctrl.axis_map, ctrl.accel_sign);
                int send_dsu = in_changed || (now_us - last_dsu_us >= 16000ull);
                if (send_dsu) last_dsu_us = now_us;
                if (desk_on && desk.mouse_on) {
                    if (!desk.down) inputs_mouse_update(&st, dt);
                    pad_state_t neutral = st;
                    neutral.btn = 0;
                    neutral.lx = neutral.ly = neutral.rx = neutral.ry = 0.0f;
                    inputs_update_at(&neutral, now_us, send_dsu);
                    last_st = neutral;
                } else {
                    inputs_update_at(&st, now_us, send_dsu);
                    last_st = st;
                }
            }
            /* Vibracion: la piden los juegos (mando virtual), la prueba de arranque o un pulso en vivo */
            {
                int want = use_input ? inputs_rumble_at(now_ms) : 0;
                if (rumble_test) {              /* 3 pulsos de ~0,3 s separados ~0,5 s, desde 0,5 s */
                    double el = t - session_t0;
                    if (el >= 0.5 && el < 0.5 + 3.0 * 0.8 && fmod(el - 0.5, 0.8) < 0.3) want = 1;
                }
                if (t < pulse_until) want = 1;
                if (want != last_rumble) { wupstream_rumble(pad, want); last_rumble = want; }
            }
            if (ctrl.telemetry && t >= next_telem_t) {
                next_telem_t += 1.0 / 60.0;
                if (t - next_telem_t > 0.1) next_telem_t = t + 1.0 / 60.0;
                printf("T %lld %05x %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d\n",
                       (long long)(t * 1000.0), in.buttons, in.lx, in.ly, in.rx, in.ry,
                       in.touched, in.tx, in.ty,
                       in.accel[0], in.accel[1], in.accel[2], in.gyro[0], in.gyro[1], in.gyro[2],
                       (int)lroundf(bias[0]), (int)lroundf(bias[1]), (int)lroundf(bias[2]), calibrated);
            }
            if (debug && !gyro_test && t - last_debug_t >= 0.2) {   /* ~5 veces por segundo */
                last_debug_t = t;
                fprintf(stderr, "btn=%05x L=(%d,%d) R=(%d,%d) touch=%d(%d,%d) "
                        "accel=(%d,%d,%d) gyro=(%d,%d,%d)\n",
                        in.buttons, in.lx, in.ly, in.rx, in.ry, in.touched, in.tx, in.ty,
                        in.accel[0], in.accel[1], in.accel[2], in.gyro[0], in.gyro[1], in.gyro[2]);
                const uint8_t *r = in.report;
                fprintf(stderr, "  informe crudo: accel(z,x,y)=(%d,%d,%d) gyro(@21,@24,@27)=(%d,%d,%d) botones(r2,r3,r80)=%02x %02x %02x\n",
                        (int16_t)(r[15] | (r[16] << 8)), (int16_t)(r[17] | (r[18] << 8)), (int16_t)(r[19] | (r[20] << 8)),
                        s24le(&r[21]), s24le(&r[24]), s24le(&r[27]), r[2], r[3], r[80]);
            }

            if (use_audio) {            /* el audio sigue el reloj exacto de 59,94 Hz: 800,8 muestras/frame */
                int audio_err = 0;
                while (t >= next_audio_t) {
                    int16_t chunk[802 * 2];
                    int n = audio_next_count(&aud);
                    audio_take(&aud, chunk, n);
                    if (wupstream_audio(pad, chunk, n)) { audio_err = 1; break; }
                    next_audio_t += 1.0 / 59.94;
                    if (t - next_audio_t > 0.1) next_audio_t = t + 1.0 / 59.94;
                }
                if (audio_err) break;
                if (debug_audio && t - audio_report >= 5.0) {
                    unsigned long sent, dropped, underruns;
                    int aud_eof;
                    audio_report = t;
                    audio_stats(&aud, &sent, &dropped, &underruns, &aud_eof);
                    fprintf(stderr, "audio: enviado=%lu recortado=%lu vaciados=%lu%s\n",
                            sent, dropped, underruns, aud_eof ? " (la fuente se cerro)" : "");
                }
            }

            ts_add_ns(&next_tick, tick_ns);
            clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &next_tick, NULL);
        }

        if (have_vth) {
            pthread_mutex_lock(&lock);
            video_quit = 1;
            pthread_cond_broadcast(&frame_cv);
            pthread_mutex_unlock(&lock);
            pthread_join(vth, NULL);
            out = vctx.out;
        }

        /* fin de la conexion: dejar todo en reposo para que no se quede nada "pulsado" */
        dctx.pad = NULL;
        if (dctx.mouse_on) {
            inputs_mouse_release();
            dctx.mouse_on = 0;
            if (desk_on) desk.mouse_on = 0;
            printf("S mouse 0\n");
        }
        if (dctx.off) { wupstream_backlight(pad, dctx.backlight, 0); dctx.off = 0; }
        if (last_rumble) wupstream_rumble(pad, 0);
        if (use_input) {        /* en reposo, pero conservando la gravedad: acel (0,0,0) rompe la fusion de CEMU */
            pad_state_t idle;
            memset(&idle, 0, sizeof idle);
            memcpy(idle.accel, last_st.accel, sizeof idle.accel);
            inputs_update(&idle);
        }
        wupstream_close(pad);
        if (stop || eof || !reconnect) break;
        fprintf(stderr, "Se perdio la conexion con el GamePad; reconectando...\n");
        printf("S lost\n");
    }

    ctrl_close(ctrl_fd, ctrl_sock);
    if (use_input) inputs_close();
    printf("S closed\n");
    return 0;
}
