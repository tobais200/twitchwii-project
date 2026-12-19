/*
 * wii_fx.h - Classic Wii streaming-channel menu polish:
 *   - Smooth focus/hover easing (6-7 frames, idle 0% CPU when settled)
 *   - Crisp screen fade transitions (~165 ms)
 *   - Classic Wii glossy glass sheen helper
 *   - Lightweight procedural Wii-style UI SFX on dedicated ASND voice 2
 *   - Brief auto-cleared Wiimote rumble pulse (~45 ms)
 *
 * Strictly inactive during video playback (SCR_WATCH) so stream audio/video
 * performance is 100% untouched.
 */
#ifndef WII_FX_H
#define WII_FX_H

#include <gctypes.h>

enum {
    WII_SFX_HOVER = 0,
    WII_SFX_CLICK,
    WII_SFX_BACK
};

void wii_fx_init(void);
void wii_fx_shutdown(void);
void wii_fx_set_watch(int in_watch);
void wii_fx_tick(void);

void wii_fx_play(int sfx);
void wii_fx_rumble(int ms);

void wii_fx_frame_begin(void);
u32  wii_fx_rect_id(int x, int y, int w, int h);
int  wii_fx_ease(u32 id, int active);       /* returns 0..255 eased focus/hover */
int  wii_fx_animating(void);                /* 1 while easing or transitioning */

void wii_fx_start_transition(void);
void wii_fx_draw_transition(void);

void wii_fx_gloss(int x, int y, int w, int h, int r, int a_top);

#endif
