/* SPDX-License-Identifier: GPL-3.0-or-later
 * Copyright (C) 2026 simonn22
 */
/*
 * Dispositivos virtuales para el GamePad:
 *   - mando tipo Xbox 360 (uinput): botones, sticks, gatillos digitales, cruceta
 *   - pantalla tactil (uinput, multitouch de un dedo)
 *   - servidor DSU / Cemuhook en 127.0.0.1:26760 con giroscopio y acelerometro
 *
 * GPL-3.0-or-later
 */
#define _GNU_SOURCE
#include "inputs.h"
#include "rumble.h"

#include <arpa/inet.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/input.h>
#include <linux/uinput.h>
#include <math.h>
#include <netinet/in.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define TOUCH_RES 4095

static int g_pad = -1, g_touch = -1, g_sock = -1, g_kbd = -1, g_mouse = -1;
static int g_letters = 0;

/* ---------------------------------------------------------------- uinput */

#define UI_BATCH_MAX 24

typedef struct {
    struct input_event ev[UI_BATCH_MAX];
    size_t n;
} ui_batch_t;

static inline void ui_push(ui_batch_t *b, uint16_t type, uint16_t code, int32_t val)
{
    if (b->n >= UI_BATCH_MAX) return;
    struct input_event *e = &b->ev[b->n++];
    memset(e, 0, sizeof *e);
    e->type = type; e->code = code; e->value = val;
}

static inline void ui_flush(int fd, ui_batch_t *b)
{
    if (b->n == 0) return;
    if (write(fd, b->ev, b->n * sizeof b->ev[0]) < 0) { /* el dispositivo puede haber desaparecido */ }
    b->n = 0;
}

static void ui_abs(int fd, int code, int min, int max, int fuzz, int flat)
{
    struct uinput_abs_setup a;
    memset(&a, 0, sizeof a);
    a.code = code;
    a.absinfo.minimum = min; a.absinfo.maximum = max;
    a.absinfo.fuzz = fuzz;   a.absinfo.flat = flat;
    ioctl(fd, UI_ABS_SETUP, &a);
}

static int ui_create(int fd, const char *name, uint16_t vid, uint16_t pid, int ff_max)
{
    struct uinput_setup us;
    memset(&us, 0, sizeof us);
    us.id.bustype = BUS_USB; us.id.vendor = vid; us.id.product = pid; us.id.version = 0x0110;
    us.ff_effects_max = (uint32_t)ff_max;
    snprintf(us.name, UINPUT_MAX_NAME_SIZE, "%s", name);
    if (ioctl(fd, UI_DEV_SETUP, &us) < 0 || ioctl(fd, UI_DEV_CREATE) < 0) {
        perror("uinput: crear dispositivo");
        return -1;
    }
    return 0;
}

static int make_gamepad(void)
{
    /* lectura y escritura: hay que leer las peticiones de vibracion que envian los juegos */
    int fd = open("/dev/uinput", O_RDWR | O_NONBLOCK);
    if (fd < 0) { perror("abrir /dev/uinput"); return -1; }

    ioctl(fd, UI_SET_EVBIT, EV_KEY);
    static const int keys[] = { BTN_SOUTH, BTN_EAST, BTN_NORTH, BTN_WEST, BTN_TL, BTN_TR,
                                BTN_SELECT, BTN_START, BTN_MODE, BTN_THUMBL, BTN_THUMBR };
    for (unsigned i = 0; i < sizeof keys / sizeof *keys; i++) ioctl(fd, UI_SET_KEYBIT, keys[i]);

    ioctl(fd, UI_SET_EVBIT, EV_ABS);
    static const int sticks[] = { ABS_X, ABS_Y, ABS_RX, ABS_RY };
    for (unsigned i = 0; i < 4; i++) { ioctl(fd, UI_SET_ABSBIT, sticks[i]); ui_abs(fd, sticks[i], -32768, 32767, 16, 128); }
    static const int trig[] = { ABS_Z, ABS_RZ };
    for (unsigned i = 0; i < 2; i++) { ioctl(fd, UI_SET_ABSBIT, trig[i]); ui_abs(fd, trig[i], 0, 255, 0, 0); }
    static const int hats[] = { ABS_HAT0X, ABS_HAT0Y };
    for (unsigned i = 0; i < 2; i++) { ioctl(fd, UI_SET_ABSBIT, hats[i]); ui_abs(fd, hats[i], -1, 1, 0, 0); }

    ioctl(fd, UI_SET_EVBIT, EV_FF);
    ioctl(fd, UI_SET_FFBIT, FF_RUMBLE);

    /* VID/PID de un mando Xbox 360: SDL, Steam y Proton lo reconocen sin configurar nada */
    if (ui_create(fd, "Wii U GamePad (wup-stream)", 0x045e, 0x028e, RUMBLE_MAX_FF) < 0) { close(fd); return -1; }
    return fd;
}

