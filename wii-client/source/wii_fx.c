/*
 * wii_fx.c - Classic Wii streaming-channel menu polish (SFX, rumble, easing,
 * screen transitions, glossy sheen). Inactive during SCR_WATCH.
 */
#include <math.h>
#include <string.h>
#include <gccore.h>
#include <asndlib.h>
#include <ogc/lwp_watchdog.h>
#include <wiiuse/wpad.h>
#include "wii_fx.h"
#include "gfx.h"

#define VOICE_UI_SFX   2
#define SFX_RATE       32000
#define HOVER_SAMPLES  896     /* 28 ms, 1792 bytes (multiple of 32) */
#define CLICK_SAMPLES  3520    /* 110 ms, 7040 bytes (multiple of 32) */
#define BACK_SAMPLES   3040    /* 95 ms, 6080 bytes (multiple of 32) */

static s16 sfx_hover[HOVER_SAMPLES] __attribute__((aligned(32)));
static s16 sfx_click[CLICK_SAMPLES] __attribute__((aligned(32)));
static s16 sfx_back[BACK_SAMPLES]   __attribute__((aligned(32)));

/* HOME menu chimes: 16 kHz, 8192 bytes each, in MEM2 (no MEM1 .bss) */
#define CHIME_RATE     16000
#define CHIME_SAMPLES  4096    /* 256 ms */
static s16 sfx_open[CHIME_SAMPLES]  __attribute__((section(".mem2bss.fx_open"), aligned(32)));
static s16 sfx_close[CHIME_SAMPLES] __attribute__((section(".mem2bss.fx_close"), aligned(32)));

static int fx_ready = 0;
static int fx_menu = 0, opt_rumble = 1, opt_vol = 7;   /* opt_vol: 0..10 */
static int fx_watch = 0;
static u64 last_hover_sfx_t = 0;

/* Auto-cleared Wiimote rumble */
static int rumble_on = 0;
static u64 rumble_until = 0;

/* Screen transition (~165 ms fade-in) */
#define TRANS_MS 165
static u64 trans_t0 = 0;

/* Smooth focus/hover ease slots */
#define EASE_SLOTS 32
typedef struct {
    u32   id;
    float t;
    u8    used;
    u8    seen;
    u8    was_active;
} ease_slot_t;

static ease_slot_t ease_tbl[EASE_SLOTS];
static u32 last_hover_id = 0;

static void rumble_stop_now(void) {
    if (rumble_on) {
        WPAD_Rumble(WPAD_CHAN_0, 0);
        rumble_on = 0;
    }
    rumble_until = 0;
}

static s16 clamp16(float v) {
    if (v > 32000.0f) return 32000;
    if (v < -32000.0f) return -32000;
    return (s16)v;
}

/* Three bell-like notes, 'gap' samples apart */
static void make_chime(s16 *out, const float *hz, int gap) {
    for (int i = 0; i < CHIME_SAMPLES; i++) {
        float s = 0.0f, tail = i > CHIME_SAMPLES - 480 ? (CHIME_SAMPLES - i) / 480.0f : 1.0f;
        for (int n = 0; n < 3; n++) {
            int k = i - n * gap;
            if (k < 0) continue;
            float t = (float)k / CHIME_RATE, atk = k < 48 ? k / 48.0f : 1.0f, w = 6.283185307f * hz[n] * t;
            s += atk * expf(-t * 17.0f) * (sinf(w) + 0.22f * sinf(w * 2.0f));
        }
        out[i] = clamp16(s * tail * 8200.0f);
    }
    DCFlushRange(out, CHIME_SAMPLES * sizeof(s16));
}

