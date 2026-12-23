/* live_buf.h - v1.8.4: politica de arranque y reanudacion del audio en vivo (TwitchWii).
 *
 * Antes (v1.8.3):
 *   - el vivo arrancaba con START_BLK = 20 bloques (~0,85 s) de audio;
 *   - tras secarse el audio, el primer corte en vivo se reanudaba con RESUME_BLK = 46 bloques (~1,96 s), el segundo
 *     dentro de 90 s con 66 (~2,8 s) y recien el tercero con 88 (~3,75 s);
 *   - si el objetivo no llegaba, a los 4-7 s se reanudaba con solo 8 bloques (~0,34 s).
 * Con segmentos de 2 s que llegan "justo" (Wi-Fi de la Wii, borde del vivo tras un anuncio) eso daba cortes repetidos.
 *
 * Ahora, solo en vivo (VOD y clips siguen igual):
 *   - arranque con LB_LIVE_START_BLK bloques (~3,0 s), o antes si ya no queda nada por bajar (lista terminada) o si en
 *     LB_LIVE_START_WAIT_MS no llego el objetivo pero hay al menos START_BLK;
 *   - tras cualquier corte se reanuda con LB_LIVE_RESUME_BLK (~3,75 s, 2 segmentos);
 *   - el plazo de espera (7 s) nunca reanuda con menos de LB_LIVE_RESUME_MIN_BLK (~1,5 s); a los 8,5 s, antes de que el
 *     vigilante reabra el directo (audio parado 10 s), alcanza con ~0,85 s. Si ya no queda nada por bajar, como antes.
 * Sin memoria extra: solo decide cuantos bloques llenos hacen falta. */
#ifndef LIVE_BUF_H
#define LIVE_BUF_H

#define LB_LIVE_START_BLK       70    /* ~2,99 s */
#define LB_LIVE_START_WAIT_MS   5000
#define LB_LIVE_RESUME_BLK      88    /* ~3,75 s */
#define LB_LIVE_RESUME_MIN_BLK  36    /* ~1,54 s */
#define LB_LIVE_RESUME_WAIT_MS  7000
#define LB_LIVE_RESUME_WAIT_MIN_MS 4000
#define LB_LIVE_RESUME_LAST_MS  8500

/* bloques necesarios para arrancar (voice_on == 0). start_blk: el START_BLK de siempre; ended: no queda nada por bajar. */
static inline int lb_start_need(int live, int start_blk, int ended) {
    if (!live || ended) return start_blk;
    return LB_LIVE_START_BLK;
}
/* 1 = arrancar. waited_ms: desde el primer audio escrito. */
static inline int lb_start_ready(int live, int fb, int start_blk, int ended, unsigned waited_ms) {
    if (fb >= lb_start_need(live, start_blk, ended)) return fb > 0;
    if (live && !ended && fb >= start_blk && waited_ms >= LB_LIVE_START_WAIT_MS) return 1;
    return 0;
}
/* objetivo de reanudacion en vivo tras un corte. */
static inline int lb_resume_need(int live, int old_need) {
    return live ? LB_LIVE_RESUME_BLK : old_need;
}
/* 1 = reanudar tras un corte. resume_need: objetivo vigente; timeout_ms: plazo de siempre (RESUME_TIMEOUT_MS()). */
static inline int lb_resume_ready(int live, int fb, int resume_need, unsigned waited_ms, unsigned timeout_ms, int ended) {
    if (fb >= resume_need) return 1;
    if (!live) return fb >= 8 && waited_ms > timeout_ms;
    if (ended) return fb >= 8 && waited_ms > LB_LIVE_RESUME_WAIT_MIN_MS;
    /* origen lento: pasado el plazo alcanza con el minimo, nunca con 8 bloques */
    if (fb >= LB_LIVE_RESUME_MIN_BLK && waited_ms > LB_LIVE_RESUME_WAIT_MS) return 1;
    /* ultimo recurso antes del vigilante (reabre el directo si el audio queda parado 10 s): con >= 0,85 s */
    return fb >= 20 && waited_ms > LB_LIVE_RESUME_LAST_MS;
}

#endif