static int make_touch(const char *info_path)
{
    int fd = open("/dev/uinput", O_WRONLY | O_NONBLOCK);
    if (fd < 0) { perror("abrir /dev/uinput"); return -1; }

    ioctl(fd, UI_SET_EVBIT, EV_KEY);
    ioctl(fd, UI_SET_KEYBIT, BTN_TOUCH);
    ioctl(fd, UI_SET_PROPBIT, INPUT_PROP_DIRECT);
    ioctl(fd, UI_SET_EVBIT, EV_ABS);
    ioctl(fd, UI_SET_ABSBIT, ABS_X);  ui_abs(fd, ABS_X, 0, TOUCH_RES, 0, 0);
    ioctl(fd, UI_SET_ABSBIT, ABS_Y);  ui_abs(fd, ABS_Y, 0, TOUCH_RES, 0, 0);
    ioctl(fd, UI_SET_ABSBIT, ABS_MT_SLOT);        ui_abs(fd, ABS_MT_SLOT, 0, 1, 0, 0);
    ioctl(fd, UI_SET_ABSBIT, ABS_MT_TRACKING_ID); ui_abs(fd, ABS_MT_TRACKING_ID, -1, 65535, 0, 0);
    ioctl(fd, UI_SET_ABSBIT, ABS_MT_POSITION_X);  ui_abs(fd, ABS_MT_POSITION_X, 0, TOUCH_RES, 0, 0);
    ioctl(fd, UI_SET_ABSBIT, ABS_MT_POSITION_Y);  ui_abs(fd, ABS_MT_POSITION_Y, 0, TOUCH_RES, 0, 0);

    if (ui_create(fd, "Wii U GamePad Touch (wup-stream)", 0x057e, 0x0300, 0) < 0) { close(fd); return -1; }

    /* Averigua cual es su /dev/input/eventN para que el lanzador lo asigne al monitor */
    if (info_path) {
        char sn[64] = "";
        if (ioctl(fd, UI_GET_SYSNAME(sizeof sn), sn) >= 0) {
            char dir[160];
            snprintf(dir, sizeof dir, "/sys/devices/virtual/input/%s", sn);
            for (int tries = 0; tries < 40; tries++) {
                DIR *d = opendir(dir);
                struct dirent *e;
                while (d && (e = readdir(d))) {
                    if (strncmp(e->d_name, "event", 5) == 0) {
                        FILE *f = fopen(info_path, "w");
                        if (f) { fprintf(f, "%s\n", e->d_name); fclose(f); }
                        closedir(d);
                        return fd;
                    }
                }
                if (d) closedir(d);
                usleep(50000);
            }
        }
    }
    return fd;
}

static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