void wii_fx_init(void) {
    if (fx_ready) return;
    const float two_pi = 6.283185307f;

    /* 1. Hover tick: soft Wii-like upward marimba/bubble pop (920 -> 1260 Hz) */
    {
        float ph = 0.0f;
        for (int i = 0; i < HOVER_SAMPLES; i++) {
            float t = (float)i / (float)SFX_RATE;
            float u = (float)i / (float)HOVER_SAMPLES;
            float freq = 920.0f + 340.0f * u;
            ph += two_pi * freq / (float)SFX_RATE;
            float atk = i < 96 ? (float)i / 96.0f : 1.0f;
            float env = atk * expf(-t * 95.0f) * (1.0f - u * 0.25f);
            float s = sinf(ph) + 0.22f * sinf(ph * 2.0f);
            sfx_hover[i] = clamp16(s * env * 9500.0f);
        }
    }

    /* 2. Select / click chime: warm classic Wii confirmation tone (C6 + G6 + E6) */
    {
        for (int i = 0; i < CLICK_SAMPLES; i++) {
            float t = (float)i / (float)SFX_RATE;
            float atk = i < 128 ? (float)i / 128.0f : 1.0f;
            float env1 = atk * expf(-t * 28.0f);
            float env2 = atk * expf(-t * 36.0f);
            float s = sinf(two_pi * 1046.5f * t) * env1
                    + 0.35f * sinf(two_pi * 1568.0f * t) * env2
                    + 0.14f * sinf(two_pi * 1318.5f * t) * env2;
            sfx_click[i] = clamp16(s * 12000.0f);
        }
    }

    /* 3. Back / cancel tone: gentle descending Wii back glide (660 -> 415 Hz) */
    {
        float ph = 0.0f;
        for (int i = 0; i < BACK_SAMPLES; i++) {
            float t = (float)i / (float)SFX_RATE;
            float u = (float)i / (float)BACK_SAMPLES;
            float freq = 660.0f - 245.0f * u;
            ph += two_pi * freq / (float)SFX_RATE;
            float atk = i < 128 ? (float)i / 128.0f : 1.0f;
            float env = atk * expf(-t * 32.0f);
            float s = sinf(ph) + 0.15f * sinf(ph * 1.5f);
            sfx_back[i] = clamp16(s * env * 11500.0f);
        }
    }

    {
        static const float up[3] = { 783.99f, 1046.5f, 1567.98f }, dn[3] = { 1567.98f, 1046.5f, 783.99f };
        make_chime(sfx_open, up, 960);
        make_chime(sfx_close, dn, 880);
    }

    DCFlushRange(sfx_hover, sizeof(sfx_hover));
    DCFlushRange(sfx_click, sizeof(sfx_click));
    DCFlushRange(sfx_back,  sizeof(sfx_back));
    memset(ease_tbl, 0, sizeof(ease_tbl));
    fx_ready = 1;
}

void wii_fx_shutdown(void) {
    rumble_stop_now();
    if (fx_ready) {
        ASND_StopVoice(VOICE_UI_SFX);
        fx_ready = 0;
    }
    trans_t0 = 0;
}

void wii_fx_set_watch(int in_watch) {
    int nv = in_watch ? 1 : 0;
    if (nv == fx_watch) {
        if (nv && rumble_on) rumble_stop_now();
        return;
    }
    fx_watch = nv;
    if (fx_watch) {
        rumble_stop_now();
        if (fx_ready) ASND_StopVoice(VOICE_UI_SFX);
        trans_t0 = 0;
        memset(ease_tbl, 0, sizeof(ease_tbl));
        last_hover_id = 0;
    }
}

int wii_fx_set_menu(int on) {
    fx_menu = on ? 1 : 0;
    if (!on) rumble_stop_now();
    return fx_watch;
}
void wii_fx_set_rumble(int on) {
    opt_rumble = on ? 1 : 0;
    if (!opt_rumble) rumble_stop_now();
}
void wii_fx_set_volume(int v) {
    opt_vol = v < 0 ? 0 : v > 10 ? 10 : v;
    if (!opt_vol && fx_ready) ASND_StopVoice(VOICE_UI_SFX);
}
int  wii_fx_rumble_enabled(void) { return opt_rumble; }
int  wii_fx_volume(void) { return opt_vol; }
void wii_fx_rumble_stop(void) { rumble_stop_now(); }

void wii_fx_tick(void) {
    if (rumble_on) {
        if ((fx_watch && !fx_menu) || gettime() >= rumble_until) rumble_stop_now();
    }
}

void wii_fx_play(int sfx) {
    if (!fx_ready || !opt_vol || (fx_watch && !fx_menu)) return;
    /* Never interfere with video audio (voice 0) or intro music (voice 1); the HOME menu pauses both */
    if (!fx_menu && ASND_StatusVoice(0) != SND_UNUSED) return;
    if (!fx_menu && ASND_StatusVoice(1) != SND_UNUSED) return;

    u64 now = gettime();
    if (sfx == WII_SFX_HOVER) {
        if (last_hover_sfx_t && ticks_to_millisecs(now - last_hover_sfx_t) < 55) return;
        last_hover_sfx_t = now;
    }

    void *buf = NULL;
    int bytes = 0, vol = 110, rate = SFX_RATE;
    switch (sfx) {
    case WII_SFX_HOVER: buf = sfx_hover; bytes = (int)sizeof(sfx_hover); vol = 88;  break;
    case WII_SFX_CLICK: buf = sfx_click; bytes = (int)sizeof(sfx_click); vol = 138; break;
    case WII_SFX_BACK:  buf = sfx_back;  bytes = (int)sizeof(sfx_back);  vol = 122; break;
    case WII_SFX_OPEN:  buf = sfx_open;  bytes = (int)sizeof(sfx_open);  vol = 130; rate = CHIME_RATE; break;
    case WII_SFX_CLOSE: buf = sfx_close; bytes = (int)sizeof(sfx_close); vol = 130; rate = CHIME_RATE; break;
    default: return;
    }
    vol = vol * opt_vol / 7;                    /* 7 = nivel de fabrica */
    ASND_StopVoice(VOICE_UI_SFX);
    ASND_SetVoice(VOICE_UI_SFX, VOICE_MONO_16BIT, rate, 0, buf, bytes, vol, vol, NULL);
}