static const struct { uint32_t pb; uint16_t code; } g_btn_map[2][11] = {
    {
        /* Ojo: en Linux un mando Xbox envia su X (izquierda) como BTN_X (= BTN_NORTH) y su Y
         * (arriba) como BTN_Y (= BTN_WEST); los nombres NORTH/WEST NO son posicionales. */
        { PB_A,     BTN_B },      /* A del pad esta a la derecha  -> "B" Xbox */
        { PB_B,     BTN_A },      /* B del pad esta abajo         -> "A" Xbox */
        { PB_X,     BTN_Y },      /* X del pad esta arriba        -> "Y" Xbox */
        { PB_Y,     BTN_X },      /* Y del pad esta a la izquierda-> "X" Xbox */
        { PB_L,     BTN_TL },     { PB_R,    BTN_TR },
        { PB_MINUS, BTN_SELECT }, { PB_PLUS, BTN_START },
        { PB_HOME,  BTN_MODE },   { PB_L3,   BTN_THUMBL }, { PB_R3, BTN_THUMBR },
    },
    {
        { PB_A,     BTN_A },      { PB_B,    BTN_B },
        { PB_X,     BTN_X },      { PB_Y,    BTN_Y },
        { PB_L,     BTN_TL },     { PB_R,    BTN_TR },
        { PB_MINUS, BTN_SELECT }, { PB_PLUS, BTN_START },
        { PB_HOME,  BTN_MODE },   { PB_L3,   BTN_THUMBL }, { PB_R3, BTN_THUMBR },
    },
};

static void emit_gamepad(const pad_state_t *s)
{
    static pad_state_t prev;
    static int have_prev = 0, last_abs[8];
    if (g_pad < 0) return;

    if (!have_prev) {
        memset(&prev, 0, sizeof prev);
        for (int i = 0; i < 8; i++) last_abs[i] = INT_MIN;
        have_prev = 1;
    }

    ui_batch_t b = { .n = 0 };
    uint32_t changed = s->btn ^ prev.btn;
    if (changed) {
        const typeof(g_btn_map[0][0]) *btn = g_btn_map[g_letters ? 1 : 0];
        for (unsigned i = 0; i < 11; i++)
            if (changed & btn[i].pb) ui_push(&b, EV_KEY, btn[i].code, !!(s->btn & btn[i].pb));
    }

    int axes[8] = {
        /* Linux: arriba = negativo en ABS_Y / ABS_RY */
        clampi((int)(s->lx * 32767.f), -32768, 32767),
        clampi((int)(-s->ly * 32767.f), -32768, 32767),
        clampi((int)(s->rx * 32767.f), -32768, 32767),
        clampi((int)(-s->ry * 32767.f), -32768, 32767),
        (s->btn & PB_ZL) ? 255 : 0,
        (s->btn & PB_ZR) ? 255 : 0,
        !!(s->btn & PB_RIGHT) - !!(s->btn & PB_LEFT),
        !!(s->btn & PB_DOWN)  - !!(s->btn & PB_UP),
    };
    static const uint16_t codes[8] = { ABS_X, ABS_Y, ABS_RX, ABS_RY, ABS_Z, ABS_RZ, ABS_HAT0X, ABS_HAT0Y };
    for (int i = 0; i < 8; i++)
        if (axes[i] != last_abs[i]) { ui_push(&b, EV_ABS, codes[i], axes[i]); last_abs[i] = axes[i]; }

    if (b.n) {
        ui_push(&b, EV_SYN, SYN_REPORT, 0);
        ui_flush(g_pad, &b);
    }
    prev = *s;
}

static void emit_touch(const pad_state_t *s)
{
    static int down = 0, track = 1, lx = -1, ly = -1;
    if (g_touch < 0) return;

    ui_batch_t b = { .n = 0 };
    if (s->touching) {
        int x = clampi((int)(s->tx * TOUCH_RES), 0, TOUCH_RES);
        int y = clampi((int)(s->ty * TOUCH_RES), 0, TOUCH_RES);
        if (!down) {
            ui_push(&b, EV_ABS, ABS_MT_SLOT, 0);
            ui_push(&b, EV_ABS, ABS_MT_TRACKING_ID, track++ & 0xffff);
            ui_push(&b, EV_KEY, BTN_TOUCH, 1);
            down = 1; lx = ly = -1;
        }
        if (x != lx || y != ly) {
            ui_push(&b, EV_ABS, ABS_MT_POSITION_X, x);
            ui_push(&b, EV_ABS, ABS_MT_POSITION_Y, y);
            ui_push(&b, EV_ABS, ABS_X, x);
            ui_push(&b, EV_ABS, ABS_Y, y);
            lx = x; ly = y;
        }
        if (b.n) {
            ui_push(&b, EV_SYN, SYN_REPORT, 0);
            ui_flush(g_touch, &b);
        }
    } else if (down) {
        ui_push(&b, EV_ABS, ABS_MT_SLOT, 0);
        ui_push(&b, EV_ABS, ABS_MT_TRACKING_ID, -1);
        ui_push(&b, EV_KEY, BTN_TOUCH, 0);
        ui_push(&b, EV_SYN, SYN_REPORT, 0);
        ui_flush(g_touch, &b);
        down = 0;
    }
}

/* -------------------------------------------------------------- vibracion */
/* Los juegos suben efectos FF_RUMBLE al mando virtual (UI_FF_UPLOAD), los activan con
 * EV_FF (value = repeticiones, 0 = parar) y los borran (UI_FF_ERASE). La modulacion PWM
 * por software esta en rumble.h. */

static rumble_t g_rumble;
static int g_rumble_strength = 100;

static uint64_t mono_us(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000000ull + (uint64_t)t.tv_nsec / 1000ull;
}

static long long mono_ms(void)
{
    return (long long)(mono_us() / 1000ull);
}

/* Atiende las peticiones del kernel sin bloquear */
static void ff_process(long long now_ms)
{
    if (g_pad < 0) return;
    struct input_event ev[32];
    for (;;) {
        ssize_t n = read(g_pad, ev, sizeof ev);
        if (n <= 0) return;                         /* EAGAIN: nada pendiente */
        for (size_t i = 0; i < (size_t)n / sizeof ev[0]; i++) {
            const struct input_event *e = &ev[i];
            if (e->type == EV_UINPUT && e->code == UI_FF_UPLOAD) {
                struct uinput_ff_upload up;
                memset(&up, 0, sizeof up);
                up.request_id = (uint32_t)e->value;
                if (ioctl(g_pad, UI_BEGIN_FF_UPLOAD, &up) < 0) continue;
                if (up.effect.type == FF_RUMBLE)
                    up.retval = rumble_upload(&g_rumble, up.effect.id,
                                              up.effect.u.rumble.strong_magnitude,
                                              up.effect.u.rumble.weak_magnitude,
                                              up.effect.replay.length, up.effect.replay.delay);
                else
                    up.retval = -EINVAL;
                ioctl(g_pad, UI_END_FF_UPLOAD, &up);
            } else if (e->type == EV_UINPUT && e->code == UI_FF_ERASE) {
                struct uinput_ff_erase er;
                memset(&er, 0, sizeof er);
                er.request_id = (uint32_t)e->value;
                if (ioctl(g_pad, UI_BEGIN_FF_ERASE, &er) < 0) continue;
                er.retval = rumble_erase(&g_rumble, (int)er.effect_id);
                ioctl(g_pad, UI_END_FF_ERASE, &er);
            } else if (e->type == EV_FF) {
                rumble_play(&g_rumble, e->code, e->value, now_ms);
            }
        }
    }
}

void inputs_set_rumble_strength(int strength_pct)
{
    if (strength_pct < 0) strength_pct = 0;
    if (strength_pct > 100) strength_pct = 100;
    g_rumble_strength = strength_pct;
    rumble_set_strength(&g_rumble, g_rumble_strength);
}

int inputs_rumble_at(long long now_ms)
{
    ff_process(now_ms);
    return rumble_step(&g_rumble, now_ms);
}

int inputs_rumble(void)
{
    return inputs_rumble_at(mono_ms());
}

/* ------------------------------------------------------------------- DSU */
/* Protocolo Cemuhook: https://v1993.github.io/cemuhook-protocol/ */

#define DSU_PORT 26760
#define DSU_VERSION 1001
#define SERVER_ID 0x57555053u
#define MAX_CLIENTS 4
#define DSU_TIMEOUT_US 5000000ull

static struct { struct sockaddr_in addr; uint64_t last_us; int used; } clients[MAX_CLIENTS];
static uint32_t packet_no = 0;
static uint32_t crc_tab[256];
static uint8_t g_dsu_batt = 0x05;

static uint8_t dsu_battery_byte(int battery, int charging, int plugged)
{
    if (charging) return 0xEE;
    if (plugged && battery >= 95) return 0xEF;
    if (battery < 0) return 0x05;    /* desconocido: reporta llena por compatibilidad */
    if (battery <= 10) return 0x01;
    if (battery <= 30) return 0x02;
    if (battery <= 60) return 0x03;
    if (battery <= 85) return 0x04;
    return 0x05;
}