void wii_fx_rumble(int ms) {
    if (!opt_rumble || (fx_watch && !fx_menu)) return;
    if (ms < 20) ms = 20;
    if (ms > 80) ms = 80;
    rumble_until = gettime() + millisecs_to_ticks((u32)ms);
    if (!rumble_on) {
        rumble_on = 1;
        WPAD_Rumble(WPAD_CHAN_0, 1);
    }
}

void wii_fx_frame_begin(void) {
    if (fx_watch) return;
    for (int i = 0; i < EASE_SLOTS; i++) {
        if (!ease_tbl[i].used) continue;
        if (!ease_tbl[i].seen) {
            ease_tbl[i].t -= 0.20f;
            ease_tbl[i].was_active = 0;
            if (ease_tbl[i].t <= 0.001f) {
                ease_tbl[i].t = 0.0f;
                ease_tbl[i].used = 0;
            }
        }
        ease_tbl[i].seen = 0;
    }
}

u32 wii_fx_rect_id(int x, int y, int w, int h) {
    u32 hval = 2166136261u;
    int vals[4] = { x >> 2, y >> 2, w >> 2, h >> 2 };
    for (int i = 0; i < 4; i++) {
        hval ^= (u32)vals[i];
        hval *= 16777619u;
    }
    return hval ? hval : 1u;
}

int wii_fx_ease(u32 id, int active) {
    if (fx_watch) return active ? 255 : 0;
    if (!id) id = 1u;

    int idx = -1, free_idx = -1, lowest_idx = 0;
    float lowest_t = 2.0f;
    for (int i = 0; i < EASE_SLOTS; i++) {
        if (ease_tbl[i].used) {
            if (ease_tbl[i].id == id) { idx = i; break; }
            if (ease_tbl[i].t < lowest_t) { lowest_t = ease_tbl[i].t; lowest_idx = i; }
        } else if (free_idx < 0) {
            free_idx = i;
        }
    }
    if (idx < 0) {
        if (!active) return 0;
        idx = free_idx >= 0 ? free_idx : lowest_idx;
        ease_tbl[idx].id = id;
        ease_tbl[idx].t = 0.0f;
        ease_tbl[idx].used = 1;
        ease_tbl[idx].was_active = 0;
    }

    ease_slot_t *s = &ease_tbl[idx];
    s->seen = 1;
    if (active) {
        if (!s->was_active && id != last_hover_id) {
            last_hover_id = id;
            wii_fx_play(WII_SFX_HOVER);
        }
        s->t += 0.18f;
        if (s->t > 1.0f) s->t = 1.0f;
    } else {
        s->t -= 0.20f;
        if (s->t <= 0.001f) {
            s->t = 0.0f;
            s->used = 0;
            if (last_hover_id == id) last_hover_id = 0;
        }
    }
    s->was_active = active ? 1 : 0;

    float inv = 1.0f - s->t;
    int e = (int)((1.0f - inv * inv * inv) * 255.0f + 0.5f);
    if (e < 0) e = 0;
    if (e > 255) e = 255;
    return e;
}

int wii_fx_animating(void) {
    if (fx_watch) return 0;
    if (trans_t0) return 1;
    for (int i = 0; i < EASE_SLOTS; i++) {
        if (ease_tbl[i].used && ease_tbl[i].t > 0.01f && ease_tbl[i].t < 0.99f)
            return 1;
    }
    return 0;
}

void wii_fx_start_transition(void) {
    if (fx_watch) return;
    trans_t0 = gettime();
    /* Reset hover tracking on screen change so first focus doesn't stale-match */
    last_hover_id = 0;
}

void wii_fx_draw_transition(void) {
    if (fx_watch || !trans_t0) return;
    u32 ms = ticks_to_millisecs(gettime() - trans_t0);
    if (ms >= TRANS_MS) {
        trans_t0 = 0;
        return;
    }
    float u = 1.0f - (float)ms / (float)TRANS_MS;
    int a = (int)(170.0f * u * u + 0.5f);
    if (a > 0) gfx_rect_a(0, 0, SCR_W, SCR_H, 0x000000, a);
}

void wii_fx_gloss(int x, int y, int w, int h, int r, int a_top) {
    if (w <= 4 || h <= 4 || a_top <= 0) return;
    int pad = r > 2 ? r / 2 : 1;
    if (pad * 2 >= w - 2) pad = 1;
    int gh = h * 46 / 100;
    if (gh < 3) gh = 3;
    int gw = w - pad * 2;
    int gx = x + pad;
    int steps = gh < 8 ? gh : 8;
    for (int s = 0; s < steps; s++) {
        int y0 = y + 1 + (s * gh) / steps;
        int y1 = y + 1 + ((s + 1) * gh) / steps;
        if (y1 <= y0) continue;
        int a = (a_top * (steps - s)) / steps;
        if (a > 0) gfx_rect_a(gx, y0, gw, y1 - y0, 0xFFFFFF, a);
    }
    int rim = a_top + 14;
    if (rim > 90) rim = 90;
    gfx_rect_a(gx + 1, y + 1, gw > 2 ? gw - 2 : gw, 1, 0xFFFFFF, rim);
}