static void crc32_init(void)
{
    for (uint32_t i = 0; i < 256; i++) {
        uint32_t c = i;
        for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & -(c & 1));
        crc_tab[i] = c;
    }
}

static uint32_t crc32_(const uint8_t *d, size_t n)
{
    uint32_t c = ~0u;
    while (n--) c = (c >> 8) ^ crc_tab[(c ^ *d++) & 0xFFu];
    return ~c;
}
static void put16(uint8_t *p, uint16_t v) { memcpy(p, &v, 2); }
static void put32(uint8_t *p, uint32_t v) { memcpy(p, &v, 4); }
static void put64(uint8_t *p, uint64_t v) { memcpy(p, &v, 8); }
static void putf(uint8_t *p, float v)     { memcpy(p, &v, 4); }

static size_t dsu_begin(uint8_t *p, uint32_t type)
{
    memset(p, 0, 20);
    memcpy(p, "DSUS", 4);
    put16(p + 4, DSU_VERSION);
    put32(p + 12, SERVER_ID);
    put32(p + 16, type);
    return 20;
}
static void dsu_finish(uint8_t *p, size_t len)
{
    put16(p + 6, (uint16_t)(len - 16));
    put32(p + 8, 0);
    put32(p + 8, crc32_(p, len));
}
static size_t put_slot_info(uint8_t *p, size_t o, int slot)
{
    static const uint8_t mac[6] = { 0x57, 0x55, 0x50, 0x00, 0x00, 0x01 };
    p[o++] = (uint8_t)slot;
    p[o++] = slot == 0 ? 2 : 0;      /* 2 = conectado */
    p[o++] = slot == 0 ? 2 : 0;      /* modelo: 2 = giroscopio completo */
    p[o++] = slot == 0 ? 1 : 0;      /* conexion: 1 = USB */
    memcpy(p + o, mac, 6); o += 6;
    p[o++] = slot == 0 ? g_dsu_batt : 0;   /* bateria real del GamePad */
    return o;
}

static uint8_t axis8(float v)
{
    int x = (int)(128.f + v * 127.f);
    return (uint8_t)clampi(x, 0, 255);
}

static void dsu_send_data(const pad_state_t *s, uint64_t now_us)
{
    int active = 0;
    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (!clients[i].used) continue;
        if (now_us - clients[i].last_us > DSU_TIMEOUT_US) { clients[i].used = 0; continue; }
        active++;
    }
    if (!active) return;

    uint8_t p[100];
    size_t o = dsu_begin(p, 0x100002);
    o = put_slot_info(p, o, 0);
    p[o++] = 1;                       /* conectado */
    put32(p + o, packet_no++); o += 4;

    uint32_t b = s->btn;
    p[o++] = (b & PB_MINUS ? 0x01 : 0) | (b & PB_L3 ? 0x02 : 0) | (b & PB_R3 ? 0x04 : 0) |
             (b & PB_PLUS ? 0x08 : 0) | (b & PB_UP ? 0x10 : 0) | (b & PB_RIGHT ? 0x20 : 0) |
             (b & PB_DOWN ? 0x40 : 0) | (b & PB_LEFT ? 0x80 : 0);
    /* posiciones tipo Xbox: abajo = "A", derecha = "B", izquierda = "X", arriba = "Y" */
    p[o++] = (b & PB_X ? 0x80 : 0) | (b & PB_A ? 0x40 : 0) | (b & PB_B ? 0x20 : 0) |
             (b & PB_Y ? 0x10 : 0) | (b & PB_R ? 0x08 : 0) | (b & PB_L ? 0x04 : 0) |
             (b & PB_ZR ? 0x02 : 0) | (b & PB_ZL ? 0x01 : 0);
    p[o++] = (b & PB_HOME) ? 1 : 0;
    p[o++] = 0;                       /* boton del touchpad */
    p[o++] = axis8(s->lx); p[o++] = axis8(s->ly);
    p[o++] = axis8(s->rx); p[o++] = axis8(s->ry);
    p[o++] = (b & PB_LEFT) ? 255 : 0; p[o++] = (b & PB_DOWN) ? 255 : 0;
    p[o++] = (b & PB_RIGHT) ? 255 : 0; p[o++] = (b & PB_UP) ? 255 : 0;
    p[o++] = (b & PB_X) ? 255 : 0; p[o++] = (b & PB_A) ? 255 : 0;
    p[o++] = (b & PB_B) ? 255 : 0; p[o++] = (b & PB_Y) ? 255 : 0;
    p[o++] = (b & PB_R) ? 255 : 0; p[o++] = (b & PB_L) ? 255 : 0;
    p[o++] = (b & PB_ZR) ? 255 : 0; p[o++] = (b & PB_ZL) ? 255 : 0;

    /* touch 1 (coordenadas del touchpad de un DS4: 1920x942) */
    p[o++] = s->touching ? 1 : 0; p[o++] = 0;
    put16(p + o, (uint16_t)clampi((int)(s->tx * 1919), 0, 1919)); o += 2;
    put16(p + o, (uint16_t)clampi((int)(s->ty * 941), 0, 941));   o += 2;
    memset(p + o, 0, 6); o += 6;      /* touch 2: sin usar */

    put64(p + o, now_us); o += 8;
    for (int i = 0; i < 3; i++) { putf(p + o, s->accel[i]); o += 4; }
    for (int i = 0; i < 3; i++) { putf(p + o, s->gyro[i]);  o += 4; }
    dsu_finish(p, o);

    for (int i = 0; i < MAX_CLIENTS; i++) {
        if (!clients[i].used) continue;
        sendto(g_sock, p, o, 0, (struct sockaddr *)&clients[i].addr, sizeof clients[i].addr);
    }
}

static void dsu_poll(uint64_t now_us)
{
    uint8_t buf[256];
    struct sockaddr_in from;
    socklen_t fl = sizeof from;
    ssize_t n;
    while ((n = recvfrom(g_sock, buf, sizeof buf, 0, (struct sockaddr *)&from, &fl)) > 0) {
        fl = sizeof from;
        if (n < 20 || memcmp(buf, "DSUC", 4) != 0) continue;
        uint32_t type;
        memcpy(&type, buf + 16, 4);
        uint8_t out[64];
        size_t o;
        if (type == 0x100000) {                       /* version del protocolo */
            o = dsu_begin(out, type);
            put16(out + o, DSU_VERSION); o += 2;
            dsu_finish(out, o);
            sendto(g_sock, out, o, 0, (struct sockaddr *)&from, sizeof from);
        } else if (type == 0x100001 && n >= 24) {     /* informacion de mandos */
            int32_t count;
            memcpy(&count, buf + 20, 4);
            for (int i = 0; i < count && i < 4 && 24 + i < n; i++) {
                o = dsu_begin(out, type);
                o = put_slot_info(out, o, buf[24 + i]);
                out[o++] = 0;
                dsu_finish(out, o);
                sendto(g_sock, out, o, 0, (struct sockaddr *)&from, sizeof from);
            }
        } else if (type == 0x100002) {                /* suscripcion a datos */
            int slot = -1;
            for (int i = 0; i < MAX_CLIENTS; i++) {
                if (clients[i].used && clients[i].addr.sin_addr.s_addr == from.sin_addr.s_addr &&
                    clients[i].addr.sin_port == from.sin_port) { slot = i; break; }
                if (!clients[i].used && slot < 0) slot = i;
            }
            if (slot >= 0) { clients[slot].addr = from; clients[slot].last_us = now_us; clients[slot].used = 1; }
        }
    }
}

static int make_dsu(void)
{
    crc32_init();
    int fd = socket(AF_INET, SOCK_DGRAM | SOCK_NONBLOCK, 0);
    if (fd < 0) { perror("socket DSU"); return -1; }
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons(DSU_PORT);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);      /* solo emuladores de este PC */
    if (bind(fd, (struct sockaddr *)&a, sizeof a) < 0) { perror("bind DSU (puerto 26760)"); close(fd); return -1; }
    return fd;
}

/* ------------------------------------------------ teclado virtual (escritorio) */

static const int kbd_keys[] = { KEY_LEFTMETA, KEY_VOLUMEUP, KEY_VOLUMEDOWN, KEY_MUTE, KEY_PLAYPAUSE,
                                KEY_NEXTSONG, KEY_PREVIOUSSONG, KEY_SYSRQ /* Impr Pant */ };

static int make_kbd(void)
{
    int fd = open("/dev/uinput", O_WRONLY | O_NONBLOCK);
    if (fd < 0) { perror("abrir /dev/uinput"); return -1; }
    ioctl(fd, UI_SET_EVBIT, EV_KEY);
    for (size_t i = 0; i < sizeof kbd_keys / sizeof kbd_keys[0]; i++)
        ioctl(fd, UI_SET_KEYBIT, kbd_keys[i]);
    if (ui_create(fd, "WUP GamePad Escritorio", 0x057e, 0x0343, 0) < 0) { close(fd); return -1; }
    return fd;
}

static const uint16_t mouse_btns[5] = { BTN_LEFT, BTN_RIGHT, BTN_MIDDLE, BTN_SIDE, BTN_EXTRA };
static int g_mbtn[5];
static double g_mx_acc, g_my_acc, g_wx_acc, g_wy_acc;

static int make_mouse(void)
{
    int fd = open("/dev/uinput", O_WRONLY | O_NONBLOCK);
    if (fd < 0) { perror("abrir /dev/uinput"); return -1; }
    ioctl(fd, UI_SET_EVBIT, EV_KEY);
    for (size_t i = 0; i < 5; i++) ioctl(fd, UI_SET_KEYBIT, mouse_btns[i]);
    ioctl(fd, UI_SET_EVBIT, EV_REL);
    ioctl(fd, UI_SET_RELBIT, REL_X);
    ioctl(fd, UI_SET_RELBIT, REL_Y);
    ioctl(fd, UI_SET_RELBIT, REL_WHEEL);
    ioctl(fd, UI_SET_RELBIT, REL_HWHEEL);
    if (ui_create(fd, "WUP GamePad Raton", 0x057e, 0x0344, 0) < 0) { close(fd); return -1; }
    return fd;
}

static double mouse_curve(float v)
{
    double a = fabs((double)v);
    double m = 0.35 * a + 0.65 * a * a;
    return v >= 0.0f ? m : -m;
}

void inputs_mouse_release(void)
{
    g_mx_acc = g_my_acc = g_wx_acc = g_wy_acc = 0.0;
    if (g_mouse < 0) return;
    ui_batch_t b = { .n = 0 };
    for (int i = 0; i < 5; i++) {
        if (g_mbtn[i]) {
            ui_push(&b, EV_KEY, mouse_btns[i], 0);
            g_mbtn[i] = 0;
        }
    }
    if (b.n) {
        ui_push(&b, EV_SYN, SYN_REPORT, 0);
        ui_flush(g_mouse, &b);
    }
}

void inputs_mouse_update(const pad_state_t *s, double dt)
{
    if (g_mouse < 0) return;
    if (dt < 0.001) dt = 0.001;
    if (dt > 0.05) dt = 0.05;

    ui_batch_t b = { .n = 0 };
    const double cursor_speed = 950.0;      /* px/s a tope */
    const double wheel_speed = 14.0;        /* pasos/s a tope */

    g_mx_acc += mouse_curve(s->lx) * cursor_speed * dt;
    g_my_acc += -mouse_curve(s->ly) * cursor_speed * dt;
    int dx = (int)g_mx_acc; g_mx_acc -= dx;
    int dy = (int)g_my_acc; g_my_acc -= dy;
    if (dx) ui_push(&b, EV_REL, REL_X, dx);
    if (dy) ui_push(&b, EV_REL, REL_Y, dy);

    g_wy_acc += mouse_curve(s->ry) * wheel_speed * dt;
    g_wx_acc += mouse_curve(s->rx) * wheel_speed * dt;
    int wy = (int)g_wy_acc; g_wy_acc -= wy;
    int wx = (int)g_wx_acc; g_wx_acc -= wx;
    if (wy) ui_push(&b, EV_REL, REL_WHEEL, wy);
    if (wx) ui_push(&b, EV_REL, REL_HWHEEL, wx);

    int want[5] = {
        (s->btn & (PB_A | PB_ZR)) != 0,
        (s->btn & (PB_B | PB_ZL)) != 0,
        (s->btn & PB_X) != 0,
        (s->btn & PB_L) != 0,
        (s->btn & PB_R) != 0,
    };
    for (int i = 0; i < 5; i++) {
        if (want[i] != g_mbtn[i]) {
            ui_push(&b, EV_KEY, mouse_btns[i], want[i]);
            g_mbtn[i] = want[i];
        }
    }
    if (b.n) {
        ui_push(&b, EV_SYN, SYN_REPORT, 0);
        ui_flush(g_mouse, &b);
    }
}

int inputs_enable_desktop(void)
{
    if (g_kbd < 0) g_kbd = make_kbd();
    if (g_mouse < 0) g_mouse = make_mouse();
    if (g_kbd >= 0) fprintf(stderr, "Teclado virtual de escritorio creado.\n");
    if (g_mouse >= 0) fprintf(stderr, "Raton virtual de escritorio creado.\n");
    return g_kbd >= 0 ? 0 : -1;
}

void inputs_key_tap(int code)
{
    if (g_kbd < 0) return;
    ui_batch_t b = { .n = 0 };
    ui_push(&b, EV_KEY, (uint16_t)code, 1); ui_push(&b, EV_SYN, SYN_REPORT, 0);
    ui_push(&b, EV_KEY, (uint16_t)code, 0); ui_push(&b, EV_SYN, SYN_REPORT, 0);
    ui_flush(g_kbd, &b);
}

/* ------------------------------------------------------------------- API */

int inputs_init(int abxy_letters, const char *touch_info, int enable_touch)
{
    g_letters = abxy_letters;
    rumble_init(&g_rumble, g_rumble_strength);
    g_pad = make_gamepad();
    g_touch = enable_touch ? make_touch(touch_info) : -1;
    g_sock = make_dsu();
    if (g_pad < 0 || (enable_touch && g_touch < 0))
        fprintf(stderr, "Sin acceso a /dev/uinput: instala la regla udev (config/99-wup-uinput.rules) y ejecuta 'sudo modprobe uinput'.\n");
    if (g_pad >= 0) fprintf(stderr, "Mando virtual creado.\n");
    if (g_touch >= 0) fprintf(stderr, "Tactil virtual creado.\n");
    if (g_sock >= 0) fprintf(stderr, "Servidor DSU (giroscopio) en 127.0.0.1:%d\n", DSU_PORT);
    return 0;
}

void inputs_set_abxy_letters(int abxy_letters)
{
    g_letters = abxy_letters ? 1 : 0;
}

void inputs_update_at(const pad_state_t *s, uint64_t now_us, int send_dsu)
{
    static uint64_t last_dsu_poll_us = 0;
    g_dsu_batt = dsu_battery_byte(s->battery, s->charging, s->plugged);
    emit_gamepad(s);
    emit_touch(s);
    if (g_sock >= 0) {
        if (last_dsu_poll_us == 0 || now_us - last_dsu_poll_us >= 33000ull) {
            last_dsu_poll_us = now_us;
            dsu_poll(now_us);
        }
        if (send_dsu) dsu_send_data(s, now_us);
    }
}

void inputs_update(const pad_state_t *s)
{
    inputs_update_at(s, mono_us(), 1);
}

void inputs_close(void)
{
    rumble_init(&g_rumble, g_rumble_strength);
    if (g_pad >= 0)   { ioctl(g_pad, UI_DEV_DESTROY);   close(g_pad); }
    if (g_touch >= 0) { ioctl(g_touch, UI_DEV_DESTROY); close(g_touch); }
    if (g_kbd >= 0)   { ioctl(g_kbd, UI_DEV_DESTROY);   close(g_kbd); }
    if (g_mouse >= 0) { inputs_mouse_release(); ioctl(g_mouse, UI_DEV_DESTROY); close(g_mouse); }
    if (g_sock >= 0)  close(g_sock);
    g_pad = g_touch = g_sock = g_kbd = g_mouse = -1;
}
