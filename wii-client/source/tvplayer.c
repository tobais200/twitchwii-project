/*
 * tvplayer.c - reproductor de TV en vivo (HLS) para Wii:
 *   hilo de red    : libcurl (HTTP/HTTPS) baja la lista maestra, elige la variante
 *                    mas liviana, recarga la lista en vivo y baja segmentos MPEG-TS o fMP4 (Twitch)
 *                    o fMP4/CMAF (EXT-X-MAP + fragmentos moof/mdat, sin cifrado)
 *   hilo demux     : libavformat (mpegts o mov) lee los segmentos encadenados; el audio AAC
 *                    se decodifica aca mismo (libavcodec) -> 48 kHz estereo -> ASND
 *   hilo de video  : libavcodec H.264 -> cuadros YUV 4:2:0 reducidos a <= 640 px
 *                    con descarte adaptativo (B-frames / solo claves) si la CPU no da
 *   hilo principal : tp_picture() elige el cuadro segun el reloj del audio
 *
 * v1.3 (rendimiento, arreglos de KickWii del 29/11 portados):
 *   - hilo de video a prioridad 52 (antes 40, por debajo del chat a 44); tp_guard restaura 52.
 *   - store_frame no bloquea mas de 400 ms: descarta el cuadro listo mas viejo.
 *   - tp_picture toma mtx y, si el reloj del audio se para > 700 ms, muestra con reloj de pared.
 *   - bajada a 160p: ventana de 8 s (antes 12), > 40% descartados o < 4 cuadros/s mostrados,
 *     o 2 saltos al vivo en 1 min; despues se queda en 160p (lowq) aunque se renueve la lista.
 *   - timeouts por pedido (lista 12 s, segmento 25 s, < 4 KB/s en 8 s), lista congelada o
 *     3 segmentos fallidos -> volver a la maestra, y vigilante: pedido sin datos 12 s -> cortar
 *     sockets; sin segmentos 20 s, audio parado 10 s o no arranca en 35 s -> reabrir.
 *   - pick_variant lee FRAME-RATE (a igual alto <= 30 fps; 60 fps pierde contra 30 fps >= 240p)
 *   - skip_loop_filter tambien en 360p/270p.
 *   - REOPEN_SEGS 30 -> 90 y diferido si los buffers estan bajos (ver comentario abajo).
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <malloc.h>
#include <unistd.h>
#include <math.h>
#include <gccore.h>
#include <ogc/lwp.h>
#include <ogc/mutex.h>
#include <ogc/lwp_watchdog.h>
#include <asndlib.h>
#include <curl/curl.h>
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libswresample/swresample.h>
#include <libavutil/opt.h>
#include <libavutil/channel_layout.h>
#include "aud_conv.h"
#include "live_buf.h"
#include "tv.h"
#include "mem2.h"
#include "guard.h"
#include <sys/socket.h>
#include "dlog.h"

/* ------------------------------------------------------------------ audio */
static inline u64 rd_u64(const volatile u64 *p) { u32 l = IRQ_Disable(); u64 v = *p; IRQ_Restore(l); return v; }
static inline void wr_u64(volatile u64 *p, u64 v) { u32 l = IRQ_Disable(); *p = v; IRQ_Restore(l); }
#ifdef RING_MEM1   /* solo medicion: el anillo de la v1.5 (64 bloques en MEM1) para comparar la memoria libre */
#define NBLK      64
#else
#define NBLK      256                     /* v1.8.7: 10,9 s de audio en MEM2 (antes 128 = 5,5 s) */
#endif
#define BLKFR     2048                    /* 42.7 ms por bloque */
#define BLKBYTES  (BLKFR * 4)
#define START_BLK 20                      /* ~0.85 s antes de empezar */
static volatile u64 first_pcm_t = 0;            /* v1.8.4: primer audio escrito (arranque del vivo) */
enum { B_FREE = 0, B_FULL, B_QUEUED };
static short *blk[NBLK];
static double blk_pts[NBLK];
static volatile int blk_state[NBLK];
static volatile int play_next = 0, voice_on = 0, starved = 0;
static volatile int n_starve = 0;   /* v1.8.1: cortes de audio (lo lee el hilo de red para bajar a 160p si se repiten) */
static volatile u64 starve_t = 0;
static int wr_blk = 0, wr_fill = 0;
static volatile double clk_pts = 0;
static volatile u64 clk_t0 = 0;
static volatile int clk_valid = 0;
static int volume = 220;
static volatile float alevel = 0;
static volatile int blk_peak[NBLK];
/* v1.6 r21: colchon en vivo sin cambiar el tono del contenido. El fin de un anuncio de Twitch deja un hueco de ~3-6 s en la lista
   (no se publica nada hasta el primer segmento del vivo); en r20 se tapaba con varispeed (ASND_ChangePitchVoice a 0,933x en el
   anuncio y 0,96x en el vivo despues: -1,19 y -0,71 semitonos, escalones sin rampa, Ronda 23). Ahora:
   - el vivo empieza ~13 s detras del borde (LIVE_START_S, antes 3 segmentos = ~6 s) y la cola guarda hasta 7 segmentos (v1.8.4, antes 5): el hueco
     del fin del anuncio sale del colchon que ya hay;
   - durante un anuncio (y solo con el audio del anuncio: blk/dmx_ad) el colchon que se gasto se recupera estirando el TIEMPO del
     audio a TEMPO_AD con WSOLA (mismo tono: el DSP sigue a 48000 Hz), con rampa de TEMPO_RAMP por segundo y histeresis
     (entra con menos de CUSH_LOW s, sale con CUSH_HIGH s o mas, >= 4 s por estado). El contenido del canal va siempre a 1x: al
     terminar el anuncio el estirador se vacia en el borde (sin rampa, porque ahi ya hay un corte de imagen);
   - el reloj del video sigue el tempo del bloque que suena (blk_tempo), asi el video del anuncio va igual de lento y no se desfasa.
   En VOD siempre 1x. */
#define TEMPO_AD    0.92f
#define TEMPO_AD_LOW 0.88f              /* con poco colchon (< CUSH_DEEP s, histeresis hasta CUSH_DEEP_OFF): un anuncio de 30 s gana ~4 s */
#define CUSH_DEEP   8.0
#define CUSH_DEEP_OFF 10.0
#define TEMPO_RAMP  0.02f               /* por segundo de audio: 1 -> 0,92 en 4 s */
#define CUSH_LOW    10.5                /* s de colchon (anillo + cola + segmentos publicados sin bajar) */
#define CUSH_HIGH   12.5
/* r22 (Ronda 25 nota 1): el colchon que se pierde en cada fin de anuncio (hueco de publicacion ~5 s - lo ganado estirando el anuncio)
   no se recuperaba nunca (contenido siempre 1x): 9,4 -> 7,4 -> 5,4 s en dos cortes. Ahora el contenido tambien se estira, pero
   suave y sin cambiar el tono (mismo WSOLA, TEMPO_REC = 0,975: 1 s de colchon cada 40 s), con la misma rampa, el mismo estado unico
   con >= 4 s y histeresis sobre el minimo movil del colchon: entra con < CUSH_REC_ON, sale con >= CUSH_REC_OFF (el minimo del
   diente de sierra de un vivo recien abierto es ~9,4 s; 9,6 s de minimo = ~11 s de colchon medio). Si en 90 s estirando el colchon
   no sube 0,5 s (la lista no deja atrasarse mas) se deja de intentar 120 s. */
#define TEMPO_REC   0.975f
/* r23 (Ronda 26 nota 3): tras un preroll real en vivo el colchon queda en 5,4-7,4 s y 0,975 tarda ~4 min en subirlo a 9,4 s. Con el colchon
   muy bajo el recupero es mas fuerte (TEMPO_REC2 = 0,95, mismo WSOLA y misma rampa: ~1 s cada 20 s) hasta CUSH_STRONG_OFF; despues vuelve
   a 0,975. Es un cambio de velocidad dentro del mismo estado (>= 4 s entre cambios, rampa de 0,02 por segundo: sin saltos ni cambio de tono). */
#define TEMPO_REC2  0.95f
#define CUSH_STRONG_ON  7.0
#define CUSH_STRONG_OFF 8.0
#define CUSH_REC_ON  8.6
#define CUSH_REC_OFF 9.6
#define LIVE_START_S 13.0               /* empezar el vivo con >= 13 s de segmentos por delante (si la lista los tiene; v1.8.4, antes ~11 s) */
static volatile float blk_tempo[NBLK];
static volatile float clk_tempo = 1.0f;
static float wr_tempo = 1.0f;           /* tempo del audio que se esta escribiendo (hilo de demux) */
static volatile double aud_wr_pts = -1; /* r21: PTS (fin) del ultimo audio escrito en el anillo: hasta donde llega el audio en cola */
static volatile u8 blk_ad[NBLK];
static volatile int dmx_ad = 0, net_ad = 0;
static volatile double sq_dur = 0, net_ahead_s = 0;   /* r21: segundos en la cola de segmentos / publicados y todavia sin bajar */
static double net_dur_next = 0;
static volatile u32 ts_out_blk = 0, ts_iters = 0, ts_us = 0, ts_us_max = 0;   /* estadistica del estirador */
#ifdef HOME_DEMO
static int t_sinvel = 0;   /* solo pruebas: "prueba-sinvel.txt" = 1 -> sin estirar anuncios y empezando a 3 segmentos (r19/r20 sin velocidad) */
#define SINVEL t_sinvel
#else
#define SINVEL 0
#endif

/* ------------------------------------------------------------------ estado */
static volatile int pstate = TP_IDLE, abort_req = 0, net_eof = 0;
static int cur_vmode = VM_AUTO;
static char perr[256] = "", pstatus[96] = "";
static char purl[8192];
static int vod_mode;static volatile int playlist_complete;
void tp_set_vod(int vod){vod_mode=vod;}
/* interfaz nueva: pausa (vivo y VOD), volver al vivo, y en VOD/clip buscar en toda la duracion.
   Sin DVR: en pausa los hilos se frenan y solo queda lo que ya estaba en las colas (unos segundos);
   buscar reinicia los hilos desde el segmento que contiene el punto pedido (VOD) o descarta hasta
   ese punto (clip MP4), asi que no depende de la memoria. */
static volatile int paused = 0, pause_seen = 0;
static double pause_clk = 0; static int pause_clk_ok = 0;
static u64 pause_t0 = 0; static volatile u64 unpause_t = 0;
static double live_delay = 0;                 /* segundos detras del vivo (acumulado en pausa) */
static volatile double seek_target = -1;      /* VOD: punto pedido (lo toma el hilo de red al empezar) */
static volatile double seek_disp = -1;        /* lo que muestra la barra mientras se busca */
static volatile double seek_base = 0, skip_rel = 0;   /* posicion del primer paquete y cuanto descartar */
static volatile double pts_first = 0; static volatile int pts_first_ok = 0;
static volatile double vod_total = 0;
static double seg_dur[16384];
static lwp_t th_net = LWP_THREAD_NULL, th_dmx = LWP_THREAD_NULL, th_vid = LWP_THREAD_NULL;
static mutex_t mtx;
static volatile long long net_bytes = 0;
static volatile int has_audio = 0, has_video = 0, stream_w = 0, stream_h = 0;
static volatile int nframes = 0, ndropped = 0, nshown = 0;
#ifdef HOME_DEMO
/* solo pruebas en Dolphin: medicion de tirones (ventanas de 5 s; tp_pstat() las lee y reinicia) */
static volatile int ps_starve = 0, ps_seg_n = 0, ps_seg_max = 0, ps_seg_slow = 0, ps_vq_min = 9999, ps_aud_min = 9999, ps_sq_min = 9999;
static int ps_disc = 0, ps_gap100 = 0, ps_gap200 = 0, ps_gapmax = 0, ps_late100 = 0, ps_latemax = 0, ps_call50 = 0, ps_callmax = 0, ps_shown = 0, ps_dup = 0;
static u64 ps_last_show = 0, ps_last_call = 0;
static volatile int ps_reset_req = 0;   /* r19: buscar en un VOD reinicia la ventana de estadisticas (antes el hueco de la busqueda salia como "max 37187 ms") */
static volatile int ps_dec_max = 0, ps_dec_slow = 0, ps_store_wait = 0, ps_store_max = 0;
static volatile u32 ps_list_max = 0, ps_drop_hidden = 0;   /* r20: lista mas lenta de la ventana; cuadros descartados con un menu tapando el video */
#endif
#ifdef HOME_DEMO
static volatile const char *dbg_dmx = "", *dbg_net = "", *dbg_vid = "";
#define DW(v, str) do { dbg_##v = (str); } while (0)
#define DWS(v) ((const char *)dbg_##v)
#else
#define DW(v, str) do { } while (0)
#define DWS(v) "-"
#endif
static volatile double vshown_pts = 0; static volatile int vshown_ok = 0;   /* v1.6: PTS del ultimo cuadro mostrado (chat de VOD) */
static volatile double vdec_pts = -1;   /* r22: PTS del ultimo paquete de video que tomo el decodificador (para tp_video_lag_ms) */
static volatile u64 tl_jump_t = 0;   /* v1.6: ultimo salto de linea de tiempo (anuncio/empalme): no medir la CPU justo despues */
static volatile int wait_pic = 0;   /* abriendo / buscando: todavia no se mostro un cuadro nuevo */
static u64 wait_t = 0;               /* cuando empezo esa espera */
volatile u32 tp_dec_us = 0;
static double fps_val = 0;
static int fps_cnt = 0; static u64 fps_t = 0;
static char variant_info[64] = "";
static int sd_stream = 1;
/* Twitch: limite de variante y refresco del token */
static int lim_h = 0;                 /* 0 = sin limite (comportamiento TV Gratis) */
static char refresh_api[200] = "";
static char fallback_url[4096] = "";   /* variante mas liviana (160p) para bajar si la red no da */
static int cur_h = 0, fallback_h = 0;
static volatile int n_refresh = 0, n_downgrade = 0;
static long last_code = 0;
static volatile int force_refresh = 0;
static volatile u64 last_pic_call = 0;  /* la UI esta mostrando video (no hay un menu abierto) */
void tp_force_refresh(void) { force_refresh = 1; }   /* pruebas: simula token vencido */
static volatile int force_reinit = 0;
void tp_force_reinit(void) { force_reinit = 1; }     /* pruebas: simula un init fMP4 distinto (anuncio) */
/* v1.3: estado del vigilante (como KickWii) */
static volatile u64 last_seg_t = 0, last_rx_t = 0, xfer_t0 = 0, play_t0 = 0;
static volatile long xfer_tmo = 0;
static volatile int lowq = 0;          /* 1 = ir directo a 160p (tras bajar por red/CPU o 2 reinicios) */
static u64 last_clk_move = 0, restart_ok_t = 0;
static double last_clk_val = -1;
static int restart_streak = 0;
static int wd_phase = 0, n_restart = 0; static u64 wd_t = 0, last_show_t = 0;

/* ------------------------------------------------------------------ cola de segmentos */
typedef struct seg { unsigned char *d; int n; int ad; double dur; struct seg *next; } seg_t;   /* r20: ad = segmento de anuncio */   /* n == 0: marca "nuevo init fMP4" */
static volatile int reopen_req = 0;     /* el demuxer tiene que reabrirse (cambio el init fMP4, p. ej. anuncio) */
/* v1.3: antes 30 (~60 s). El reabrir existe por una fuga real (ver net_thread_body: el indice del
   demuxer mov crece sin limite en vivo fMP4, MEM2 bajaba 0,4-1 MB/min), asi que no se quita. La
   reapertura es barata (mismo init: se conservan los decodificadores de audio y video y los PTS
   siguen por tfdt), pero corta la lectura del demuxer un momento: con el colchon en cero (360p al
   limite de la CPU) puede verse como un microcorte. Ahora cada ~3 min (<= ~3 MB de indice) y solo
   cuando hay colchon (audio >= 0,5 s y video en cola); si no, se posterga hasta REOPEN_SEGS_MAX. */
/* r19: 90 -> 45 (~90 s): el indice crece con av_fast_realloc de a ~6% y cada vez que no entra en su lugar se muda al tope del
   heap; en el soak de 9 min MEM2 bajaba ~2,4 MB en los primeros ~3 min (hasta la primera reapertura) y despues quedaba plano.
   Con el anillo de audio de 5,5 s y 8 cuadros la reapertura (solo con colchon) ya no se nota. */
#define REOPEN_SEGS 45                     /* ~90 s con segmentos de 2 s (Twitch) */
#define REOPEN_SEGS_MAX 60                 /* tope si los buffers nunca se llenan */
static int segs_since_init = 0;
static volatile int n_soft_reopen = 0;
static volatile int vgen = 0;           /* generacion de parametros de video (cambia al reabrir) */
static seg_t *sq_head = NULL, *sq_tail = NULL;

/* v1.6 r19: buffers de segmento reciclados. Cada segmento (200 KB-1 MB) se pedia con malloc(Content-Length) y se liberaba al
   consumirlo; entre medio quedaban paquetes de video, indices del demuxer y listas (bloques chicos de vida larga) y el heap se
   fragmentaba: tras el primer anuncio/parada MEM1 se llenaba, el heap seguia en MEM2 y heap_free crecia 0,8 -> 6 MB mientras
   mem2_libre bajaba 25,6 -> 20,1 MB en 200 s (huecos que ningun segmento nuevo podia usar). Ahora los buffers de segmento (e init)
   vuelven a una lista y se reusan (el mas chico que alcance); solo se piden nuevos si ninguno alcanza. Se liberan al parar. */
#define SP_HDR 32
#define SP_KEEP 8   /* v1.8.4: la cola en vivo guarda hasta 7 segmentos (antes 5) */
#define SQ_LIVE_MAX 7
#define SQ_LIVE_BYTES (10 * 1024 * 1024)   /* tope de bytes de la cola en vivo (antes 8 MB) */
#define SP_MIN (256 * 1024)
#define SP_GRAN (64 * 1024)
static unsigned char *sp_fl[SP_KEEP]; static int sp_nf = 0;
static mutex_t sp_mtx;
static volatile u32 sp_new = 0, sp_reuse = 0, sp_kb = 0;
static size_t sp_cap(const unsigned char *d) { return *(const u32 *)(d - SP_HDR); }
static unsigned char *sp_alloc(size_t need) {
    size_t cap = need < SP_MIN ? SP_MIN : (need + SP_GRAN - 1) / SP_GRAN * SP_GRAN;
    int i, best = -1; unsigned char *d = NULL;
    LWP_MutexLock(sp_mtx);
    for (i = 0; i < sp_nf; i++) if (sp_cap(sp_fl[i]) >= need && (best < 0 || sp_cap(sp_fl[i]) < sp_cap(sp_fl[best]))) best = i;
    if (best >= 0) { d = sp_fl[best]; sp_fl[best] = sp_fl[--sp_nf]; sp_reuse++; }
    LWP_MutexUnlock(sp_mtx);
    if (d) return d;
    unsigned char *b = memalign(32, cap + SP_HDR);
    if (!b) return NULL;
    *(u32 *)b = (u32)cap; sp_new++; sp_kb += cap / 1024;
    return b + SP_HDR;
}
static void sp_free(unsigned char *d) {
    unsigned char *victim = d; int i, sm = 0;
    if (!d) return;
    LWP_MutexLock(sp_mtx);
    if (sp_nf < SP_KEEP) { sp_fl[sp_nf++] = d; victim = NULL; }
    else {   /* lista llena: se queda el mas grande */
        for (i = 1; i < sp_nf; i++) if (sp_cap(sp_fl[i]) < sp_cap(sp_fl[sm])) sm = i;
        if (sp_cap(sp_fl[sm]) < sp_cap(d)) { victim = sp_fl[sm]; sp_fl[sm] = d; }
    }
    LWP_MutexUnlock(sp_mtx);
    if (victim) { sp_kb -= sp_cap(victim) / 1024; free(victim - SP_HDR); }
}
static void sp_drain(void) {
    LWP_MutexLock(sp_mtx);
    while (sp_nf > 0) { unsigned char *d = sp_fl[--sp_nf]; sp_kb -= sp_cap(d) / 1024; free(d - SP_HDR); }
    LWP_MutexUnlock(sp_mtx);
}
static volatile int sq_bytes = 0, sq_count = 0;
static seg_t *rd_seg = NULL; static int rd_pos = 0;

static void sq_push(unsigned char *d, int n) {
    seg_t *s = malloc(sizeof(seg_t));
    if (!s) { sp_free(d); return; }
    s->d = d; s->n = n; s->ad = net_ad; s->dur = net_dur_next; net_dur_next = 0; s->next = NULL;
    LWP_MutexLock(mtx);
    if (sq_tail) sq_tail->next = s; else sq_head = s;
    sq_tail = s; sq_bytes += n; sq_count++; sq_dur += s->dur;
    LWP_MutexUnlock(mtx);
}
static seg_t *sq_pop(void) {
    seg_t *s;
    LWP_MutexLock(mtx);
    s = sq_head;
    if (s) { sq_head = s->next; if (!sq_head) sq_tail = NULL; sq_bytes -= s->n; sq_count--; sq_dur -= s->dur; if (!sq_head) sq_dur = 0; }
    LWP_MutexUnlock(mtx);
    return s;
}
static void sq_clear(void) {
    seg_t *s;
    net_ahead_s = 0;
    while ((s = sq_pop())) { sp_free(s->d); free(s); }
    if (rd_seg) { sp_free(rd_seg->d); free(rd_seg); rd_seg = NULL; }
    rd_pos = 0;
}

/* v1.8.4 r2: en vivo, antes de encolar una tanda (marcador + init + segmento, o segmento solo) esperar mientras la cola
   no este vacia y agregar la tanda pasaria el tope de 7 entradas / 10 MB. Antes se miraba solo antes de bajar el segmento,
   y una vuelta podia meter marcador + init + segmento y pasar el tope. Con la cola vacia se encola igual, asi una tanda
   mas grande que el tope nunca traba la descarga. En VOD y en las pruebas sin velocidad no cambia nada. */
static void sq_wait_room(int add_n, int add_bytes) {
    if (vod_mode || SINVEL) return;
    while (!abort_req && sq_count > 0 && (sq_count + add_n > SQ_LIVE_MAX || sq_bytes + add_bytes > SQ_LIVE_BYTES)) usleep(20000);
}
/* ------------------------------------------------------------------ cola de paquetes de video */
#define VQ_MAX 900
static AVPacket *vq[VQ_MAX];
static volatile int vq_r = 0, vq_w = 0, vq_bytes = 0;
static int vq_needkey = 0;
static AVCodecParameters *vpar = NULL;
static AVRational vtb;
static int vq_count(void) { return (vq_w - vq_r + VQ_MAX) % VQ_MAX; }

/* ------------------------------------------------------------------ cuadros de salida */
#define NPIC 8   /* v1.6: 4 -> 8 (y en MEM2): amortigua los picos de CPU del demux/red sin que el video se quede sin cuadros */
#define PIC_MAXW 640
#define PIC_MAXH 480
enum { P_FREE = 0, P_WRITING, P_READY, P_CUR };
static tv_pic_t pics[NPIC];
static volatile int pic_state[NPIC];
static int cur_pic = -1;
static double anchor_pts = 0; static u64 anchor_t = 0; static int anchor_ok = 0;

/* ================================================================== DSP */
static int full_blocks(void);
#define RESUME_BLK 46
#define RESUME_BLK_BIG 88                 /* ~3,75 s (2 segmentos de 2 s) */
#define RESUME_BLK_MID 66                 /* r20: ~2,8 s (segundo corte en vivo dentro de 90 s) */
static int resume_need = RESUME_BLK;
static u64 starve_hist[3]; static int starve_hi = 0;
/* v1.6: en vivo pegado al borde (despues de un anuncio, o con un canal de mucho movimiento) el siguiente segmento llega "justo": con
   ~2 s de colchon el audio se secaba cada 15-25 s (parones de 0,7 s con la cola de video en 0). En vivo, al secarse el audio se
   reconstruye un colchon de ~3,75 s (2 segmentos) antes de reanudar: un solo corte y despues sin cortes. En VOD (segmentos de 10 s,
   la espera es la bajada) se reanuda con 46 bloques y solo se pasa al colchon grande si se vuelve a secar dentro de 90 s. */
static void starve_note(void) {
    u64 now = gettime(); int i, n = 0;
    for (i = 0; i < 3; i++) if (starve_hist[i] && ticks_to_millisecs(now - starve_hist[i]) < 90000) n++;
    starve_hist[starve_hi] = now; starve_hi = (starve_hi + 1) % 3;
    /* r20: en vivo el primer corte se reanuda con RESUME_BLK (r21: sin recupero a 0,96x; tras un corte de red el borde sigue avanzando y el
       colchon se rellena solo con los segmentos atrasados); si vuelve a secarse en 90 s, con
       RESUME_BLK_MID. En VOD como antes (46 y despues 88). */
    if (vod_mode) resume_need = n >= 1 ? RESUME_BLK_BIG : RESUME_BLK;
    else if (SINVEL) resume_need = RESUME_BLK_BIG;
    else resume_need = n >= 2 ? RESUME_BLK_BIG : n >= 1 ? RESUME_BLK_MID : RESUME_BLK;   /* v1.8.1: 3er corte en 90 s -> 3,75 s de colchon (antes 2,8 s para siempre: un corte cada ~20 s con la red justa) */
    if (!vod_mode && !SINVEL) resume_need = lb_resume_need(1, resume_need);   /* v1.8.4: en vivo siempre ~3,75 s desde el primer corte */
}
#define RESUME_TIMEOUT_MS() (resume_need > RESUME_BLK ? 7000 : 4000)
static void voice_cb(s32 v) {
    int k = play_next;
    (void)v;
    if (!voice_on) return;
    /* v1.6: tras quedarse sin audio no se retoma con el primer bloque que llegue (eso volvia a secarse enseguida, un
       tiron por segmento): se espera el colchon de RESUME_BLK o, si el origen no entrega, 4 s con al menos 8 bloques */
    if (starved) {
        int fb = full_blocks();
        if (!lb_resume_ready(!vod_mode && !SINVEL, fb, resume_need, (unsigned)ticks_to_millisecs(gettime() - rd_u64(&starve_t)), RESUME_TIMEOUT_MS(), net_eof)) return;   /* v1.8.4 */
    }
    if (blk_state[k] == B_FULL) {
        if (ASND_AddVoice(0, blk[k], BLKBYTES) == SND_OK) {
            int prev = (k + NBLK - 1) % NBLK, done = (k + NBLK - 2) % NBLK;
            blk_state[k] = B_QUEUED;
            if (blk_state[done] == B_QUEUED) blk_state[done] = B_FREE;
            { u32 l = IRQ_Disable(); clk_pts = blk_pts[prev]; clk_tempo = blk_tempo[prev]; clk_t0 = gettime(); clk_valid = 1; IRQ_Restore(l); }
            alevel = blk_peak[prev] / 32768.0f;
            play_next = (k + 1) % NBLK;
            starved = 0;
        }
    } else {
#ifdef HOME_DEMO
        if (!starved) ps_starve++;
#endif
        if (!starved) { wr_u64(&starve_t, gettime()); starve_note(); if (!paused) n_starve++; }
        starved = 1;
    }
}

static void voice_start(void) {
    int k = play_next;
    if (blk_state[k] != B_FULL) return;
    blk_state[k] = B_QUEUED;
    play_next = (k + 1) % NBLK;
    starved = 0;
    voice_on = 1;
    { u32 l = IRQ_Disable(); clk_pts = blk_pts[k]; clk_tempo = blk_tempo[k]; clk_t0 = gettime(); clk_valid = 1; IRQ_Restore(l); }
    ASND_SetVoice(0, VOICE_STEREO_16BIT, 48000, 0, blk[k], BLKBYTES, volume, volume, voice_cb);
}

static void ts_reset(void);
static void voice_reset(void) {
    int i;
    ts_reset();
    voice_on = 0;
    ASND_StopVoice(0);
    for (i = 0; i < NBLK; i++) blk_state[i] = B_FREE;
    play_next = 0; wr_blk = 0; wr_fill = 0; starved = 0; clk_valid = 0; alevel = 0;
    memset(starve_hist, 0, sizeof starve_hist); starve_hi = 0; resume_need = RESUME_BLK;
    clk_tempo = 1.0f; wr_tempo = 1.0f; aud_wr_pts = -1; dmx_ad = 0;
    wr_u64(&first_pcm_t, 0);
}

static int full_blocks(void) {
    int i, n = 0;
    for (i = 0; i < NBLK; i++) if (blk_state[i] == B_FULL) n++;
    return n;
}

static double tp_clock(int *valid) {
    if (paused) { *valid = pause_clk_ok; return pause_clk; }
    if (has_audio) {
        if (!clk_valid) { *valid = 0; return 0; }
        u64 c0; double cp;
        { u32 l = IRQ_Disable(); c0 = clk_t0; cp = clk_pts; IRQ_Restore(l); }   /* v1.8.7 r3: clk_t0/clk_pts los escribe la interrupcion de audio */
        double e = ticks_to_microsecs(gettime() - c0) / 1e6 * clk_tempo;   /* r21: bloque estirado a 0,92 -> el reloj avanza 0,92 s por segundo */
        if (e > BLKFR / 48000.0 * 1.5) e = BLKFR / 48000.0 * 1.5;
        *valid = 1;
        return cp + e;
    }
    if (!anchor_ok) { *valid = 0; return 0; }
    *valid = 1;
    u64 a0; double ap;
    { u32 l = IRQ_Disable(); a0 = anchor_t; ap = anchor_pts; IRQ_Restore(l); }
    return ap + ticks_to_microsecs(gettime() - a0) / 1e6;
}

void tp_init(void) {
    int i;
    ASND_Init();
    ASND_Pause(0);
    LWP_MutexInit(&mtx, false);
    LWP_MutexInit(&sp_mtx, false);
    {   /* v1.6: el anillo de audio (NBLK x 8 KB = 1 MB) va a MEM2 (un solo bloque, el DSP lo lee igual); antes ocupaba MEM1 */
        #ifdef RING_MEM1
        unsigned char *ab = NULL;
#else
        unsigned char *ab = twitchwii_mem2_alloc((u32)BLKBYTES * NBLK, 32);
#endif
        for (i = 0; i < NBLK; i++) {
            if (ab) blk[i] = (short *)(ab + (size_t)BLKBYTES * i);
            else { blk[i] = memalign(32, BLKBYTES); memset(blk[i], 0, BLKBYTES); }
        }
        dlog("tvplayer: anillo de audio %d KB en %s", NBLK * BLKBYTES / 1024, ab ? "MEM2" : "MEM1");
    }
    {   /* v1.6: los cuadros decodificados van a MEM2 (un solo bloque); si no hay, a MEM1 como antes */
        const u32 per = PIC_MAXW * PIC_MAXH + 2 * (PIC_MAXW * PIC_MAXH / 4);
        unsigned char *m2 = twitchwii_mem2_alloc(per * NPIC, 32);
        for (i = 0; i < NPIC; i++) {
            if (m2) {
                pics[i].y = m2 + (size_t)per * i;
                pics[i].u = pics[i].y + PIC_MAXW * PIC_MAXH;
                pics[i].v = pics[i].u + PIC_MAXW * PIC_MAXH / 4;
            } else {
                pics[i].y = memalign(32, PIC_MAXW * PIC_MAXH);
                pics[i].u = memalign(32, PIC_MAXW * PIC_MAXH / 4);
                pics[i].v = memalign(32, PIC_MAXW * PIC_MAXH / 4);
            }
            pic_state[i] = P_FREE;
        }
        dlog("tvplayer: %d cuadros en %s", NPIC, m2 ? "MEM2" : "MEM1");
    }
    av_log_set_level(AV_LOG_QUIET);
}

/* v1.6: tras quedarse sin audio, antes se reanudaba con 8 bloques (0,34 s) y, como el siguiente segmento tarda ~2 s en
   llegar, el audio volvia a secarse en cada segmento (un tiron cada ~2 s para siempre). Ahora se reanuda con ~2 s de
   colchon (RESUME_BLK) o, si el origen no entrega, a los 4 s con lo que haya. Solo corre en el hilo de demux. */
static void audio_resume_check(void) {
    if (!voice_on || !starved) return;
    int fb = full_blocks();
    if (lb_resume_ready(!vod_mode && !SINVEL, fb, resume_need, (unsigned)ticks_to_millisecs(gettime() - rd_u64(&starve_t)), RESUME_TIMEOUT_MS(), net_eof)) {   /* v1.8.4 */
        int i2;
#ifdef HOME_DEMO
        dlog("audio: se reanuda con %d bloques (objetivo %d) tras %u ms sin audio", fb, resume_need, (unsigned)ticks_to_millisecs(gettime() - rd_u64(&starve_t)));
#endif
        u32 lvl = IRQ_Disable();
        if (voice_on && starved) {
            ASND_StopVoice(0);
            for (i2 = 0; i2 < NBLK; i2++) if (blk_state[i2] == B_QUEUED) blk_state[i2] = B_FREE;
            while (blk_state[play_next] != B_FULL) play_next = (play_next + 1) % NBLK;
            voice_start();
        }
        IRQ_Restore(lvl);
        pstate = TP_PLAYING;
    }
}

/* v1.8.4: arranque del vivo con ~3 s de audio (antes ~0,85 s): ver live_buf.h */
static int live_start_ready(void) {
    u64 fp0 = rd_u64(&first_pcm_t); unsigned w = fp0 ? (unsigned)ticks_to_millisecs(gettime() - fp0) : 0;
    return lb_start_ready(!vod_mode && !SINVEL, full_blocks(), START_BLK, net_eof, w);
}
/* bloquea mientras el anillo esta lleno */
static void push_pcm(const short *p, int frames, double pts) {
    if (!rd_u64(&first_pcm_t)) wr_u64(&first_pcm_t, gettime());
    while (frames > 0 && !abort_req) {
        if (blk_state[wr_blk] != B_FREE) {
            if (!voice_on && !paused && live_start_ready()) voice_start();
            DW(dmx, "pcm-lleno"); usleep(6000); continue;
        }
        if (wr_fill == 0) { blk_pts[wr_blk] = pts; blk_peak[wr_blk] = 0; blk_ad[wr_blk] = dmx_ad ? 1 : 0; blk_tempo[wr_blk] = wr_tempo; if (wr_tempo < 0.999f) ts_out_blk++; }
        int take = BLKFR - wr_fill, i, pk = blk_peak[wr_blk];
        if (take > frames) take = frames;
        memcpy(blk[wr_blk] + wr_fill * 2, p, take * 4);
        for (i = 0; i < take * 2; i += 8) { int a = p[i] < 0 ? -p[i] : p[i]; if (a > pk) pk = a; }
        blk_peak[wr_blk] = pk;
        wr_fill += take; p += take * 2; frames -= take; pts += take * (double)wr_tempo / 48000.0; aud_wr_pts = pts;
        if (wr_fill == BLKFR) {
            DCFlushRange(blk[wr_blk], BLKBYTES);
            blk_state[wr_blk] = B_FULL;
            wr_blk = (wr_blk + 1) % NBLK;
            wr_fill = 0;
            if (!voice_on && !paused && live_start_ready()) { voice_start(); pstate = TP_PLAYING; }   /* v1.8.4 */
            else audio_resume_check();
        }
    }
}

/* ================================================================== r21: estirar el tiempo del audio de los anuncios (WSOLA) */
/* Como el TDStretch de SoundTouch: secuencias de 40 ms que se pegan con un cruce de 8 ms; cada secuencia se busca dentro de 15 ms
   donde mejor continua la anterior (correlacion), y la entrada avanza tempo x 32 ms por cada 32 ms de salida. El tono no cambia (el
   DSP sigue a 48000 Hz); a tempo 1 la salida es la entrada. Solo corre en el hilo de demux. Costo: ~100 correlaciones de 384
   muestras por cada 32 ms de salida (busqueda gruesa de a 8 + fina), < 1,5 MFLOP/s; se mide en ts_us. */
#define TS_SEQ  1920
#define TS_OVL  384
#define TS_SEEK 720
#define TS_BUF  16384
static short ts_in[TS_BUF * 2];
static short ts_out[(TS_SEQ - TS_OVL) * 2];
static short ts_mid[TS_OVL * 2];
static float ts_midm[TS_OVL];
static int ts_n = 0, ts_mid_at = 0, ts_active = 0;
static double ts_pts0 = 0, ts_frac = 0;
static float ts_tempo = 1.0f;
static int rec_strong = 0;   /* r23: recupero fuerte (0,95) dentro del estado 3 */
static int ts_lvl = 0; static u64 ts_on_t = 0, ts_ad_t0 = 0;   /* r22: 0 = 1x, 1 = anuncio 0,92, 2 = anuncio 0,88, 3 = recupero 0,975 */
static u64 rec_t0 = 0, rec_cool = 0; static double rec_c0 = 0; static int rec_c0_ok = 0;
#define ts_on (ts_lvl != 0)
static float ts_target(void) { return ts_lvl == 1 ? TEMPO_AD : ts_lvl == 2 ? TEMPO_AD_LOW : ts_lvl == 3 ? (rec_strong ? TEMPO_REC2 : TEMPO_REC) : 1.0f; }
static int ts_prev_ad = 0;
static double cmin_prev = 1e9, cmin_cur = 1e9; static u64 cwin_t = 0;   /* minimo movil del colchon */

static int ts_best_offset(void) {
    int i, off, best = 0; float bc = -1e30f;
    for (i = 0; i < TS_OVL; i++) ts_midm[i] = (float)ts_mid[2 * i] + (float)ts_mid[2 * i + 1];
    int lo = 0, hi = TS_SEEK, step = 8, pass;
    for (pass = 0; pass < 2; pass++) {
        for (off = lo; off < hi; off += step) {
            const short *c = ts_in + 2 * off;
            float acc = 0, en = 1.0f;
            for (i = 0; i < TS_OVL; i += 2) {   /* cada 2 muestras: alcanza para elegir el empalme */
                float v = (float)c[2 * i] + (float)c[2 * i + 1];
                acc += v * ts_midm[i]; en += v * v;
            }
            float sc = acc / sqrtf(en);
            if (sc > bc) { bc = sc; best = off; }
        }
        lo = best - 7; if (lo < 0) lo = 0;
        hi = best + 8; if (hi > TS_SEEK) hi = TS_SEEK;
        step = 1;
    }
    return best;
}
/* vacia el estirador sin costura: lo que sigue a la ultima secuencia es la entrada cruda desde ts_mid_at */
static void ts_flush(void) {
    if (!ts_active) return;
    int n = ts_n - ts_mid_at;
    double p = ts_pts0 + ts_mid_at / 48000.0;
    ts_active = 0; ts_tempo = 1.0f; wr_tempo = 1.0f;
    if (n > 0) push_pcm(ts_in + 2 * ts_mid_at, n, p);
    ts_n = 0; ts_mid_at = 0; ts_frac = 0;
#ifdef HOME_DEMO
    dlog("audio: estirador vaciado (%d muestras crudas) | audio %d blq sq %d (%.1f s) colchon %.1f s", n, full_blocks(), sq_count, (double)sq_dur, full_blocks() * (BLKFR / 48000.0) + sq_dur + net_ahead_s);
#endif
}
static void ts_reset(void) { ts_active = 0; ts_n = 0; ts_mid_at = 0; ts_frac = 0; ts_tempo = 1.0f; wr_tempo = 1.0f; ts_lvl = 0; ts_on_t = 0; ts_prev_ad = 0; ts_ad_t0 = 0; cwin_t = 0; rec_t0 = 0; rec_cool = 0; rec_strong = 0; }
static double ts_cushion(void) {
    double r = 0;   /* lo que falta leer del segmento actual */
    if (rd_seg && rd_seg->n > 0 && rd_pos < rd_seg->n) r = rd_seg->dur * (rd_seg->n - rd_pos) / (double)rd_seg->n;
    return full_blocks() * (BLKFR / 48000.0) + sq_dur + r + net_ahead_s;
}

/* entrada del audio decodificado (en lugar de push_pcm) */
#ifdef HOME_DEMO
static const char *lvl_name(int l) { return l == 0 ? "1x" : l == 1 ? "anuncio 0.92" : l == 2 ? "anuncio 0.88" : "recupero 0.975"; }
#endif
static void ts_feed(const short *p, int n, double pts) {
    int live = !vod_mode && !SINVEL;
    int ad = dmx_ad && live;
    u64 now = gettime();
    if (!live) {   /* VOD: siempre 1x */
        if (ts_lvl) { ts_lvl = 0; ts_on_t = now; }
        ts_flush(); ts_prev_ad = 0;
        push_pcm(p, n, pts);
        return;
    }
    /* minimo movil del colchon (el colchon sube 2 s de golpe con cada segmento y baja hasta el proximo: diente de sierra): se decide
       con el minimo de los ultimos 4-8 s. Se reinicia en cada borde anuncio/vivo (ahi el colchon salta). */
    if (ad != ts_prev_ad) { cwin_t = 0; if (ad) ts_ad_t0 = now; }
    double c0 = ts_cushion();
    if (!cwin_t || ticks_to_millisecs(now - cwin_t) >= 4000) { cmin_prev = cwin_t ? cmin_cur : c0; cmin_cur = c0; cwin_t = now; }
    else if (c0 < cmin_cur) cmin_cur = c0;
    double c = cmin_prev < cmin_cur ? cmin_prev : cmin_cur;
    int lvl = ts_lvl, want = lvl;
    if (!ad && ts_prev_ad && (lvl == 1 || lvl == 2)) {
        /* fin del anuncio: el anuncio no sigue a 0,92/0,88 sobre el contenido (excepcion a los 4 s). Si falta colchon se pasa directo al
           recupero suave (el tempo sube enseguida a 0,975: hay un corte de imagen en el borde); si no, 1x y el estirador se vacia */
        want = (c0 < CUSH_REC_OFF && (!rec_cool || now > rec_cool)) ? 3 : 0;
#ifdef HOME_DEMO
        dlog("audio: estirar %s (fin del anuncio, tempo %.3f, %u ms en el estado) | colchon %.1f s", want ? "recupero 0.975" : "NO (1x)", ts_tempo, (unsigned)ticks_to_millisecs(now - ts_on_t), c0);
#endif
        ts_lvl = want; ts_on_t = now;
        if (want == 3) { rec_strong = c0 < CUSH_STRONG_ON; if (ts_tempo < ts_target()) ts_tempo = ts_target(); rec_t0 = now; rec_c0 = c0; rec_c0_ok = 0; }
        else ts_flush();
        lvl = want;
    } else {
        /* r21: un solo estado de velocidad (1x / 0,92 / 0,88 / r22: recupero 0,975) y un solo reloj: cualquier cambio espera >= 4 s
           desde el anterior (Ronda 23 nota 3). Excepcion: el fin del anuncio (arriba). */
        int hold = !ts_on_t || ticks_to_millisecs(now - ts_on_t) >= 4000;
        if (hold && ad) {
            int capped = ticks_to_millisecs(now - ts_ad_t0) > 120000;   /* tope de 120 s estirando seguidos (si todo pareciera anuncio) */
            int l = lvl == 3 ? 0 : lvl;
            if (capped) want = 0;
            else if (l == 0) { if (c < CUSH_LOW) want = c < CUSH_DEEP ? 2 : 1; }
            else if (c >= CUSH_HIGH) want = 0;
            else if (l == 1 && c < CUSH_DEEP) want = 2;
            else if (l == 2 && c >= CUSH_DEEP_OFF) want = 1;
        } else if (hold) {   /* contenido: solo 1x o recupero suave */
            if (lvl == 1 || lvl == 2) want = 3;   /* no deberia pasar (el borde lo resuelve arriba) */
            if (want == 0 && c < CUSH_REC_ON && (!rec_cool || now > rec_cool)) want = 3;
            else if (want == 3) {
                if (!rec_strong && c < CUSH_STRONG_ON) {
                    rec_strong = 1; ts_on_t = now;
#ifdef HOME_DEMO
                    dlog("audio: recupero fuerte 0.95 (colchon %.1f s)", c);
#endif
                } else if (rec_strong && c >= CUSH_STRONG_OFF) {
                    rec_strong = 0; ts_on_t = now;
#ifdef HOME_DEMO
                    dlog("audio: recupero suave 0.975 (colchon %.1f s)", c);
#endif
                }
                if (c >= CUSH_REC_OFF) want = 0;
                else if (rec_t0 && !rec_c0_ok && ticks_to_millisecs(now - rec_t0) > 8000) { rec_c0 = c; rec_c0_ok = 1; }   /* r22: la base es el minimo movil (a los 8 s ya esta lleno), no el valor instantaneo del borde (el diente de sierra de 2 s hacia que una subida real pareciera no subir: r22-S1b) */
                else if (rec_t0 && rec_c0_ok && ticks_to_millisecs(now - rec_t0) > 120000) {   /* 120 s: a 0,975 se ganan ~3 s, siempre >= un escalon de 2 s del diente de sierra */
                    if (c < rec_c0 + 0.5) { want = 0; rec_cool = now + millisecs_to_ticks(120000); }
                    else { rec_t0 = now; rec_c0 = c; }   /* sube: seguir */
                }
            }
        }
        if (want != lvl) {
#ifdef HOME_DEMO
            dlog("audio: estirar %s (colchon %.1f s: anillo %d blq, cola %d seg %.1f s, publicados %.1f s; %u ms en el estado anterior%s)", want == 0 ? "NO (1x)" : lvl_name(want), c, full_blocks(), sq_count, (double)sq_dur, (double)net_ahead_s, ts_on_t ? (unsigned)ticks_to_millisecs(now - ts_on_t) : 0, rec_cool && now < rec_cool ? ", recupero en pausa 120 s" : "");
#endif
            if (want == 3 && lvl != 3) { rec_t0 = now; rec_c0 = c; rec_c0_ok = 0; rec_strong = c < CUSH_STRONG_ON; }
            if (want != 3) rec_strong = 0;
            ts_lvl = want; ts_on_t = now;
        }
    }
    ts_prev_ad = ad;
    if (!ts_active) {
        if (!ts_on) { push_pcm(p, n, pts); return; }
        ts_active = 1; ts_n = 0; ts_mid_at = 0; ts_frac = 0; ts_tempo = 1.0f; ts_pts0 = pts;
    }
    /* continuidad: un salto de PTS (empalme) vacia y empieza de nuevo */
    if (ts_n > 0 && fabs(pts - (ts_pts0 + ts_n / 48000.0)) > 0.05) {
        int keep_on = ts_on;
        ts_flush(); ts_active = keep_on; ts_n = 0; ts_mid_at = 0; ts_pts0 = pts; ts_frac = 0;
        if (!ts_active) { push_pcm(p, n, pts); return; }
    }
    if (ts_n == 0) ts_pts0 = pts;
    while (n > 0 && !abort_req) {
        int take = TS_BUF - ts_n; if (take > n) take = n;
        memcpy(ts_in + 2 * ts_n, p, take * 4); ts_n += take; p += take * 2; n -= take; pts += take / 48000.0;
        while (ts_n >= TS_SEEK + TS_SEQ && !abort_req) {
            u64 t0 = gettime();
            float target = ts_target(), step = TEMPO_RAMP * (TS_SEQ - TS_OVL) / 48000.0f;
            if (ts_tempo > target) { ts_tempo -= step; if (ts_tempo < target) ts_tempo = target; }
            else if (ts_tempo < target) { ts_tempo += step; if (ts_tempo > target) ts_tempo = target; }
            if (!ts_on && ts_tempo >= 0.9999f) { ts_flush(); break; }   /* volvio a 1x: seguir sin estirar */
            memcpy(ts_mid, ts_in + 2 * ts_mid_at, TS_OVL * 4);   /* lo que sigue a la ultima salida (entrada cruda) */
            int off = ts_best_offset(), i;
            /* cruce mid -> entrada[off] y despues la secuencia tal cual */
            for (i = 0; i < TS_OVL; i++) {
                int w = i, wm = TS_OVL - i;
                ts_out[2 * i]     = (short)((ts_mid[2 * i] * wm + ts_in[2 * (off + i)] * w) / TS_OVL);
                ts_out[2 * i + 1] = (short)((ts_mid[2 * i + 1] * wm + ts_in[2 * (off + i) + 1] * w) / TS_OVL);
            }
            memcpy(ts_out + 2 * TS_OVL, ts_in + 2 * (off + TS_OVL), (TS_SEQ - 2 * TS_OVL) * 4);
            double opts = ts_pts0 + off / 48000.0;
            double sk = ts_tempo * (TS_SEQ - TS_OVL) + ts_frac; int nsk = (int)sk; ts_frac = sk - nsk;
            ts_mid_at = off + TS_SEQ - TS_OVL - nsk;
            memmove(ts_in, ts_in + 2 * nsk, (ts_n - nsk) * 4); ts_n -= nsk; ts_pts0 += nsk / 48000.0;
            u32 us = (u32)ticks_to_microsecs(gettime() - t0); ts_us += us; if (us > ts_us_max) ts_us_max = us; ts_iters++;
            wr_tempo = ts_tempo;
            push_pcm(ts_out, TS_SEQ - TS_OVL, opts);
        }
        if (!ts_active) { if (n > 0) push_pcm(p, n, pts); return; }
    }
}

/* ================================================================== red / HLS */
typedef struct { unsigned char *d; size_t n, cap, max; int pool; CURL *h; } mem_t;   /* pool: 0 malloc, 1 buffer de segmento (sp_*), 2 buffer fijo de la lista */
static unsigned char *lst_buf = NULL; static size_t lst_cap = 0;   /* v1.6 r19: la lista en vivo (cada 0,25-1 s) reusa siempre el mismo buffer */
static CURL *nc = NULL, *nc_list = NULL;
/* ceder CPU (v1.6): los hilos de red y demux corren por encima del video y del hilo principal; sin ceder, cada segmento
   nuevo (descifrado TLS + demux + AAC de 2 s de audio) ocupa la CPU 100-250 ms seguidos y el video se traba. Ahora ceden
   unos cientos de microsegundos cada pocos KB / ms de trabajo, asi nunca retienen la CPU mas de ~3 ms. */
static int cy_net_bytes = 16384, cy_net_us = 500, cy_dmx_slice_us = 2500, cy_dmx_us = 500;
static size_t cy_net_last = 0;
static u64 cy_dmx_t = 0;
static void cy_dmx(void) {
    if (!cy_dmx_us) return;
    u64 now = gettime();
    if (ticks_to_microsecs(now - cy_dmx_t) >= (u32)cy_dmx_slice_us) { usleep(cy_dmx_us); cy_dmx_t = gettime(); }
}
static size_t mem_wr(char *p, size_t s, size_t m, void *u) {
    mem_t *b = u; size_t n = s * m;
    if (abort_req) return 0;
    if (!b->cap) {
        /* reservar de una vez segun Content-Length (evita realloc y fragmentacion) */
        curl_off_t cl = -1;
        curl_easy_getinfo(b->h ? b->h : nc, CURLINFO_CONTENT_LENGTH_DOWNLOAD_T, &cl);
        size_t want = (cl > 0 && (size_t)cl + 1 <= b->max) ? (size_t)cl + 1 + 4096 : 0;
        if (b->pool == 1) { b->d = sp_alloc(want ? want : SP_MIN); if (b->d) b->cap = sp_cap(b->d); }
        else if (b->pool == 2) { if (!want || want < 64 * 1024) want = 64 * 1024; b->d = malloc(want); if (b->d) b->cap = want; }
        else if (want) { b->d = malloc(want); if (b->d) b->cap = want; }
    }
    if (b->n + n + 1 > b->cap) {
        size_t nc = b->cap ? b->cap * 2 : 256 * 1024;
        while (nc < b->n + n + 1) nc *= 2;
        if (nc > b->max) nc = b->max;
        if (b->n + n + 1 > nc) return 0;
        unsigned char *nd;
        if (b->pool == 1) {
            nd = sp_alloc(nc);
            if (!nd) return 0;
            if (b->d) { memcpy(nd, b->d, b->n); sp_free(b->d); }
            nc = sp_cap(nd);
        } else {
            nd = realloc(b->d, nc);
            if (!nd) return 0;
        }
        b->d = nd; b->cap = nc;
    }
    memcpy(b->d + b->n, p, n); b->n += n; b->d[b->n] = 0;
    { u32 l = IRQ_Disable(); net_bytes += n; IRQ_Restore(l); }
    wr_u64(&last_rx_t, gettime());
    if (cy_net_us && cy_net_bytes) {
        if (b->n < cy_net_last) cy_net_last = 0;
        if (b->n - cy_net_last >= (size_t)cy_net_bytes) { cy_net_last = b->n; usleep(cy_net_us); }
    }
    return n;
}
/* v1.8.7: separar TTFB (TCP+TLS+cabeceras: 6 s en Wi-Fi real de Wii) de corte en medio de la descarga (4 s). Antes 3 s desde xfer_t0 mataba handshakes TLS sanos. */
#define SEG_TTFB_LIVE_MS 6000u
#define SEG_IDLE_LIVE_MS 4000u
static volatile int xfer_seg_live = 0;
static volatile u64 xfer_deadline = 0;
static int net_prog(void *c, curl_off_t a, curl_off_t b, curl_off_t d, curl_off_t e) {
    (void)a; (void)b; (void)d; (void)e;
    u64 t = gettime();
    {   u64 dl = c ? rd_u64((volatile u64 *)c) : rd_u64(&xfer_deadline);
        if (dl && t > dl) return 1;
    }
    if (xfer_seg_live) {
        u64 x0 = rd_u64(&xfer_t0), rx = rd_u64(&last_rx_t);
        u32 lim = (rx > x0) ? SEG_IDLE_LIVE_MS : SEG_TTFB_LIVE_MS;
        u64 ref = (rx > x0) ? rx : x0;
        if (ref && t > ref && ticks_to_millisecs(t - ref) > lim) return 1;
    }
    return abort_req ? 1 : 0;
}

/* r20 / v1.8.7: sockets separados por handle (nc_list para listas, nc para segmentos) para no matar keep-alive sano */
#define LFD 8
static volatile int list_fd[LFD] = { -1, -1, -1, -1, -1, -1, -1, -1 };
static volatile int seg_fd[LFD]  = { -1, -1, -1, -1, -1, -1, -1, -1 };
static curl_socket_t tp_open_sock(void *cl, curlsocktype purpose, struct curl_sockaddr *a) {
    (void)purpose;
    int fd = socket(a->family, a->socktype, a->protocol), i;
    if (fd >= 0) {
        guard_sock_add(fd);
        volatile int *arr = cl ? list_fd : seg_fd;
        for (i = 0; i < LFD; i++) if (arr[i] < 0) { arr[i] = fd; break; }
    }
    return fd;
}
static int tp_close_sock(void *cl, curl_socket_t fd) {
    int i; (void)cl;
    for (i = 0; i < LFD; i++) { if (list_fd[i] == fd) list_fd[i] = -1; if (seg_fd[i] == fd) seg_fd[i] = -1; }
    guard_sock_del(fd);
    return close(fd);
}
static int kill_list_socks(void) {
    int i, n = 0;
    for (i = 0; i < LFD; i++) { int fd = list_fd[i]; if (fd >= 0) n += guard_kill_fd(fd); }
    return n;
}
static int kill_seg_socks(void) {
    int i, n = 0;
    for (i = 0; i < LFD; i++) { int fd = seg_fd[i]; if (fd >= 0) n += guard_kill_fd(fd); }
    return n;
}
static char eff_url[4096];
static int last_curl = 0;
static int fetch_x(const char *url, mem_t *m, size_t max, long tmo_ms, int pool) {
    char errbuf[CURL_ERROR_SIZE] = "";
    long code = 0; char *eu = NULL;
    CURL *h = (pool == 2 && nc_list) ? nc_list : nc;
    m->d = NULL; m->n = 0; m->cap = 0; m->max = max; m->pool = pool; m->h = h; cy_net_last = 0;
    if (pool == 2) { m->d = lst_buf; m->cap = lst_cap; }
    long tmo = (tmo_ms + 999) / 1000;
    curl_easy_setopt(h, CURLOPT_TIMEOUT_MS, tmo_ms);      /* v1.3: timeout por pedido (antes 60 s para todo); r19: en ms */
    curl_easy_setopt(h, CURLOPT_URL, url);
    curl_easy_setopt(h, CURLOPT_ERRORBUFFER, errbuf);
    curl_easy_setopt(h, CURLOPT_WRITEDATA, m);
    { u64 t0 = gettime(); xfer_tmo = tmo; wr_u64(&xfer_t0, t0); wr_u64(&last_rx_t, t0);
      wr_u64(&xfer_deadline, (pool == 2 && !vod_mode) ? t0 + millisecs_to_ticks(tmo_ms) : 0); }
    xfer_seg_live = (pool == 1 && !vod_mode);
    CURLcode r = curl_easy_perform(h);
    wr_u64(&xfer_t0, 0); wr_u64(&xfer_deadline, 0); xfer_seg_live = 0; last_curl = (int)r;
    if (pool == 2) { lst_buf = m->d; lst_cap = m->cap; }
    curl_easy_getinfo(h, CURLINFO_RESPONSE_CODE, &code);
    last_code = code;
    curl_easy_getinfo(h, CURLINFO_EFFECTIVE_URL, &eu);
    snprintf(eff_url, sizeof(eff_url), "%s", eu ? eu : url);
    if (r != CURLE_OK || code < 200 || code >= 300 || !m->n) {
        if (!abort_req) {
            if (r != CURLE_OK) snprintf(perr, sizeof(perr), "Red: %s %s", curl_easy_strerror(r), errbuf);
            else if(vod_mode==2&&(code==401||code==403))snprintf(perr,sizeof(perr),T("Twitch denego el acceso al clip (%ld)."),code);
            else if(vod_mode&&(code==401||code==403))snprintf(perr,sizeof(perr),T("VOD restringido o solo suscriptores: Twitch denego acceso (%ld)."),code);
            else snprintf(perr, sizeof(perr), T("El servidor respondio HTTP %ld"), code);
            char h[96]; dlog_host(url, h, sizeof(h));
            dlog("red: fallo %s curl=%d http=%ld bytes=%u %s", h, (int)r, code, (unsigned)m->n, r != CURLE_OK ? curl_easy_strerror(r) : "");
        }
        if (pool == 1) sp_free(m->d); else if (pool == 0) free(m->d);
        m->d = NULL; m->n = 0;
        return 0;
    }
    if (pstate != TP_ERROR) perr[0] = 0;
    return 1;
}
static int fetch_t(const char *url, mem_t *m, size_t max, long tmo) { return fetch_x(url, m, max, tmo * 1000, 0); }
#define fetch(u, m, max) fetch_t(u, m, max, 12L)          /* listas y pedidos chicos */
#define fetch_seg(u, m) fetch_x(u, m, 24 * 1024 * 1024, 25000L, 1)
#define fetch_init(u, m) fetch_x(u, m, 1024 * 1024, 12000L, 1)
/* v1.6 r19: la lista del vivo (el pedido que se repite cada 0,25-1 s en el borde) con timeout corto: un pedido colgado
   (curl=28 tras 12 s en sae12.playlist.ttvnw.net) congelaba el video 12 s porque el colchon es de ~4-6 s. Ahora 3 s y se
   reintenta enseguida (curl cierra la conexion colgada, el reintento abre otra); el video sigue con lo que hay en el buffer. */
#define LIST_TMO_LIVE_MS 5000L
/* r19 (2): con poco colchon (justo despues de un anuncio: ~2 s de audio) 3 s todavia dejaba un tiron de ~2,5 s (r19-Lh, primer
   pedido colgado). Con menos de ~3 s de audio o video en cola el tope baja a 1,5 s (la lista responde normalmente en 50-400 ms). */
/* r20: 1,5 s todavia costaba ~1,1 s de parada con ~2,3 s de colchon (Ronda 22: corte a 1,76 s + reconexion TLS de la lista ~0,8 s
   + reconexion del CDN de segmentos ~0,23 s, porque el vigilante cortaba TODOS los sockets del hilo). Ahora: 1,1 s con poco colchon
   sobre la conexion ya abierta (la lista responde en 50-400 ms), el vigilante corta solo los sockets de la lista (el del CDN de
   segmentos sigue vivo) y el reintento sale enseguida con 2,5 s (necesita conexion nueva). */
#define LIST_TMO_LOW_MS 3000L
#define LIST_TMO_RETRY_MS 4500L
static int list_fails_now = 0;
static long list_tmo_live(void) {
    /* r21: el reintento (conexion nueva, 0,5-0,8 s) tampoco puede durar mas que el audio que queda: con 2,4 s en el anillo los 2,5 s
       fijos aseguraban el corte si el reintento tambien se colgaba (r21-T2: lista real colgada 3 s + reintento colgado = 1,45 s sin
       audio). Ahora entre 1,3 y 2,5 s segun el audio en cola (lo que queda menos 0,6 s). */
    if (list_fails_now > 0) {
        long t = has_audio ? (long)(full_blocks() * (BLKFR * 1000L / 48000)) - 600L : LIST_TMO_RETRY_MS;
        return t < 2500L ? 2500L : t > LIST_TMO_RETRY_MS ? LIST_TMO_RETRY_MS : t;
    }
    if ((has_audio && full_blocks() < 70) || (has_video && vq_count() < 90)) return LIST_TMO_LOW_MS;
    return LIST_TMO_LIVE_MS;
}
#define fetch_list(u, m) fetch_x(u, m, 2 * 1024 * 1024, vod_mode ? 12000L : list_tmo_live(), 2)
#define LST_DONE(m) do { (m).d = NULL; } while (0)
/* r22 (Ronda 25 nota 2): tras dos pedidos de lista colgados seguidos quedan ~0,55 s de audio y el tercero (reintento con piso de 1,3 s,
   que hace falta porque en la Wii una conexion TLS nueva tarda 0,5-1 s) cortaba seguro si tambien se colgaba (PARADA 2386 ms). Bajar el
   piso no sirve (un reintento lento pero sano se cortaria y vendria otro: tormenta de reintentos). En cambio, cuando el audio que queda
   no alcanza para esperar el timeout del reintento, se pide la lista tambien por una SEGUNDA conexion nueva en paralelo (hc,
   FRESH_CONNECT + FORBID_REUSE) a los hedge_ms, y gana la primera respuesta valida. Como mucho 2 pedidos a la vez, solo en reintentos
   (despues de un fallo) y solo con poco audio: no hay tormenta. Cada pedido tiene su tope; el vigilante usa el mayor de los dos. */
static CURL *hc = NULL;
static char hc_eb[CURL_ERROR_SIZE];
static volatile u64 hc_dl = 0;
#define HEDGE_TMO_MS 3500L
#define HEDGE_PRIO 50   /* r23: por debajo del video (52): el handshake TLS de la 2da conexion (CPU) no le saca tiempo al decodificador ni a la UI (Ronda 26 nota 2: hueco de video de 317 ms, bucle 300 ms en el rescate) */
static int hedge_n = 0, hedge_won = 0;
/* r22: la segunda conexion corre en su propio hilo (th_hedge): en la Wii (y en Dolphin) curl queda bloqueado dentro del socket de un
   pedido colgado hasta que el vigilante lo corta (r22-H1 con curl multi en el mismo hilo: la segunda conexion nunca llego a salir),
   asi que no se puede esperar a las dos desde el hilo de red. Si la segunda gana mientras la primera sigue colgada, el hilo de la
   segunda corta los sockets de la primera (kill_list_socks) y el hilo de red sigue enseguida con su respuesta. */
static lwp_t th_hedge = LWP_THREAD_NULL;
static volatile int hg_state = 0, hg_quit = 0, hg_cancel = 0, hg_ok = 0, hg_fd = -1;   /* estado: 0 libre, 1 armado, 2 pidiendo, 3 listo */
static volatile u64 hg_at = 0;
static char hg_url[8192];
static mem_t hg_m;
static long hg_code = 0; static int hg_res = 0; static volatile u64 hg_t0 = 0;
static curl_socket_t hg_open_sock(void *cl, curlsocktype purpose, struct curl_sockaddr *a) {
    (void)cl; (void)purpose;
    int fd = socket(a->family, a->socktype, a->protocol);
    if (fd >= 0) { guard_sock_add(fd); hg_fd = fd; }
    return fd;
}
static int hg_close_sock(void *cl, curl_socket_t fd) { (void)cl; if (hg_fd == fd) hg_fd = -1; guard_sock_del(fd); return close(fd); }
static int hg_prog(void *c, curl_off_t a, curl_off_t b, curl_off_t d, curl_off_t e) {
    (void)c; (void)a; (void)b; (void)d; (void)e;
    if (hg_cancel || hg_quit || abort_req) return 1;
    { u64 dl = rd_u64(&hc_dl); if (dl && gettime() > dl) return 1; }
    return 0;
}
static void *hedge_body(void *arg) {
    (void)arg;
    while (!hg_quit) {
        if (hg_state == 1) {
            if (hg_cancel) { hg_state = 0; continue; }
            if (gettime() >= rd_u64(&hg_at)) {
                hg_state = 2;
                memset(&hg_m, 0, sizeof hg_m); hg_m.max = 2 * 1024 * 1024; hg_m.pool = 0; hg_m.h = hc;
                curl_easy_setopt(hc, CURLOPT_URL, hg_url);
                curl_easy_setopt(hc, CURLOPT_TIMEOUT_MS, HEDGE_TMO_MS);
                curl_easy_setopt(hc, CURLOPT_WRITEDATA, &hg_m);
                u64 t0 = gettime(); wr_u64(&hc_dl, t0 + millisecs_to_ticks(HEDGE_TMO_MS)); hedge_n++;
                dlog("hls: lista doble: segunda conexion a los %u ms | audio %d blq", (unsigned)ticks_to_millisecs(t0 - rd_u64(&hg_t0)), full_blocks());
                CURLcode r = curl_easy_perform(hc);
                wr_u64(&hc_dl, 0); hg_res = (int)r; hg_code = 0;
                curl_easy_getinfo(hc, CURLINFO_RESPONSE_CODE, &hg_code);
                hg_ok = r == CURLE_OK && hg_code >= 200 && hg_code < 300 && hg_m.n > 0;
                if (hg_ok && !hg_cancel) { int n = kill_list_socks(); dlog("hls: lista doble: la segunda respondio en %u ms; corto la primera (%d socket(s))", (unsigned)ticks_to_millisecs(gettime() - t0), n); }
                else if (!hg_ok && !hg_cancel) dlog("hls: lista doble: la segunda fallo en %u ms (curl %d http %ld)", (unsigned)ticks_to_millisecs(gettime() - t0), hg_res, hg_code);
                hg_state = 3;
                continue;
            }
        }
        usleep(hg_state ? 5000 : 20000);
    }
    return NULL;
}
static void hedge_stop(void) {
    if (th_hedge != LWP_THREAD_NULL) {
        hg_quit = 1; hg_cancel = 1;
        { int fd = hg_fd; if (fd >= 0) guard_kill_fd(fd); }
        LWP_JoinThread(th_hedge, NULL); th_hedge = LWP_THREAD_NULL;
    }
    if (hg_state == 3) free(hg_m.d);
    memset(&hg_m, 0, sizeof hg_m);
    hg_quit = 0; hg_state = 0; hg_cancel = 0; wr_u64(&hc_dl, 0);
    if (hc) { curl_easy_cleanup(hc); hc = NULL; }
}
static int fetch_list_h(const char *lurl, const char *rurl, mem_t *m, long tmo_ms, long hedge_ms) {
    if (hg_state == 3) { free(hg_m.d); memset(&hg_m, 0, sizeof hg_m); hg_state = 0; }
    if (!hc) {
        hc = curl_easy_init();
        if (hc) {
            sh_curl_common(hc, hc_eb);
            curl_easy_setopt(hc, CURLOPT_OPENSOCKETFUNCTION, hg_open_sock);
            curl_easy_setopt(hc, CURLOPT_CLOSESOCKETFUNCTION, hg_close_sock);
            curl_easy_setopt(hc, CURLOPT_WRITEFUNCTION, mem_wr);
            curl_easy_setopt(hc, CURLOPT_NOPROGRESS, 0L);
            curl_easy_setopt(hc, CURLOPT_XFERINFOFUNCTION, hg_prog);
            curl_easy_setopt(hc, CURLOPT_LOW_SPEED_LIMIT, 4000L);
            curl_easy_setopt(hc, CURLOPT_LOW_SPEED_TIME, 5L);
            curl_easy_setopt(hc, CURLOPT_CONNECTTIMEOUT, 10L);
            curl_easy_setopt(hc, CURLOPT_NOSIGNAL, 1L);
            curl_easy_setopt(hc, CURLOPT_DNS_CACHE_TIMEOUT, 600L);
            curl_easy_setopt(hc, CURLOPT_BUFFERSIZE, 16L * 1024);
            curl_easy_setopt(hc, CURLOPT_ACCEPT_ENCODING, "");
            curl_easy_setopt(hc, CURLOPT_FRESH_CONNECT, 1L);
            curl_easy_setopt(hc, CURLOPT_FORBID_REUSE, 1L);
        }
    }
    if (hc && th_hedge == LWP_THREAD_NULL) {
        hg_quit = 0; hg_state = 0;
        if (LWP_CreateThread(&th_hedge, hedge_body, NULL, NULL, 128 * 1024, HEDGE_PRIO) < 0) th_hedge = LWP_THREAD_NULL;
    }
    if (!hc || th_hedge == LWP_THREAD_NULL || hg_state != 0) return fetch_x(lurl, m, 2 * 1024 * 1024, tmo_ms, 2);   /* la segunda todavia ocupada: como antes */
    snprintf(hg_url, sizeof hg_url, "%s", rurl);
    hg_ok = 0; hg_cancel = 0; u64 hg0 = gettime(); wr_u64(&hg_t0, hg0); wr_u64(&hg_at, hg0 + millisecs_to_ticks(hedge_ms));
    hg_state = 1;
    int ok1 = fetch_x(lurl, m, 2 * 1024 * 1024, tmo_ms, 2);
    int keep_code = last_code, keep_curl = last_curl;
    if (ok1) {
        hg_cancel = 1;   /* gano la primera: la segunda (si salio) se abandona */
        if (hg_state == 2) { int fd = hg_fd; if (fd >= 0) guard_kill_fd(fd); }
        u64 w0 = gettime();
        while ((hg_state == 1 || hg_state == 2) && ticks_to_millisecs(gettime() - w0) < 300) usleep(2000);
        if (hg_state == 3) { free(hg_m.d); memset(&hg_m, 0, sizeof hg_m); hg_state = 0; }
        if (hedge_n && ticks_to_millisecs(gettime() - rd_u64(&hg_t0)) > (u32)hedge_ms) dlog("hls: lista doble: gano la primera conexion en %u ms", (unsigned)ticks_to_millisecs(gettime() - rd_u64(&hg_t0)));
        return 1;
    }
    /* la primera fallo (o la corto la segunda al ganar) */
    if (hg_state == 1) { hg_cancel = 1; while (hg_state == 1) usleep(2000); }   /* fallo antes de que saliera la segunda: reintento normal */
    while (hg_state == 2 && !abort_req) usleep(2000);   /* tope propio 1,5 s (+ vigilante) */
    if (hg_state == 3 && hg_ok && !abort_req) {
        if (!m->d || m->cap < hg_m.n + 1) {
            unsigned char *nd = realloc(m->d ? m->d : lst_buf, hg_m.n + 4096);
            if (!nd) { free(hg_m.d); memset(&hg_m, 0, sizeof hg_m); hg_state = 0; return 0; }
            m->d = nd; m->cap = hg_m.n + 4096;
        }
        memcpy(m->d, hg_m.d, hg_m.n); m->d[hg_m.n] = 0; m->n = hg_m.n;
        lst_buf = m->d; lst_cap = m->cap;
        char *eu = NULL; curl_easy_getinfo(hc, CURLINFO_EFFECTIVE_URL, &eu);
        snprintf(eff_url, sizeof(eff_url), "%.4000s", eu ? eu : rurl);
        last_code = hg_code; last_curl = 0; hedge_won++;
        free(hg_m.d); memset(&hg_m, 0, sizeof hg_m); hg_state = 0;
        if (pstate != TP_ERROR) perr[0] = 0;
        return 1;
    }
    if (hg_state == 3) { free(hg_m.d); memset(&hg_m, 0, sizeof hg_m); hg_state = 0; }
    last_code = keep_code; last_curl = keep_curl;
    return 0;
}
   /* el buffer de la lista es fijo (lst_buf): no se libera */
static void net_sleep_ms(int ms) { int k; for (k = 0; k < ms / 25 && !abort_req; k++) usleep(25000); }   /* r19: espera que se corta al salir */

/* POST (solo para renovar el acceso de Twitch por GQL); deja el handle en GET al salir */
__attribute__((unused)) static int fetch_post(const char *url, const char *body, struct curl_slist *hl, mem_t *m, size_t max) {
    curl_easy_setopt(nc, CURLOPT_HTTPHEADER, hl);
    curl_easy_setopt(nc, CURLOPT_POSTFIELDS, body);
    int ok = fetch(url, m, max);
    curl_easy_setopt(nc, CURLOPT_HTTPHEADER, NULL);
    curl_easy_setopt(nc, CURLOPT_HTTPGET, 1L);
    return ok;
}

static void resolve(const char *base, const char *rel, char *out, int sz) {
    if (!strncmp(rel, "http://", 7) || !strncmp(rel, "https://", 8)) { snprintf(out, sz, "%s", rel); return; }
    if (rel[0] == '/' && rel[1] == '/') { const char *c = strstr(base, "//"); snprintf(out, sz, "%.*s%s", c ? (int)(c - base) : 0, base, rel); return; }
    if (rel[0] == '/') {
        const char *h = strstr(base, "//");
        const char *p = h ? strchr(h + 2, '/') : NULL;
        snprintf(out, sz, "%.*s%s", p ? (int)(p - base) : (int)strlen(base), base, rel);
        return;
    }
    const char *q = strchr(base, '?');
    int bl = q ? (int)(q - base) : (int)strlen(base);
    while (bl > 0 && base[bl - 1] != '/') bl--;
    snprintf(out, sz, "%.*s%s", bl, base, rel);
}

static char *next_line(char **p) {
    char *s = *p, *e;
    if (!s || !*s) return NULL;
    e = s + strcspn(s, "\r\n");
    if (*e) { *e++ = 0; while (*e == '\r' || *e == '\n') e++; }
    *p = e;
    return s;
}

/* elige la variante. Sin limite: la mas chica con video. Con limite (Twitch): la mas
   grande con alto <= lim_h (360p), y guarda la mas liviana (160p) como reserva.
   Nunca elige >= 480p cuando hay limite. */
#define HIGH_FPS_PENALTY 150   /* v1.3: igual que el companion (variant_rank) */
static int pick_variant(char *txt, const char *base, char *out, int sz) {
    char *p = txt, *l, *pending = NULL;
    long best = -1; int found = 0;
    long fb_best = -1; int fb_hi = 0;
    char pend[512];
    fallback_url[0] = 0; fallback_h = 0; cur_h = 0;
    while ((l = next_line(&p))) {
        if (!strncmp(l, "#EXT-X-STREAM-INF", 17)) { snprintf(pend, sizeof(pend), "%s", l); pending = pend; continue; }
        if (pending && l[0] && l[0] != '#') {
            int w = 0, h = 0; long bw = 0; char *r;
            if ((r = strstr(pending, "RESOLUTION="))) sscanf(r + 11, "%dx%d", &w, &h);
            if ((r = strstr(pending, "BANDWIDTH="))) bw = atol(r + 10);
            double fps = 0;
            if ((r = strstr(pending, "FRAME-RATE="))) fps = atof(r + 11);
            int hi_fps = fps > 31.0;       /* 50/60 fps: el doble de trabajo para el decodificador */
            int audio_only = (strstr(pending, "CODECS=") && !strstr(pending, "avc1") && !strstr(pending, "avc3") && !w);
            long score;
            if (lim_h > 0) {
                if (!h || h > lim_h || audio_only) { pending = NULL; continue; }   /* nunca 480p+ */
                /* reserva: la mas baja; a igual alto, la de 30 fps */
                if (fb_best < 0 || h < fb_best || (h == fb_best && fb_hi && !hi_fps)) { fb_best = h; fb_hi = hi_fps; resolve(base, l, fallback_url, sizeof(fallback_url)); fallback_h = h; }
                /* la mas alta <= limite; 60 fps cuenta como 150 lineas menos (360p30 > 360p60, 270p30 > 360p60 > 160p30).
                   VOD sin companion: la mas baja (como antes), a igual alto la de 30 fps. */
                score = cur_vmode == VM_AUDIO ? bw : vod_mode ? h + hi_fps : (long)(10000 - h) + (hi_fps ? HIGH_FPS_PENALTY : 0);
            }
            else if (cur_vmode == VM_AUDIO) score = bw;
            else if (audio_only) score = 0x7FFFFFF0;
            else if (w) {
                score = (long)w * h;
                if (h < 200) score += 200000;   /* 144p/180p solo si no hay otra */
            } else score = 300000 + bw / 100;
            if (best < 0 || score < best) {
                best = score; found = 1; cur_h = h;
                resolve(base, l, out, sz);
                if (w) snprintf(variant_info, sizeof(variant_info), T("%dp %ld kbps"), h, bw / 1000);
                else snprintf(variant_info, sizeof(variant_info), T("%ld kbps"), bw / 1000);
            }
            pending = NULL;
        }
    }
    if (fallback_h >= cur_h) fallback_url[0] = 0;
    if (found && lowq && fallback_url[0]) {   /* v1.3: ya se bajo una vez (red/CPU/reinicios): directo a la mas liviana */
        snprintf(out, sz, "%s", fallback_url);
        cur_h = fallback_h; fallback_url[0] = 0;
        snprintf(variant_info, sizeof(variant_info), T("%dp (auto, liviano)"), fallback_h);
    }
    if (found) dlog("hls: variante %s%s%s", variant_info, fallback_url[0] ? " (reserva 160p lista)" : "", lowq ? " [modo liviano]" : "");
    return found;
}

/* baja la lista maestra (y sub-maestras) y deja en url la variante elegida */
static int open_master(const char *murl, char *url, int usz) {
    mem_t m;
    int level;
    snprintf(url, usz, "%s", murl);
    for (level = 0; level < 3 && !abort_req; level++) {
        if (!fetch(url, &m, 2 * 1024 * 1024)) return 0;
        if (!strstr((char *)m.d, "#EXTM3U")) { snprintf(perr, sizeof(perr), T("La dirección no es una lista HLS (.m3u8).")); free(m.d); return 0; }
        if (!strstr((char *)m.d, "#EXT-X-STREAM-INF")) { free(m.d); return 1; }
        char base[4096]; snprintf(base, sizeof(base), "%s", eff_url);
        char nu[4096];
        if (!pick_variant((char *)m.d, base, nu, sizeof(nu))) {
            free(m.d);
            snprintf(perr, sizeof(perr), lim_h ? T("El canal no ofrece 360p/160p (la Wii no puede con 480p o más).") : T("Lista maestra sin variantes."));
            return 0;
        }
        free(m.d);
        snprintf(url, usz, "%s", nu);
    }
    return 1;
}

/* Twitch: el token de usher vence. Pide uno nuevo al servidor companion (/wii/token/<canal>
   o al companion, que responde con la misma forma) y vuelve a abrir la lista maestra.
   Una sola peticion, solo si el video fallo. */
int tw_parse_token(const char *json, kstream_t *info, char *url, int usz);
static int refresh_token(char *url, int usz) {
    mem_t m;
    char murl[4096];
    kstream_t ks;
    if (!refresh_api[0] || n_refresh >= 20 || abort_req) return 0;
    n_refresh++;
    snprintf(pstatus, sizeof(pstatus), T("Renovando acceso..."));
    if (!fetch(refresh_api, &m, 512 * 1024)) return 0;
    memset(&ks, 0, sizeof(ks));
    int live = tw_parse_token((char *)m.d, &ks, murl, sizeof(murl));
    free(m.d);
    if (live != 1 || strncmp(murl, "https://", 8)) { snprintf(perr, sizeof(perr), T("La transmisión terminó (el canal ya no está en vivo).")); return 0; }
    snprintf(purl, sizeof(purl), "%s", murl);
    {   /* v1.3: url solo se pisa si la maestra abrio bien (si no, quedaba la URL de la maestra como "lista") */
        static char nu[8192];
        if (!open_master(purl, nu, sizeof(nu))) return 0;
        snprintf(url, usz, "%s", nu);
        return 1;
    }
}

/* v1.3 (de KickWii): vuelve a pedir la lista maestra (con token nuevo si hay companion/directo)
   y elige variante otra vez; espera creciente si se repite seguido */
static int remaster(char *url, int usz, const char *why) {
    static u64 last_rm = 0; static int rm_streak = 0;
    u64 now = gettime();
    if (last_rm && ticks_to_millisecs(now - last_rm) < 15000) { if (rm_streak < 4) rm_streak++; } else rm_streak = 0;
    last_rm = now;
    if (rm_streak) {
        int k, ms = 1000 << rm_streak;          /* 2, 4, 8, 16 s */
        for (k = 0; k < ms / 50 && !abort_req; k++) usleep(50000);
        if (abort_req) return 0;
        last_rm = gettime();
    }
    dlog("hls: vuelvo a la lista maestra (%s)", why);
    if (refresh_api[0] && refresh_token(url, usz)) return 1;
    if (abort_req) return 0;
    {
        static char nu[8192];
        if (!open_master(purl, nu, sizeof(nu))) return 0;
        snprintf(url, usz, "%s", nu);
        return 1;
    }
}

static void *net_thread_body(void *arg) {
    static char url[8192], segu[4096], cur_map[4096], mapu[4096];
    unsigned char *last_init = NULL; int last_init_n = 0;
    mem_t m;
    int fails = 0, slow = 0, cpu_d0 = 0, cpu_f0 = 0, cpu_s0 = 0, seg_streak = 0, behind = 0;
    cur_map[0] = 0; segs_since_init = 0;
    u64 cpu_t = 0, behind_t = 0, end_t = 0;
    long long next_seq = -1, last_end = -1;
    int last_short_ad = 0;
    /* v1.8.1: rendimiento de la red y cortes de audio repetidos (ver mas abajo) */
#define GP_N 6       /* segmentos en la ventana (~12 s) */
#define GP_PCT 90    /* % del tiempo real que la red puede pasar bajando (lista + segmentos) antes de bajar a 160p */
    u32 gp_busy[GP_N], gp_dur[GP_N], gp_list_ms = 0; int gp_i = 0, gp_n = 0;   /* gp_list_ms: lo que tardo la ultima lista que respondio */
    u64 st_hist[3] = { 0, 0, 0 }; int st_hi = 0, st_seen = n_starve;
    (void)arg;
    { int i; for (i = 0; i < LFD; i++) { list_fd[i] = -1; seg_fd[i] = -1; } }
    nc = curl_easy_init();
    nc_list = curl_easy_init();
    if (!nc || !nc_list) {
        if (nc) { curl_easy_cleanup(nc); nc = NULL; }
        if (nc_list) { curl_easy_cleanup(nc_list); nc_list = NULL; }
        snprintf(perr, sizeof(perr), T("No se pudo iniciar libcurl.")); pstate = TP_ERROR; net_eof = 1; return NULL;
    }
    {
        static char eb[2][CURL_ERROR_SIZE];
        CURL *hs[2] = { nc, nc_list };
        for (int hi = 0; hi < 2; hi++) {
            CURL *h = hs[hi];
            sh_curl_common(h, eb[hi]);
            curl_easy_setopt(h, CURLOPT_OPENSOCKETFUNCTION, tp_open_sock);
            curl_easy_setopt(h, CURLOPT_OPENSOCKETDATA, hi ? (void *)1 : NULL);
            curl_easy_setopt(h, CURLOPT_CLOSESOCKETFUNCTION, tp_close_sock);
            curl_easy_setopt(h, CURLOPT_WRITEFUNCTION, mem_wr);
            curl_easy_setopt(h, CURLOPT_NOPROGRESS, 0L);
            curl_easy_setopt(h, CURLOPT_XFERINFOFUNCTION, net_prog);
            curl_easy_setopt(h, CURLOPT_LOW_SPEED_LIMIT, 2000L);
            curl_easy_setopt(h, CURLOPT_LOW_SPEED_TIME, vod_mode ? 8L : 6L);
            curl_easy_setopt(h, CURLOPT_FORBID_REUSE, 0L);
            curl_easy_setopt(h, CURLOPT_FRESH_CONNECT, 0L);
            curl_easy_setopt(h, CURLOPT_TCP_KEEPALIVE, 1L);
            curl_easy_setopt(h, CURLOPT_TCP_KEEPIDLE, 20L);
            curl_easy_setopt(h, CURLOPT_MAXAGE_CONN, 600L);
            curl_easy_setopt(h, CURLOPT_MAXCONNECTS, 5L);
            curl_easy_setopt(h, CURLOPT_CONNECTTIMEOUT, 10L);
            curl_easy_setopt(h, CURLOPT_TIMEOUT, 25L);
            curl_easy_setopt(h, CURLOPT_NOSIGNAL, 1L);
            curl_easy_setopt(h, CURLOPT_DNS_CACHE_TIMEOUT, 600L);
            curl_easy_setopt(h, CURLOPT_BUFFERSIZE, 16L * 1024);
            curl_easy_setopt(h, CURLOPT_ACCEPT_ENCODING, "");
        }
    }

    snprintf(pstatus, sizeof(pstatus), n_restart ? T("Reconectando...") : T("Conectando..."));
    if (vod_mode == 2) {
        /* Clip (v1.2): MP4 progresivo (moov al principio) bajado por rangos de 512 KB; cada rango entra
           a la misma cola que los segmentos HLS y el demuxer mov lo lee en orden (sin seek hacia atras). */
        const long CH = 512 * 1024; long long off = 0; int cf = 0;
        snprintf(variant_info, sizeof(variant_info), "MP4"); sd_stream = 1;
        snprintf(pstatus, sizeof(pstatus), T("Cargando..."));
        while (!abort_req) {
            char rg[64]; mem_t s;
            while (!abort_req && (sq_count >= 3 || sq_bytes > 8 * 1024 * 1024)) usleep(20000);
            if (abort_req) break;
            snprintf(rg, sizeof(rg), "%lld-%lld", off, off + CH - 1);
            curl_easy_setopt(nc, CURLOPT_RANGE, rg);
            if (!fetch_x(purl, &s, 24 * 1024 * 1024, 25000L, 1)) {
                if (last_code == 416) break;                 /* pedido despues del final: termino */
                if (abort_req || last_code == 401 || last_code == 403 || ++cf >= 4) { curl_easy_setopt(nc, CURLOPT_RANGE, NULL); goto fail; }
                net_sleep_ms(700); continue;
            }
            cf = 0; wr_u64(&last_seg_t, gettime());
            sq_push(s.d, (int)s.n); off += s.n;
            if (last_code != 206 || (long)s.n < CH) break;   /* 200 = archivo entero; rango corto = final */
        }
        curl_easy_setopt(nc, CURLOPT_RANGE, NULL);
        playlist_complete = 1; net_eof = 1;
        curl_easy_cleanup(nc); nc = NULL;
        curl_easy_cleanup(nc_list); nc_list = NULL;
        hedge_stop();
        return NULL;
    }
    if (!open_master(purl, url, sizeof(url))) {
        if (abort_req || !(last_code == 403 || last_code == 401) || !refresh_token(url, sizeof(url))) goto fail;
    }
    {
        int w = 0, h = 0; char *x = strchr(variant_info, 'x');
        if (x) { w = atoi(variant_info); h = atoi(x + 1); }
        sd_stream = !w || (w * h <= 640 * 368);
        if (lim_h) sd_stream = 1;
    }
    snprintf(pstatus, sizeof(pstatus), T("Cargando..."));
    wr_u64(&last_seg_t, gettime());
    while (!abort_req) {
        if (force_reinit && cur_map[0]) {
            force_reinit = 0; cur_map[0] = 0;
            free(last_init); last_init = malloc(1); last_init_n = -1;   /* el proximo init se toma como distinto */
        }
        if (force_refresh && refresh_api[0]) {
            force_refresh = 0;
            if (!refresh_token(url, sizeof(url))) goto fail;
            snprintf(pstatus, sizeof(pstatus), T("Cargando..."));
        }
        DW(net, "lista");
        const char *lurl = url;
#ifdef HOME_DEMO
        {   /* solo pruebas (r19): "prueba-colgar.txt" = segundos (desde el primer play) en que el siguiente pedido de la lista va a un
               servidor que acepta y nunca responde (127.0.0.1:18080 en la caja), como el curl=28 de sae12.playlist.ttvnw.net */
            static double hat[8]; static int nh = -1, hi = 0; static u64 h0 = 0;
            if (nh < 0) { char b[80] = ""; nh = 0; if (sh_cfg_read("prueba-colgar.txt", b, sizeof b)) { char *q = b; while (nh < 8 && *q) { double v = strtod(q, &q); if (v <= 0) break; hat[nh++] = v; } } }
            if (!h0) h0 = gettime();
            /* "prueba-colgarbajo.txt" = N: los primeros N pedidos de la lista con poco colchon (audio < 70 blq), desde los 60 s */
            static int nb = -1, bi = 0;
            if (nb < 0) { char b[16] = ""; nb = 0; if (sh_cfg_read("prueba-colgarbajo.txt", b, sizeof b)) nb = atoi(b); }
            static u64 blast = 0;   /* r20: un cuelgue por vez (antes los N salian seguidos: 3 pedidos colgados = 6 s sin lista) */
            if (!vod_mode && bi < nb && ticks_to_millisecs(gettime() - h0) > 60000 && (!blast || ticks_to_millisecs(gettime() - blast) > 45000) && has_audio && full_blocks() < 70 && vq_count() < 90) { bi++; blast = gettime(); lurl = "http://127.0.0.1:18080/colgado.m3u8"; dlog("prueba: lista colgada con poco colchon #%d | audio %d blq vq %d sq %d", bi, full_blocks(), vq_count(), sq_count); }
            else
            if (!vod_mode && hi < nh && ticks_to_millisecs(gettime() - h0) / 1000.0 >= hat[hi]) { hi++; lurl = "http://127.0.0.1:18080/colgado.m3u8"; dlog("prueba: lista colgada #%d (t %.1f s) | audio %d blq vq %d sq %d", hi, ticks_to_millisecs(gettime() - h0) / 1000.0, full_blocks(), vq_count(), sq_count); }
        }
#endif
        u64 lt0 = gettime();
        list_fails_now = fails;
        int lok;
        {   /* r22: reintento que, si tambien se colgara, dejaria menos de 1,5 s de audio: lista doble (ver fetch_list_h) */
            long ltmo = list_tmo_live(), ams = has_audio ? (long)(full_blocks() * (BLKFR * 1000L / 48000)) : 99999L;
            if (!vod_mode && fails > 0 && has_audio && voice_on && (fails >= 2 || ams < ltmo + 2500)) {   /* r24: antes ltmo + 1500; r25: desde el 2do fallo seguido siempre (con el anillo casi lleno, 118-126 blq, el umbral absoluto dejaba sin cobertura al 3er cuelgue): el 3er cuelgue seguido (audio ~4 s) esperaba el tope entero de ltmo y dejaba el colchon para el 4to en ~1 s */
                long hms = ams / 4; if (hms < 900) hms = 900; if (hms > 1500) hms = 1500;   /* r24: ams/8, 200-500 ms (antes ams/6, 250-500) */   /* r23: antes ams/4 (250-800): con 2 s de audio la segunda conexion salia a ~500-630 ms y el rescate dejaba ~1,3 s */
                lok = fetch_list_h(lurl, url, &m, ltmo, hms);
            } else lok = fetch_list(lurl, &m);
        }
        if (!vod_mode && lok) gp_list_ms = ticks_to_millisecs(gettime() - lt0);
        if (!lok) {
            if (abort_req) break;
            /* 403/401/404 en la lista: casi siempre token vencido -> renovar. r19: en vivo, timeouts (sin codigo) recien al 4to seguido
               (antes al 2do: con el timeout de 3 s un pedido colgado suelto no debe disparar una renovacion de token) */
            if (refresh_api[0] && (last_code == 403 || last_code == 401 || last_code == 404 || fails >= (vod_mode ? 2 : 5))) {
                if (refresh_token(url, sizeof(url))) { fails = 0; next_seq = -1; snprintf(pstatus, sizeof(pstatus), T("Cargando...")); continue; }
                goto fail;
            }
            if (++fails >= 6) {
                /* v1.3: antes error directo; ahora una vuelta a la maestra (companion/usher) antes de rendirse */
                if (abort_req || vod_mode || !remaster(url, sizeof(url), "6 fallos de lista")) goto fail;
                fails = 0; next_seq = -1;
            }
            /* r19: en vivo el primer reintento sale enseguida (100 ms); despues 1 s como antes */
            if (!vod_mode) dlog("hls: lista fallo en %u ms (curl %d http %ld, seguidos %d) | audio %d blq vq %d sq %d", (unsigned)ticks_to_millisecs(gettime() - lt0), last_curl, last_code, fails, full_blocks(), vq_count(), sq_count);
            /* r22: con el audio por secarse (< 2 s) el 4to reintento en adelante espera 250 ms (antes 1 s: en r22-H0 ese segundo
               era parte del corte); cada intento colgado ya dura >= 1,3 s, asi que no hay tormenta */
            if (!vod_mode && fails <= 2) usleep(20000);
            else if (!vod_mode && has_audio && full_blocks() < 47) net_sleep_ms(250);
            else net_sleep_ms(1000);   /* r20: el primer reintento sale ya (antes 100 ms) */
            continue;
        }
#ifdef HOME_DEMO
        if (!vod_mode) { u32 lms = ticks_to_millisecs(gettime() - lt0); if (lms > ps_list_max) ps_list_max = lms; if (fails) dlog("hls: lista ok tras fallo en %u ms | audio %d blq vq %d", (unsigned)lms, full_blocks(), vq_count()); }
#endif
        static char base[4096]; snprintf(base, sizeof(base), "%s", eff_url);
        char *p = (char *)m.d, *l, *map_now = NULL;
        int td = 6, endlist = 0, nseg = 0, i;
#ifdef HOME_DEMO
        int ndisc_tag = 0; static int ndr_log = 0, pdt_log = 0;
#endif
        long long seq0 = 0;
        static char *seg_uri[16384], *seg_map[16384];
        double xinf = 0; int xad = 0;
        static char seg_ad[16384];   /* r20: segmento de anuncio (#EXTINF:2.000,Amazon|... ; el vivo dice ",live") */
        while ((l = next_line(&p))) {
#ifdef HOME_DEMO
            if (!strncmp(l, "#EXT-X-DISCONTINUITY", 20)) ndisc_tag++;
            else if (!strncmp(l, "#EXT-X-DATERANGE", 16) && ndr_log < 6) { ndr_log++; dlog("lista: %.230s", l); }
            else if (!strncmp(l, "#EXT-X-PROGRAM-DATE-TIME", 24) && !pdt_log) { pdt_log = 1; dlog("lista: %.60s", l); }
#endif
            if (!strncmp(l, "#EXTINF:", 8)) { const char *c = strchr(l, ','); xinf = atof(l + 8); xad = c && c[1] && strncmp(c + 1, "live", 4) != 0; }
            else if (!strncmp(l, "#EXT-X-TARGETDURATION:", 22)) td = atoi(l + 22);
            else if (!strncmp(l, "#EXT-X-MEDIA-SEQUENCE:", 22)) seq0 = atoll(l + 22);
            else if (!strncmp(l, "#EXT-X-ENDLIST", 14)) endlist = 1;
            else if (!strncmp(l, "#EXT-X-KEY:", 11) && !strstr(l, "METHOD=NONE")) {
                snprintf(perr, sizeof(perr), T("Transmisión cifrada (DRM/AES): no compatible."));
                LST_DONE(m); goto fail;
            } else if (!strncmp(l, "#EXT-X-MAP:", 11)) {
                /* fMP4 (Twitch): segmento de inicializacion (moov). Sin BYTERANGE. */
                char *u = strstr(l, "URI=\"");
                if (!u || strstr(l, "BYTERANGE")) { snprintf(perr, sizeof(perr), T("Formato fMP4 no compatible (EXT-X-MAP con BYTERANGE).")); LST_DONE(m); goto fail; }
                u += 5; u[strcspn(u, "\"")] = 0;
                map_now = u;
            } else if (l[0] && l[0] != '#') {
                if(nseg>=16384){snprintf(perr,sizeof(perr),T("Lista HLS demasiado grande para Wii"));LST_DONE(m);goto fail;}
                seg_dur[nseg]=xinf>0?xinf:td;xinf=0;seg_ad[nseg]=(char)(xad&&!vod_mode);xad=0;seg_map[nseg]=map_now;seg_uri[nseg++]=l;
            }
        }
        if (td < 1) td = 1;
        if (td > 20) td = 20;
        fails = 0;
#ifdef HOME_DEMO
        { static u64 lp = 0; static long long lseq = -1; if (lseq != seq0 + nseg || ticks_to_millisecs(gettime() - lp) > 10000) { lp = gettime(); lseq = seq0 + nseg;
            dlog("lista: seq0 %lld nseg %d td %d next %lld (colchon %lld seg) disc %d | sq %d vq %d audio %d", seq0, nseg, td, next_seq, next_seq >= 0 ? seq0 + nseg - next_seq : -1LL, ndisc_tag, sq_count, vq_count(), full_blocks()); } }
#endif
        if (!nseg) { LST_DONE(m); net_sleep_ms(1000); continue; }
        /* v1.3 (de KickWii): lista congelada (el CDN sigue dando la misma lista) -> volver a la maestra */
        if (!vod_mode) {
            u64 now = gettime();
            u32 lim = td * 3000 < 15000 ? 15000 : td * 3000;
            if (seq0 + nseg > last_end) { last_end = seq0 + nseg; end_t = now; }
            else if (!endlist && end_t && ticks_to_millisecs(now - end_t) > lim) {
                LST_DONE(m);
                dlog("hls: la lista no avanza hace %u ms (seq %lld)", (unsigned)ticks_to_millisecs(now - end_t), last_end);
                if (!remaster(url, sizeof(url), "lista congelada") && abort_req) goto fail;
                next_seq = -1; last_end = -1; end_t = gettime();
                continue;
            }
        }
        /* v1.3: el vivo se fue mas alla de lo bajado (la red no da): 2 veces en 1 min -> 160p */
        if (!vod_mode && next_seq >= 0 && next_seq < seq0 && pause_seen) {
            dlog("hls: tras la pausa el vivo siguio %lld segmentos: salto al vivo", seq0 - next_seq);
            pause_seen = 0; live_delay = 0;
        } else if (!vod_mode && next_seq >= 0 && next_seq < seq0) {
            u64 now = gettime();
            dlog("hls: atrasado %lld segmentos, salto al vivo", seq0 - next_seq);
            if (behind_t && ticks_to_millisecs(now - behind_t) < 60000) behind++; else behind = 1;
            behind_t = now;
            if (behind >= 2 && fallback_url[0]) slow = 3;
        }
        if (!paused && next_seq >= seq0) pause_seen = 0;
        if (vod_mode == 1 && endlist) { double t = 0; int k; for (k = 0; k < nseg; k++) t += seg_dur[k]; vod_total = t; }
        if (next_seq < 0 || next_seq < seq0 || next_seq > seq0 + nseg + 2) {
            int back = td >= 8 ? 2 : 3;
            if (!vod_mode && !endlist && !SINVEL) {   /* r21: en vivo empezar con >= LIVE_START_S de segmentos por delante (2 s -> 6) */
                double a = 0; int k = nseg; while (k > 0 && a < LIVE_START_S) a += seg_dur[--k];
                back = nseg - k; if (back < 3) back = 3;
            }
#ifdef HOME_DEMO
            { static int db = -2; if (db == -2) { char bb[8] = ""; db = sh_cfg_read("prueba-borde.txt", bb, sizeof bb) ? atoi(bb) : -1; } if (db > 0) back = db; }   /* solo pruebas: empezar a N segmentos del borde en vivo (1 = sin colchon) */
#endif
            next_seq = (vod_mode||endlist)?seq0:seq0+(nseg>back?nseg-back:0);
            if (vod_mode == 1 && seek_target >= 0) {   /* buscar: empezar en el segmento que contiene el punto */
                double t = 0, want = seek_target; int k = 0;
                while (k < nseg - 1 && t + seg_dur[k] <= want) t += seg_dur[k++];
                next_seq = seq0 + k; seek_base = t; skip_rel = want - t; seek_target = -1;
                dlog("vod: buscar %.1f s -> segmento %d (%.1f s), descartar %.1f s", want, k, t, skip_rel);
            }
        }
        {   /* v1.8.1: 3 cortes de audio en 2 min en vivo (sin contar pausas) = la Wii no llega con esta calidad (red o CPU): 160p */
            int ns = n_starve;
            u64 now = gettime();
            while (st_seen != ns) { st_seen++; if (!(rd_u64(&unpause_t) && ticks_to_millisecs(now - rd_u64(&unpause_t)) < 4000)) { st_hist[st_hi] = now; st_hi = (st_hi + 1) % 3; } }
            if (!vod_mode && fallback_url[0] && !paused) {
                int k, c = 0;
                for (k = 0; k < 3; k++) if (st_hist[k] && ticks_to_millisecs(now - st_hist[k]) < 120000) c++;
                if (c >= 3) { dlog("hls: 3 cortes de audio en 2 min -> 160p"); slow = 3; memset(st_hist, 0, sizeof st_hist); }
            }
        }
        int got = 0, need_master = 0;
        for (i = (int)(next_seq - seq0); i < nseg && !abort_req; i++) {
            if (slow >= 3 && fallback_url[0]) break;
            DW(net, "cola-llena"); while (!abort_req && (sq_count >= (vod_mode || SINVEL ? 3 : SQ_LIVE_MAX) || sq_bytes > SQ_LIVE_BYTES)) usleep(20000);   /* r21: en vivo 5 (colchon de hasta ~15 s); v1.8.4: 7 */
            DW(net, "seg");
            if (abort_req) break;
            if (seg_map[i]) {
                resolve(base, seg_map[i], mapu, sizeof(mapu));
                if (strcmp(mapu, cur_map)) {
                    mem_t im;
                    if (!fetch_init(mapu, &im) && (abort_req || !fetch_init(mapu, &im))) { LST_DONE(m); goto fail; }
                    snprintf(cur_map, sizeof(cur_map), "%s", mapu);
                    if (last_init && last_init_n == (int)im.n && !memcmp(last_init, im.d, im.n)) {
                        sp_free(im.d);                       /* mismo init con otra URL (token renovado): seguir igual */
                    } else {
                        sq_wait_room(last_init ? 2 : 1, (int)im.n);   /* v1.8.4 r2: marcador (si hay) + init */
                        if (abort_req) { sp_free(im.d); break; }   /* v1.8.4 r3: se corto mientras esperaba: no encolar el init (se libera aca, pool sp_*) */
                        if (last_init) sq_push(NULL, 0);     /* init distinto (anuncio o cambio de calidad): reabrir demuxer */
                        free(last_init);
                        last_init = malloc(im.n); last_init_n = (int)im.n;
                        if (last_init) memcpy(last_init, im.d, im.n);
                        sq_push(im.d, (int)im.n);
                        segs_since_init = 0;
                    }
                }
            }
            /* en vivo fMP4 el demuxer mov agrega una entrada de indice por muestra (y un
               item de frag_index por moof) que nunca se liberan; sus arrays crecen con
               av_fast_realloc de a ~6% y dejan huecos en el heap (MEM2 bajaba 0,4-1 MB/min).
               Cada REOPEN_SEGS segmentos se vuelve a mandar el mismo init para que el demuxer
               se reabra con el indice vacio (los decodificadores se conservan: ver dmx_thread). */
            if (seg_map[i] && last_init && last_init_n > 0 && !vod_mode) {
                /* v1.3: cada REOPEN_SEGS, pero solo con colchon (audio >= ~0,5 s y video en cola) */
                if (++segs_since_init >= REOPEN_SEGS &&
                    (segs_since_init >= REOPEN_SEGS_MAX || ((!has_audio || full_blocks() >= 12) && (!has_video || vq_count() >= 8)))) {
                    unsigned char *ic = sp_alloc(last_init_n);
                    if (ic) { memcpy(ic, last_init, last_init_n); sq_wait_room(2, last_init_n);
                        if (abort_req) { sp_free(ic); break; }   /* v1.8.4 r3: se corto mientras esperaba: no encolar marcador + init (ic es sp_alloc) */
                        sq_push(NULL, 0); sq_push(ic, last_init_n); n_soft_reopen++; }   /* v1.8.4 r2 */
                    segs_since_init = 0;
                }
            }
            /* r24/r25 (Ronda 27 nota 2, Ronda 28 nota 4): tras un cuelgue de la lista quedan 4-5 segmentos por bajar; pedidos seguidos (descifrado
               TLS + demux a prioridad 70-72) dejaban al decodificador sin CPU ~500 ms (hueco de video de 266 ms). Del 2do segmento de la tanda
               en adelante se deja respirar 200 ms al video y a la UI antes de cada pedido, pero solo con >= 1,5 s de audio en el anillo
               (36 bloques): con menos audio se baja a todo vapor, la prioridad es no cortar el sonido. */
            /* v1.8.1: el respiro solo con >= 6 s de colchon (audio + cola); antes con 1,5 s de audio: justo despues de un cuelgue, cuando hay que
               rellenar, cada segmento de la tanda esperaba 200 ms (hasta ~1 s perdido) y en la Wii real eso terminaba en un segundo corte. */
            if (!vod_mode && got >= 1 && has_video && has_audio && pstate == TP_PLAYING && full_blocks() * (double)BLKFR / 48000.0 + sq_dur >= 6.0) usleep(200000);
            resolve(base, seg_uri[i], segu, sizeof(segu));
            mem_t s;
            u64 ts0 = gettime();
            const char *surl = segu;
#ifdef HOME_DEMO
            {   /* solo pruebas (r19): "prueba-colgarseg.txt" = segundos en que el primer intento del siguiente segmento va al servidor que nunca responde */
                static double sat[8]; static int ns = -1, si = 0; static u64 s0 = 0;
                if (ns < 0) { char b[80] = ""; ns = 0; if (sh_cfg_read("prueba-colgarseg.txt", b, sizeof b)) { char *q = b; while (ns < 8 && *q) { double v = strtod(q, &q); if (v <= 0) break; sat[ns++] = v; } } }
                if (!s0) s0 = gettime();
                if (si < ns && ticks_to_millisecs(gettime() - s0) / 1000.0 >= sat[si]) { si++; surl = "http://127.0.0.1:18080/colgado.mp4"; dlog("prueba: segmento colgado #%d | audio %d blq vq %d sq %d", si, full_blocks(), vq_count(), sq_count); }
            }
#endif
            int sok = fetch_seg(surl, &s);
            for (int rt = 0; !sok && rt < 2 && !abort_req && last_code != 403 && last_code != 401 && last_code != 404; rt++) {
                net_sleep_ms(250);
                sok = !abort_req && fetch_seg(segu, &s);
            }
            if (sok) {
                /* red lenta: si 3 segmentos seguidos tardan mas del 85% de su duracion, bajar a 160p */
                u32 ms = ticks_to_millisecs(gettime() - ts0);
#ifdef HOME_DEMO
                ps_seg_n++; if ((int)ms > ps_seg_max) ps_seg_max = ms; if (ms > (u32)(td * 700)) ps_seg_slow++;
#endif
#ifdef HOME_DEMO
                dlog("seg %lld dur %.2f %u ms %d B%s", seq0 + i, seg_dur[i], (unsigned)ms, (int)s.n, seg_map[i] && strcmp(seg_map[i], cur_map) ? " (init distinto)" : "");
#endif
                /* v1.8.1: antes "ms > td * 850" con td = TARGETDURATION. Twitch publica TARGETDURATION 5-6 con segmentos de 2 s, asi que
                   el umbral era 4,25-5,1 s por segmento de 2 s: una red que tardaba 2,5 s en bajar 2 s de video (no alcanza) nunca bajaba
                   a 160p y el audio se secaba cada pocos segundos para siempre. Ahora se compara con la duracion real del segmento. */
                double sd = seg_dur[i];
                if (!isfinite(sd) || sd <= 0.2 || sd > 60.0) sd = td;   /* EXTINF roto/infinito: TARGETDURATION (ya acotado a 1-20 s) */
                u32 dms = (u32)(sd * 1000.0);                            /* <= 60000: dms * 85 no desborda */
                if (fallback_url[0] && ms > dms * 85 / 100) slow++; else slow = 0;
                if (!vod_mode) {   /* v1.8.1: ventana de rendimiento de los ultimos GP_N segmentos: lo que tardo cada segmento, mas la lista que
                                      lo trajo (solo el primero de cada tanda; las listas de espera en el borde sin segmentos nuevos no cuentan) */
                    gp_busy[gp_i] = ms + (got == 0 ? gp_list_ms : 0); gp_dur[gp_i] = dms;
                    gp_i = (gp_i + 1) % GP_N; if (gp_n < GP_N) gp_n++;
                    if (fallback_url[0] && gp_n == GP_N && pstate == TP_PLAYING && !paused) {
                        u32 b = 0, dd = 0; int k;
                        for (k = 0; k < GP_N; k++) { b += gp_busy[k]; dd += gp_dur[k]; }
                        if ((u64)b * 100 > (u64)dd * GP_PCT) { dlog("hls: la red baja %u ms de video en %u ms (%u%%) -> 160p", dd, b, dd ? b * 100 / dd : 0); slow = 3; }
                    }
                }
                if (!seg_map[i] && s.n >= 188 && s.d[0] != 0x47) {
                    /* buscar el primer byte de sincronia TS */
                    size_t o = 0;
                    while (o + 188 < s.n && !(s.d[o] == 0x47 && s.d[o + 188] == 0x47)) o++;
                    if (o + 188 >= s.n) { sp_free(s.d); snprintf(perr, sizeof(perr), T("El segmento no es MPEG-TS.")); LST_DONE(m); goto fail; }
                    memmove(s.d, s.d + o, s.n - o); s.n -= o;
                }
                net_ad = seg_ad[i];
                net_dur_next = seg_dur[i];
                { double a = 0; int j; for (j = i + 1; j < nseg; j++) a += seg_dur[j]; net_ahead_s = vod_mode ? 0 : a; }   /* r21: publicados sin bajar */
                sq_wait_room(1, (int)s.n);            /* v1.8.4 r2: no pasar 7 entradas / 10 MB */
                if (abort_req) { sp_free(s.d); break; }   /* v1.8.4 r3: se corto mientras esperaba: no encolar el segmento (fetch_seg usa pool sp_*) */
                sq_push(s.d, (int)s.n);
                last_short_ad = seg_ad[i] && seg_dur[i] < 1.0;   /* r20: ultimo pedazo de un anuncio: el vivo esta por aparecer */
#ifdef HOME_DEMO
                { static int la = -1; if (la != seg_ad[i]) { dlog("hls: segmento %lld es %s", seq0 + i, seg_ad[i] ? "ANUNCIO" : "vivo"); la = seg_ad[i]; } }
#endif
                got++; seg_streak = 0;
                wr_u64(&last_seg_t, gettime());
            } else if (!abort_req && !vod_mode) {
                if (++seg_streak >= 3) { need_master = 1; next_seq = seq0 + i + 1; break; }   /* v1.3 */
            }
            next_seq = seq0 + i + 1;
            /* CPU (v1.3, como KickWii): si en 8 s (antes 12) se descarta mas del 40% de los cuadros
               o se muestran menos de 4 cuadros/s, la Wii no llega con 360p: bajar a 160p */
            if (fallback_url[0] && has_video && pstate == TP_PLAYING) {
                u64 now = gettime();
                u64 lpc = rd_u64(&last_pic_call), tlj = rd_u64(&tl_jump_t);
                if (ticks_to_millisecs(now - lpc) > 300 || paused || (rd_u64(&unpause_t) && ticks_to_millisecs(now - rd_u64(&unpause_t)) < 4000) || (tlj && ticks_to_millisecs(now - tlj) < 8000)) cpu_t = 0;   /* menu abierto o pausa: no medir */
                else if (!cpu_t) { cpu_t = now; cpu_d0 = ndropped; cpu_f0 = nframes; cpu_s0 = nshown; }
                else if (ticks_to_millisecs(now - cpu_t) >= 8000) {
                    int dd = ndropped - cpu_d0, ff = nframes - cpu_f0, ss = nshown - cpu_s0;
                    if (dd > 70 && dd * 100 > ff * 40) slow = 3;
                    if (ss < 32 && dd > 20) slow = 3;
                    if (slow >= 3) dlog("cpu: 8 s con %d decodificados, %d descartados, %d mostrados -> 160p", ff, dd, ss);
                    cpu_t = now; cpu_d0 = ndropped; cpu_f0 = nframes; cpu_s0 = nshown;
                }
            }
            if (slow >= 3 && fallback_url[0]) break;
            /* la URL del segmento cambio la URL efectiva: recuperar la de la lista */
        }
        LST_DONE(m);
        if (slow >= 3 && fallback_url[0]) {
            dlog("hls: red/CPU lenta (td %d s) -> %dp", td, fallback_h);
            snprintf(url, sizeof(url), "%s", fallback_url);
            snprintf(variant_info, sizeof(variant_info), T("%dp (auto, liviano)"), fallback_h);
            cur_h = fallback_h; fallback_url[0] = 0; slow = 0; n_downgrade++; gp_n = 0; gp_list_ms = 0;
            last_end = -1; end_t = 0; cpu_t = 0;
            if (lim_h && !lowq) lowq = 1;   /* al renovar la lista no volver a 360p (otro tiron de 8 s) */
            continue;
        }
        if (need_master) {
            dlog("hls: 3 segmentos seguidos fallaron (http %ld)", last_code);
            seg_streak = 0; gp_n = 0; gp_list_ms = 0;
            if (!remaster(url, sizeof(url), "segmentos fallan") && abort_req) goto fail;
            next_seq = -1; last_end = -1; end_t = 0;
            continue;
        }
        if (endlist && next_seq >= seq0 + nseg) { playlist_complete=1;net_eof = 1; break; }
        if (!got) {
            int k, wait = td * 500;        /* media duracion de segmento */
            if (wait < 1000) wait = 1000;
            /* v1.6: en vivo, con TARGETDURATION 6 (anuncios intercalados, canales con segmentos largos) se esperaba 3 s entre listas y un
               segmento nuevo se levantaba hasta 3 s tarde: justo en el borde en vivo (fin de un anuncio) eso era el corte. Ahora 1 s, y
               0,25 s cuando el audio ya se esta quedando sin colchon. */
            if (!vod_mode) { wait = (next_seq >= 0 && seq0 + nseg - next_seq <= 1) ? 500 : 1000; if (starved || full_blocks() < 24 || last_short_ad) wait = 250; }
            for (k = 0; k < wait / 50 && !abort_req; k++) usleep(50000);
        }
    }
    net_eof = 1;
    free(last_init);
    free(lst_buf); lst_buf = NULL; lst_cap = 0;
    curl_easy_cleanup(nc); nc = NULL;
    curl_easy_cleanup(nc_list); nc_list = NULL;
    hedge_stop();
    return NULL;
fail:
    if (!abort_req) { pstate = TP_ERROR; if (!perr[0]) snprintf(perr, sizeof(perr), T("No se pudo abrir la transmisión.")); }
    net_eof = 1;
    free(last_init);
    free(lst_buf); lst_buf = NULL; lst_cap = 0;
    curl_easy_cleanup(nc); nc = NULL;
    curl_easy_cleanup(nc_list); nc_list = NULL;
    hedge_stop();
    return NULL;
}

/* ================================================================== demux + audio */
static int io_read(void *o, uint8_t *b, int sz) {
    (void)o;
    /* despues de la marca de init nuevo, EOF "pegajoso": el demuxer viejo no debe
       comerse el init ni los fragmentos que siguen (son para el demuxer nuevo) */
    if (reopen_req) return AVERROR_EOF;
    while (!abort_req) {
        if (rd_seg && rd_pos < rd_seg->n) {
            int k = rd_seg->n - rd_pos;
            if (k > sz) k = sz;
            memcpy(b, rd_seg->d + rd_pos, k);
            rd_pos += k;
            return k;
        }
        if (rd_seg) { sp_free(rd_seg->d); free(rd_seg); rd_seg = NULL; }
        rd_seg = sq_pop(); rd_pos = 0;
        if (rd_seg && rd_seg->n > 0) dmx_ad = rd_seg->ad;
        if (rd_seg && rd_seg->n == 0) { free(rd_seg); rd_seg = NULL; reopen_req = 1; return AVERROR_EOF; }
        if (rd_seg) continue;
        if (net_eof) return AVERROR_EOF;
        /* v1.8.4: el vivo espera ~3 s de audio para arrancar; si el origen deja de entregar, el plazo de 5 s se cumple aca */
        if (!voice_on && !paused && rd_u64(&first_pcm_t) && full_blocks() > 0 && live_start_ready()) { voice_start(); pstate = TP_PLAYING; }
        audio_resume_check();
        DW(dmx, "io-espera"); usleep(5000);
    }
    return AVERROR_EXIT;
}
static int io_interrupt(void *o) { (void)o; return abort_req; }

static void vq_push(AVPacket *pk) {
    int key = (pk->flags & AV_PKT_FLAG_KEY) != 0;
    if (vq_needkey && !key) { ndropped++; return; }
    if (vq_count() >= VQ_MAX - 1 || vq_bytes > 5 * 1024 * 1024) { vq_needkey = 1; ndropped++; return; }
    vq_needkey = 0;
    AVPacket *c = av_packet_clone(pk);
    if (!c) return;
    c->pos = vgen;                       /* generacion de vpar con la que hay que decodificarlo */
    vq[vq_w] = c;
    LWP_MutexLock(mtx); vq_bytes += c->size; LWP_MutexUnlock(mtx);
    vq_w = (vq_w + 1) % VQ_MAX;
}

/* espera el primer segmento y mira si es MPEG-TS (0x47) o fMP4 (ftyp/moov/styp) */
static const char *detect_format(void) {
    while (!abort_req) {
        seg_t *h;
        LWP_MutexLock(mtx);
        h = (rd_seg && rd_pos < rd_seg->n) ? rd_seg : sq_head;
        int n = h ? h->n : -1;
        unsigned char b[8] = { 0 };
        if (h && n >= 8) memcpy(b, h->d + (h == rd_seg ? rd_pos : 0), 8);
        LWP_MutexUnlock(mtx);
        if (n >= 8) {
            if (!memcmp(b + 4, "ftyp", 4) || !memcmp(b + 4, "moov", 4) || !memcmp(b + 4, "styp", 4)) return "mov";
            return "mpegts";
        }
        if (n == 0) { seg_t *x = sq_pop(); if (x) { sp_free(x->d); free(x); } continue; }   /* marca suelta */
        if (net_eof) return NULL;
        usleep(5000);
    }
    return NULL;
}

static void *dmx_thread_body(void *arg) {
    AVFormatContext *fc = NULL;
    AVIOContext *io = NULL;
    AVCodecContext *ac = NULL;
    aconv_t conv = { 0 };
    AVPacket *pk = NULL; AVFrame *fr = NULL;
    int ai = -1, vi = -1, opened = 0;
    static short outbuf[8192 * 2];
    double a_next = -1;
    /* v1.6: linea de tiempo continua en vivo. Anuncios intercalados (publicidad de Twitch) y empalmes traen PTS que saltan (+29 s, o a
       la hora real del canal, ~37000 s) y el audio y el video no cortan en el mismo instante: el video del tramo nuevo se mostraba de
       golpe y despues esperaba hasta ~3 s a que el reloj del audio llegara a la linea nueva (imagen congelada con sonido). Ahora un
       salto > TL_JUMP en cualquiera de las dos pistas corrige off[] (un solo desplazamiento para audio y video) para que el tiempo
       siga justo donde terminaba lo anterior. */
    double off[2] = { 0, 0 }, rawlast[2] = { -1e18, -1e18 }, v_last_n = -1;   /* [0] audio [1] video: desplazamiento de PTS y ultimo PTS original */
    int rawok[2] = { 0, 0 };
    /* v1.8.7 r6: cola de saltos que hizo cada pista y que la otra todavia no alcanzo. Si una pista salta dos veces
       antes de que la otra llegue al primer salto, la otra tiene que tomar el off del salto en cuya linea cayo. */
    struct { double start, end, off, age; } pq[2][4];
    int pn[2] = { 0, 0 };
    /* union chica provisoria: se deshace si en el segundo siguiente esta pista vuelve a su linea anterior */
    int sj_wait[2] = { 0, 0 };
    double sj_old[2] = { 0, 0 }, sj_age[2] = { 0, 0 }, sj_key[2] = { 0, 0 };
    double base_raw[2] = { 0, 0 };   /* ultimo PTS con paso normal, antes de un hueco o salto */
    int base_steps[2] = { 0, 0 };
    int base_hold[2] = { 0, 0 };  /* hubo un paso irregular reciente: conservar la linea anterior */
    double base_age[2] = { 0, 0 }; /* tiempo que lleva retenida la base */
#define TL_JUMP 1.0
    u64 t_start = gettime();
    (void)arg;

    pk = av_packet_alloc(); fr = av_frame_alloc();
    while (!abort_req) {
        /* (re)abrir el demuxer: al empezar y cada vez que llega un init fMP4 nuevo */
        const char *fmt = detect_format();
        if (!fmt) break;
        reopen_req = 0;
        unsigned char *ib = av_malloc(32768);
        io = avio_alloc_context(ib, 32768, 0, NULL, io_read, NULL, NULL);
        fc = avformat_alloc_context();
        if (!io || !fc || !pk || !fr) { snprintf(perr, sizeof(perr), T("Sin memoria.")); pstate = TP_ERROR; goto out; }
        fc->pb = io;
        fc->interrupt_callback.callback = io_interrupt;
        fc->probesize = 512 * 1024;
        fc->max_analyze_duration = 2 * AV_TIME_BASE;
        if (avformat_open_input(&fc, "", av_find_input_format(fmt), NULL) < 0) {
            if (!abort_req && pstate != TP_ERROR) { snprintf(perr, sizeof(perr), T("No se pudo leer el video (%s)."), fmt[0] == 'm' && fmt[1] == 'o' ? "fMP4" : "MPEG-TS"); pstate = TP_ERROR; }
            goto out;
        }
        ai = -1; vi = -1;
        /* reapertura: el audio se conserva si los parametros son iguales (ver abajo) */
        opened++; (void)opened;
        if (pstate != TP_ERROR && pstate != TP_PLAYING) { snprintf(pstatus, sizeof(pstatus), T("Llenando buffer...")); pstate = TP_BUFFERING; }
        if (vod_mode == 2 && fc->duration > 0) vod_total = fc->duration / (double)AV_TIME_BASE;
        while (!abort_req) {
            while (paused && !abort_req && pstate == TP_PLAYING) usleep(10000);   /* pausa: no leer mas */
            DW(dmx, "read");
            int r = av_read_frame(fc, pk);
            if (r < 0) break;
            AVStream *st = (pk->stream_index < (int)fc->nb_streams) ? fc->streams[pk->stream_index] : NULL;
            if (!st) { av_packet_unref(pk); continue; }
            if (vod_mode && (pk->pts != AV_NOPTS_VALUE || pk->dts != AV_NOPTS_VALUE)) {
                double pp = (pk->pts != AV_NOPTS_VALUE ? pk->pts : pk->dts) * av_q2d(st->time_base);
                if (!pts_first_ok) { pts_first = pp; pts_first_ok = 1; }
                if (skip_rel > 0.05 && pp < pts_first + skip_rel) {   /* buscar: descartar hasta el punto (el video sigue desde una clave) */
                    vq_needkey = 1;
                    av_packet_unref(pk); continue;
                }
            }
            int ct = st->codecpar->codec_type;
#ifdef HOME_DEMO
            {   /* diagnostico: primer paquete de cada pista tras abrir el demuxer */
                static int fa = 0, fv = 0, op = -1;
                if (op != opened) { op = opened; fa = fv = 0; }
                if (ct == AVMEDIA_TYPE_AUDIO && !fa) { fa = 1; dlog("demux #%d: primer audio dts %.3f pts %.3f (tb %d/%d) | fin audio anterior %.3f ultimo video %.3f off %.3f", opened, pk->dts == AV_NOPTS_VALUE ? -1.0 : pk->dts * av_q2d(st->time_base), pk->pts == AV_NOPTS_VALUE ? -1.0 : pk->pts * av_q2d(st->time_base), st->time_base.num, st->time_base.den, a_next, v_last_n, off[0]); }
                if (ct == AVMEDIA_TYPE_VIDEO && !fv) { fv = 1; dlog("demux #%d: primer video dts %.3f pts %.3f (tb %d/%d) | fin audio anterior %.3f ultimo video %.3f off %.3f", opened, pk->dts == AV_NOPTS_VALUE ? -1.0 : pk->dts * av_q2d(st->time_base), pk->pts == AV_NOPTS_VALUE ? -1.0 : pk->pts * av_q2d(st->time_base), st->time_base.num, st->time_base.den, a_next, v_last_n, off[0]); }
            }
#endif
            double a_off = 0;   /* desplazamiento vigente para los cuadros de audio que salgan de este paquete */
            if (!vod_mode && (ct == AVMEDIA_TYPE_AUDIO || ct == AVMEDIA_TYPE_VIDEO) && (pk->dts != AV_NOPTS_VALUE || pk->pts != AV_NOPTS_VALUE)) {
                int S = ct == AVMEDIA_TYPE_VIDEO, O = !S;
                double tbs = av_q2d(st->time_base);
                double raw = (pk->dts != AV_NOPTS_VALUE ? pk->dts : pk->pts) * tbs;
                int base_rebase = 0;
                if (!rawok[S]) { off[S] = rawok[O] ? off[O] : 0.0; pn[O] = 0; sj_wait[S] = 0; }
                else {
                    if (sj_wait[S]) {
                        /* confirmar o deshacer la union chica: volver a la linea anterior = seguir desde antes de la union */
                        double cst = (pk->duration > 0) ? pk->duration * tbs : 0.04;
                        if (cst <= 0 || cst > 0.5) cst = 0.04;
                        double back_err = fabs(raw - (base_raw[S] + (base_steps[S] + 1) * cst));
                        sj_age[S] += fabs(raw - rawlast[S]);
                        if (back_err <= 0.45) {
                            off[S] = sj_old[S]; sj_wait[S] = 0;
                            base_rebase = 1;
                        } else if (sj_age[S] > 1.0 || fabs(raw - rawlast[S]) > TL_JUMP) {
                            int q;
                            for (q = 0; q < pn[O] && pq[O][q].start != sj_key[S]; q++) ;
                            if (q < pn[O]) {
                                memmove(&pq[O][0], &pq[O][q + 1], sizeof(pq[O][0]) * (pn[O] - q - 1));
                                pn[O] -= q + 1;
                            }
                            sj_wait[S] = 0;
                            base_rebase = 1;
                        }
                    }
                    if (fabs(raw - rawlast[S]) > TL_JUMP) {
                        /* v1.8.7 r6: copiar el off de un salto pendiente de la otra pista solo si este PTS cayo en la
                           linea de ese salto (dentro de su rango de PTS, con 3 s de margen). */
                        double step = (pk->duration > 0) ? pk->duration * tbs : 0.04;
                        if (step <= 0 || step > 0.5) step = 0.04;
                        double cont;
                        if (S) cont = v_last_n >= 0 ? v_last_n + step : rawlast[1] + off[1] + step;
                        else cont = a_next >= 0 ? a_next : rawlast[0] + off[0] + step;
                        int q, best = -1; double bd = 3.0;
                        if (rawok[O]) for (q = 0; q < pn[O]; q++) {
                            double lo = pq[O][q].start, hi = pq[O][q].end, d;
                            if (lo > hi) { double t = lo; lo = hi; hi = t; }
                            d = raw < lo ? lo - raw : raw > hi ? raw - hi : 0.0;
                            if (d <= bd) { bd = d; best = q; }
                        }
                        if (best >= 0) {
                            off[S] = pq[O][best].off;
                            memmove(&pq[O][0], &pq[O][best + 1], sizeof(pq[O][0]) * (pn[O] - best - 1));
                            pn[O] -= best + 1;
                            sj_wait[S] = 0;
                        }
                        else {
                            /* primera en saltar: seguir donde terminaba esta misma pista */
                            off[S] = cont - raw;
                            if (pn[S] == 4) { memmove(&pq[S][0], &pq[S][1], sizeof(pq[S][0]) * 3); pn[S] = 3; }
                            pq[S][pn[S]].start = pq[S][pn[S]].end = raw;
                            pq[S][pn[S]].off = off[S]; pq[S][pn[S]].age = 0.0; pn[S]++;
                            dlog("linea de tiempo: salto de %.2f s en %s (PTS %.2f, esperado %.2f) -> continuo en %.2f", raw - rawlast[S], S ? "video" : "audio", raw + off[S], (S ? v_last_n : a_next), cont);
                            off[S] = cont - raw; wr_u64(&tl_jump_t, gettime());

                        }
                        /* salto real resuelto: la linea nueva es la base */
                        base_rebase = 1;
                    } else if (pn[O] || sj_wait[S]) {
                        /* salto chico (<= TL_JUMP): unirse solo si este PTS cayo en la linea de un salto pendiente y usarla
                           deja la salida claramente mas continua que conservar el off actual. */
                        int q, best = -1; double bd = 3.0;
                        if (!sj_wait[S] && rawok[O]) for (q = 0; q < pn[O]; q++) {
                            double lo = pq[O][q].start, hi = pq[O][q].end, d;
                            if (lo > hi) { double t = lo; lo = hi; hi = t; }
                            d = raw < lo ? lo - raw : raw > hi ? raw - hi : 0.0;
                            if (d <= bd) { bd = d; best = q; }
                        }
                        int join = 0;
                        if (best >= 0) {
                            double st_step = (pk->duration > 0) ? pk->duration * tbs : 0.04;
                            if (st_step <= 0 || st_step > 0.5) st_step = 0.04;
                            double keep_err = fabs((raw - rawlast[S]) - st_step);
                            double join_err = fabs((raw + pq[O][best].off) - (rawlast[S] + off[S]) - st_step);
                            join = join_err <= 0.35 && keep_err >= join_err + 0.5;
                        }
                        if (join) {
                            /* provisoria: se confirma si esta pista sigue en la linea nueva durante 1 s */
                            sj_old[S] = off[S]; sj_age[S] = 0.0;
                            /* guardar la linea anterior a la irregularidad que llevo a esta union */
                            if (base_rebase || !base_hold[S]) {
                                base_raw[S] = rawlast[S]; base_steps[S] = 0;
                            }
                            base_hold[S] = 1; base_age[S] = 0.0; base_rebase = 0;
                            sj_key[S] = pq[O][best].start; sj_wait[S] = 1;
                            off[S] = pq[O][best].off;
                        } else {
                            /* esta pista sigue en la linea vieja: cada salto pendiente vence a los 3 s */
                            double adv = fabs(raw - rawlast[S]);
                            int w = 0;
                            for (q = 0; q < pn[O]; q++) {
                                pq[O][q].age += adv;
                                if (pq[O][q].age <= 3.0) pq[O][w++] = pq[O][q];
                            }
                            pn[O] = w;
                        }
                    }
                }
                {
                    double bst = (pk->duration > 0) ? pk->duration * tbs : 0.04;
                    if (bst <= 0 || bst > 0.5) bst = 0.04;
                    int irregular = rawok[S] && (fabs((raw - rawlast[S]) - bst) > 0.5 || fabs(raw - rawlast[S]) > TL_JUMP);
                    if (!rawok[S]) {
                        base_raw[S] = raw; base_steps[S] = 0; base_hold[S] = 0; base_age[S] = 0.0;
                    } else if (sj_wait[S]) {
                        /* la union provisoria conserva su base hasta que se confirme o se deshaga */
                        base_steps[S]++;
                    } else if (base_rebase) {
                        base_raw[S] = raw; base_steps[S] = 0; base_hold[S] = 0; base_age[S] = 0.0;
                    } else if (irregular) {
                        if (!base_hold[S]) {
                            base_raw[S] = rawlast[S]; base_steps[S] = 1;
                            base_hold[S] = 1; base_age[S] = 0.0;
                        } else base_steps[S]++;
                    } else if (base_hold[S]) {
                        base_steps[S]++;
                        base_age[S] += bst;
                        /* tras un tramo corto de pasos normales, esta pista ya se estabilizo */
                        if (base_age[S] >= 1.0) {
                            base_raw[S] = raw; base_steps[S] = 0; base_hold[S] = 0; base_age[S] = 0.0;
                        }
                    } else {
                        base_raw[S] = raw; base_steps[S] = 0;
                    }
                }
                rawlast[S] = raw; rawok[S] = 1;
                if (pn[S]) pq[S][pn[S] - 1].end = raw;
                if (S) {
                    v_last_n = raw + off[1];
                    if (off[1] != 0 && tbs > 0) { int64_t dd = (int64_t)llround(off[1] / tbs); if (pk->pts != AV_NOPTS_VALUE) pk->pts += dd; if (pk->dts != AV_NOPTS_VALUE) pk->dts += dd; }
                } else a_off = off[0];
            }
            if (ai < 0 && ct == AVMEDIA_TYPE_AUDIO && ac && ac->codec_id == st->codecpar->codec_id && ac->sample_rate == st->codecpar->sample_rate &&
                ac->ch_layout.nb_channels == st->codecpar->ch_layout.nb_channels && ac->extradata_size == st->codecpar->extradata_size &&
                (!ac->extradata_size || !memcmp(ac->extradata, st->codecpar->extradata, ac->extradata_size))) {
                ai = pk->stream_index;   /* mismo audio tras reabrir: seguir con el mismo decoder */
            } else if (ai < 0 && ct == AVMEDIA_TYPE_AUDIO && ac) {
                avcodec_free_context(&ac); aconv_free(&conv);   /* audio distinto (anuncio, otra calidad) */
            }
            if (ai < 0 && !ac && ct == AVMEDIA_TYPE_AUDIO && (st->codecpar->codec_id == AV_CODEC_ID_AAC || st->codecpar->codec_id == AV_CODEC_ID_MP3 || st->codecpar->codec_id == AV_CODEC_ID_AAC_LATM)) {
                const AVCodec *c = avcodec_find_decoder(st->codecpar->codec_id);
                ac = c ? avcodec_alloc_context3(c) : NULL;
                if (ac && avcodec_parameters_to_context(ac, st->codecpar) >= 0 && avcodec_open2(ac, c, NULL) >= 0) { ai = pk->stream_index; has_audio = 1; }
                else avcodec_free_context(&ac);
            }
            if (vi < 0 && ct == AVMEDIA_TYPE_VIDEO && st->codecpar->codec_id == AV_CODEC_ID_H264 && cur_vmode != VM_AUDIO) {
                const AVCodecParameters *cp = st->codecpar;
                LWP_MutexLock(mtx);
                int same = vpar && vpar->codec_id == cp->codec_id && vpar->width == cp->width && vpar->height == cp->height &&
                           vpar->extradata_size == cp->extradata_size && (!cp->extradata_size || !memcmp(vpar->extradata, cp->extradata, cp->extradata_size)) &&
                           vtb.num == st->time_base.num && vtb.den == st->time_base.den;
                LWP_MutexUnlock(mtx);
                if (!same) {   /* mismo SPS/PPS tras reabrir -> mismo decoder (sin recrearlo) */
                    AVCodecParameters *np = avcodec_parameters_alloc();
                    avcodec_parameters_copy(np, cp);
                    LWP_MutexLock(mtx);
                    AVCodecParameters *old = vpar;
                    vpar = np; vtb = st->time_base; vgen++;
                    LWP_MutexUnlock(mtx);
                    if (old) avcodec_parameters_free(&old);
                }
                vi = pk->stream_index; has_video = 1;
            }
            if (pk->stream_index == ai) {
                if (avcodec_send_packet(ac, pk) >= 0) {
                    while (avcodec_receive_frame(ac, fr) == 0) {
                        double pts = fr->best_effort_timestamp != AV_NOPTS_VALUE ? fr->best_effort_timestamp * av_q2d(st->time_base) + a_off : a_next;
                        /* anuncios: el audio puede pasar de estereo a mono (o de frecuencia) en el empalme; aconv_begin revisa cada cuadro */
                        int n = aconv_begin(&conv, fr);
                        if (n < 0) { if (a_next < 0) snprintf(perr, sizeof(perr), T("No se pudo convertir el audio.")); continue; }
                        if (conv.rebuilt) dlog("audio: conversor para %d Hz, %d canal(es), formato %d", fr->sample_rate, fr->ch_layout.nb_channels, fr->format);
                        while (!abort_req && (n = aconv_next(&conv, fr, outbuf, 8192)) > 0) {
                            ts_feed(outbuf, n, pts);   /* r21: (anuncios) estirar el tiempo sin cambiar el tono */
                            pts += n / 48000.0; a_next = pts;
                        }
                    }
                }
            } else if (pk->stream_index == vi) {
                vq_push(pk);
            } else if (ai < 0 && vi >= 0 && ticks_to_millisecs(gettime() - t_start) > 4000 && pstate == TP_BUFFERING) {
                pstate = TP_PLAYING;   /* sin audio */
            }
            if (!has_audio && has_video && pstate == TP_BUFFERING && ticks_to_millisecs(gettime() - t_start) > 4000) pstate = TP_PLAYING;
            av_packet_unref(pk);
            cy_dmx();
        }
        avformat_close_input(&fc);
        if (io) { av_freep(&io->buffer); avio_context_free(&io); }
        if (!reopen_req || abort_req) break;
    }
    if (!abort_req && pstate != TP_ERROR) {
        if(vod_mode&&playlist_complete&&net_eof) {
            u64 end=gettime();while(!abort_req&&(full_blocks()>0||vq_count()>0)&&ticks_to_millisecs(gettime()-end)<5000)usleep(20000);
            if(!abort_req){perr[0]=0;pstate=TP_ENDED;}
        } else {if(!perr[0])snprintf(perr,sizeof(perr),T("La transmisión terminó o se cortó."));pstate=TP_ERROR;}
    }
out:
    av_frame_free(&fr); av_packet_free(&pk);
    avcodec_free_context(&ac);
    aconv_free(&conv);
    if (fc) avformat_close_input(&fc);
    if (io) { av_freep(&io->buffer); avio_context_free(&io); }
    return NULL;
}

/* ================================================================== video */
/* r20: con un menu tapando el video (selector de emotes, teclado) nadie mira los cuadros: los que se descartan para seguir al reloj
   no se ven y no cuentan como descartes (antes el chat congelaba los emotes animados 6 s al cerrar el selector por esos descartes) */
static int vid_hidden(void) { u64 l = rd_u64(&last_pic_call); return l && ticks_to_millisecs(gettime() - l) > 300; }
static void drop_note(void) {
    if (vid_hidden()) {
#ifdef HOME_DEMO
        ps_drop_hidden++;
#endif
    } else ndropped++;
}
static void store_frame(AVFrame *f, double pts) {
    int k = -1, i, j;
    u64 w0 = gettime();
#ifdef HOME_DEMO
    u64 w00 = w0;
#endif
    while (!abort_req) {
        for (i = 0; i < NPIC; i++) if (pic_state[i] == P_FREE) { k = i; break; }
        if (k >= 0) break;
        /* v1.3 (de KickWii): si nadie consume cuadros en 400 ms (reloj de audio parado o menu
           abierto), descartar el mas viejo en vez de bloquear el decodificador para siempre */
        DW(vid, "store-espera");
        /* r19: con un menu encima del video (selector de emotes, teclado) nadie consume cuadros; antes se esperaban 400 ms por
           cuadro (2,5 fps), la cola de video se atrasaba 2-6 s y al cerrar el menu el video tardaba ~0,8 s en alcanzar al audio
           (descartando hasta la proxima clave). Ahora, sin consumidor hace > 150 ms, el cuadro listo mas viejo que ya quedo detras
           del reloj se reemplaza enseguida: el decodificador sigue al ritmo del audio y al cerrar hay un cuadro al dia. */
        u64 lpc_v = rd_u64(&last_pic_call);
        if (lpc_v && ticks_to_millisecs(gettime() - lpc_v) > 150) {
            int v = 0, old = -1; double clk = tp_clock(&v);
            if (v) {
                LWP_MutexLock(mtx);
                for (i = 0; i < NPIC; i++) if (pic_state[i] == P_READY && pics[i].pts < clk && (old < 0 || pics[i].pts < pics[old].pts)) old = i;
                if (old >= 0) { pic_state[old] = P_WRITING; k = old; }
                LWP_MutexUnlock(mtx);
                if (k >= 0) break;
            }
        }
        if (ticks_to_millisecs(gettime() - w0) > 400) {
            int old = -1;
            LWP_MutexLock(mtx);
            for (i = 0; i < NPIC; i++) if (pic_state[i] == P_READY && (old < 0 || pics[i].pts < pics[old].pts)) old = i;
            if (old >= 0) { pic_state[old] = P_WRITING; k = old; }
            LWP_MutexUnlock(mtx);
            if (k >= 0) { drop_note(); break; }
            w0 = gettime();
        }
        usleep(3000);
    }
#ifdef HOME_DEMO
    { int ms = (int)ticks_to_millisecs(gettime() - w00); if (ms > 30) ps_store_wait++; if (ms > ps_store_max) ps_store_max = ms; }
#endif
    if (k < 0) return;
    pic_state[k] = P_WRITING;
    tv_pic_t *p = &pics[k];
    int fw = f->width, fh = f->height, step = 1;
    while (fw / step > PIC_MAXW || fh / step > PIC_MAXH) step++;
    int dw = (fw / step) & ~1, dh = (fh / step) & ~1;
    p->aspect = (float)fw / fh;
    if (f->sample_aspect_ratio.num > 0 && f->sample_aspect_ratio.den > 0)
        p->aspect *= (float)f->sample_aspect_ratio.num / f->sample_aspect_ratio.den;
    p->w = dw; p->h = dh; p->sw = fw; p->sh = fh; p->pts = pts;
    for (j = 0; j < dh; j++) {
        const u8 *s = f->data[0] + j * step * f->linesize[0];
        u8 *d = p->y + j * dw;
        if (step == 1) memcpy(d, s, dw);
        else for (i = 0; i < dw; i++) d[i] = s[i * step];
    }
    for (j = 0; j < dh / 2; j++) {
        const u8 *su = f->data[1] + j * step * f->linesize[1], *sv = f->data[2] + j * step * f->linesize[2];
        u8 *du = p->u + j * (dw / 2), *dv = p->v + j * (dw / 2);
        if (step == 1) { memcpy(du, su, dw / 2); memcpy(dv, sv, dw / 2); }
        else for (i = 0; i < dw / 2; i++) { du[i] = su[i * step]; dv[i] = sv[i * step]; }
    }
    pic_state[k] = P_READY;
}

static void *vid_thread_body(void *arg) {
    AVCodecContext *vc = NULL;
    AVFrame *fr = av_frame_alloc();
    u64 last_store = 0;
    long long dec_gen = -1;
#ifdef HOME_DEMO
    int vstall = 0, vstall_armed = 1;   /* solo pruebas: tras buscar en un VOD, el video se atasca N s (el audio sigue) para verificar el chat */
#endif
    (void)arg;
    while (!abort_req) {
#ifdef HOME_DEMO
        if (vstall_armed && vod_mode == 1 && skip_rel > 0.05) {   /* la busqueda llega con los hilos ya en marcha: armar la prueba al detectarla */
            char b[16] = ""; vstall_armed = 0;
            if (sh_cfg_read("prueba-vstall.txt", b, sizeof b)) vstall = atoi(b);
        }
        if (vstall > 0 && vq_r != vq_w) { dlog("prueba: video atascado %d s", vstall); for (int k = 0; k < vstall * 20 && !abort_req; k++) usleep(50000); vstall = 0; dlog("prueba: video libre"); }
#endif
        if (vq_r == vq_w || paused) { DW(vid, "sin-paquetes"); usleep(4000); continue; }
        DW(vid, "dec");
        AVPacket *pk = vq[vq_r];
        vq[vq_r] = NULL;
        LWP_MutexLock(mtx); vq_bytes -= pk->size; LWP_MutexUnlock(mtx);
        vq_r = (vq_r + 1) % VQ_MAX;
        if (vc && pk->pos != dec_gen) avcodec_free_context(&vc);   /* init fMP4 nuevo: otro SPS/PPS */
        if (!vc) {
            const AVCodec *c = avcodec_find_decoder(AV_CODEC_ID_H264);
            vc = avcodec_alloc_context3(c);
            LWP_MutexLock(mtx);
            if (vpar) avcodec_parameters_to_context(vc, vpar);
            dec_gen = vgen;
            LWP_MutexUnlock(mtx);
            vc->thread_count = 1;
            vc->flags2 |= AV_CODEC_FLAG2_FAST;
            if (avcodec_open2(vc, c, NULL) < 0) { avcodec_free_context(&vc); av_packet_free(&pk); has_video = 0; break; }
        }
        int valid = 0;
        double clock = tp_clock(&valid);
        double ppts = pk->pts != AV_NOPTS_VALUE ? pk->pts * av_q2d(vtb) : (pk->dts != AV_NOPTS_VALUE ? pk->dts * av_q2d(vtb) : -1);
        double lag = (valid && ppts >= 0) ? clock - ppts : 0;
        int key = (pk->flags & AV_PKT_FLAG_KEY) != 0;
        if (ppts >= 0) vdec_pts = ppts;
        if (lag < -10 || (lag > 10 && !vod_mode)) lag = 0;      /* r21: en VOD no hay saltos de linea de tiempo: un paquete muy atrasado se descarta; discontinuidad (v1.6: antes 30 s; un salto de 29 s de un anuncio descartaba todos los cuadros no clave): no descartar */
        /* v1.3: sin filtro de desbloqueo tambien en 360p/270p (antes solo > 640x368): es ~20-30% del
           tiempo de decodificacion H.264 por software; a esta resolucion apenas se nota. 160p lo conserva. */
        vc->skip_loop_filter = (vc->height >= 240 || vc->width * vc->height > 640 * 368) ? AVDISCARD_ALL : AVDISCARD_DEFAULT;
        if (lag > 1.2 && !key) { av_packet_free(&pk); drop_note(); continue; }
        vc->skip_frame = (lag > 0.3 || vid_hidden()) ? AVDISCARD_NONREF : AVDISCARD_DEFAULT;   /* r20: tapado: no decodificar cuadros que no son referencia */
        u64 td0 = gettime();
        int sent = avcodec_send_packet(vc, pk) >= 0;
        tp_dec_us += ticks_to_microsecs(gettime() - td0);
#ifdef HOME_DEMO
        { int us = (int)ticks_to_microsecs(gettime() - td0) / 1000; if (us > ps_dec_max) ps_dec_max = us; if (us > 40) ps_dec_slow++; }
#endif
        if (sent) {
            while (1) {
                td0 = gettime();
                int rr = avcodec_receive_frame(vc, fr);
                tp_dec_us += ticks_to_microsecs(gettime() - td0);
                if (rr != 0) break;
                double fpts = fr->best_effort_timestamp != AV_NOPTS_VALUE ? fr->best_effort_timestamp * av_q2d(vtb) : ppts;
                nframes++;
                stream_w = fr->width; stream_h = fr->height;
                clock = tp_clock(&valid);
                if (valid && fpts < clock - 0.25 && (vod_mode || fpts > clock - 10) && ticks_to_millisecs(gettime() - last_store) < 700) { drop_note(); continue; }
                if (fr->format != AV_PIX_FMT_YUV420P && fr->format != AV_PIX_FMT_YUVJ420P) continue;
                /* r21: cuadro > 1 s por delante del reloj con su audio ya en el anillo (despues de un hueco de paquetes): esperar a que el
                   reloj llegue en vez de llenar los cuadros con el futuro (hasta 6 s; no con el audio seco, ahi manda el reloj de pared) */
                if (valid && has_audio && !starved && fpts > clock + 1.0 && aud_wr_pts >= 0 && fpts <= aud_wr_pts + 1.0) {
                    u64 w0 = gettime();
#ifdef HOME_DEMO
                    dlog("video: cuadro %.2f s adelantado (reloj %.2f, audio en cola hasta %.2f): espero al reloj", fpts - clock, clock, (double)aud_wr_pts);
#endif
                    while (!abort_req && !paused && !starved && ticks_to_millisecs(gettime() - w0) < 6000) {
                        clock = tp_clock(&valid);
                        if (!valid || fpts <= clock + 0.3) break;
                        usleep(10000);
                    }
                }
                store_frame(fr, fpts);
                last_store = gettime();
            }
        }
        av_packet_free(&pk);
    }
    avcodec_free_context(&vc);
    av_frame_free(&fr);
    return NULL;
}

/* ================================================================== hilos con aviso de fin */
static volatile int net_done = 1, dmx_done = 1, vid_done = 1;
static void *net_thread(void *a) { net_thread_body(a); net_done = 1; return NULL; }
static void *dmx_thread(void *a) { dmx_thread_body(a); dmx_done = 1; return NULL; }
static void *vid_thread(void *a) { vid_thread_body(a); vid_done = 1; return NULL; }
static int pr_net = 72, pr_dmx = 70, pr_vid = 52;
static int start_threads(void) {
    net_done = dmx_done = vid_done = 0;
#ifdef HOME_DEMO
    { static int rdc = 0; if (!rdc) { char b[60] = ""; rdc = 1; if (sh_cfg_read("prueba-ceder.txt", b, sizeof b)) sscanf(b, "%d %d %d %d", &cy_net_bytes, &cy_net_us, &cy_dmx_slice_us, &cy_dmx_us); dlog("prueba: ceder red %d B/%d us, demux %d us/%d us", cy_net_bytes, cy_net_us, cy_dmx_slice_us, cy_dmx_us); } }
    { static int rv = 0; if (!rv) { char b[8] = ""; rv = 1; if (sh_cfg_read("prueba-sinvel.txt", b, sizeof b)) t_sinvel = atoi(b); dlog("prueba: sinvel %d", t_sinvel); } }
    { static int rd = 0; if (!rd) { char b[40] = ""; rd = 1; if (sh_cfg_read("prueba-prio.txt", b, sizeof b)) sscanf(b, "%d %d %d", &pr_net, &pr_dmx, &pr_vid); dlog("prueba: prioridades red %d demux %d video %d", pr_net, pr_dmx, pr_vid); } }
#endif
    if (LWP_CreateThread(&th_net, net_thread, NULL, NULL, 128 * 1024, pr_net) < 0) { th_net = LWP_THREAD_NULL; net_done = dmx_done = vid_done = 1; return 0; }
    if (LWP_CreateThread(&th_dmx, dmx_thread, NULL, NULL, 256 * 1024, pr_dmx) < 0) { th_dmx = LWP_THREAD_NULL; dmx_done = vid_done = 1; abort_req = 1; return 0; }
    /* v1.3: 52 (antes 40, por debajo del chat a 44): por encima del chat (44), las encuestas (30)
       y las miniaturas (30); por debajo del hilo principal (64), el demux (70) y la red (72) */
    if (LWP_CreateThread(&th_vid, vid_thread, NULL, NULL, 256 * 1024, pr_vid) < 0) { th_vid = LWP_THREAD_NULL; vid_done = 1; abort_req = 1; return 0; }
    return 1;
}
/* espera acotada a que los 3 hilos terminen (abort_req ya puesto), cortando los sockets del de red */
static void wait_threads(u32 max_ms) {
    u64 t0 = gettime(), lastk = 0;
    guard_where("tp_stop: esperando hilos de video");
    while (!(net_done && dmx_done && vid_done) && ticks_to_millisecs(gettime() - t0) < max_ms) {
        u64 now = gettime();
        if (ticks_to_millisecs(now - t0) > 1000 && (!lastk || ticks_to_millisecs(now - lastk) > 2000)) { lastk = now; if (th_net != LWP_THREAD_NULL && !net_done) guard_kill_socks(th_net); }
        guard_beat(); usleep(10000);
    }
    if (!(net_done && dmx_done && vid_done)) dlog("player: hilos sin terminar (red %d demux %d video %d)", !net_done, !dmx_done, !vid_done);
}
static void join_and_clean(void) {
    int i;
    if (th_vid != LWP_THREAD_NULL) { LWP_JoinThread(th_vid, NULL); th_vid = LWP_THREAD_NULL; }
    if (th_dmx != LWP_THREAD_NULL) { LWP_JoinThread(th_dmx, NULL); th_dmx = LWP_THREAD_NULL; }
    if (th_net != LWP_THREAD_NULL) { LWP_JoinThread(th_net, NULL); th_net = LWP_THREAD_NULL; }
    voice_reset();
    sq_clear();
    sp_drain();   /* r19: los buffers de segmento reciclados vuelven al heap al parar */
    while (vq_r != vq_w) { av_packet_free(&vq[vq_r]); vq_r = (vq_r + 1) % VQ_MAX; }
    vq_r = vq_w = 0; vq_needkey = 0; vq_bytes = 0; reopen_req = 0;
    if (vpar) avcodec_parameters_free(&vpar);
    for (i = 0; i < NPIC; i++) pic_state[i] = P_FREE;
    cur_pic = -1; anchor_ok = 0; vshown_ok = 0;
    net_eof = 0; playlist_complete = 0; pts_first_ok = 0;
    has_audio = has_video = 0; stream_w = stream_h = 0;
    fps_val = 0; fps_cnt = 0; fps_t = 0;
}
/* vigilante del video. v1.3: portado de KickWii (29/11). Sin bloquear la pantalla:
   - pedido HTTP sin recibir nada en 12 s (o pasado su timeout): socket colgado en IOS -> cortarlo
   - en vivo sin segmentos nuevos 20 s, sin cuadro nuevo 10 s, reloj del audio quieto 10 s, o
     sin arrancar en 35 s -> reabrir el directo desde la maestra (tras 2 seguidos, en 160p). */
static void wd_restart(const char *why) {
    n_restart++; restart_streak++;
    dlog("VIGILANTE: reinicio #%d (seguidos %d): %s | decod %d mostrados %d desc %d | http %ld",
         n_restart, restart_streak, why, nframes, nshown, ndropped, last_code);
    if (restart_streak >= 2 && lim_h && !lowq && cur_vmode != VM_AUDIO) { lowq = 1; dlog("VIGILANTE: sigo en 160p (modo liviano)"); }
    if (restart_streak > 1) snprintf(pstatus, sizeof(pstatus), T("Reconectando... (%s, intento %d)"), T(why), restart_streak);
    else snprintf(pstatus, sizeof(pstatus), T("Reconectando... (%s)"), T(why));
    abort_req = 1; wd_phase = 1; wd_t = gettime(); pstate = TP_CONNECTING;
}
static void wd_socks(u64 now) {   /* r21: la parte del vigilante que corta sockets colgados (tambien con un menu abierto, ver tp_service) */
    {   u64 dl = rd_u64(&xfer_deadline);
        if (dl && now > dl && ticks_to_millisecs(now - dl) > 100 && th_net != LWP_THREAD_NULL && !net_done) {
            int n = kill_list_socks();
            if (!n) n = guard_kill_socks(th_net);
            { u64 x0 = rd_u64(&xfer_t0); dlog("VIGILANTE: lista en vivo sin respuesta en %u ms; corto %d socket(s)", (unsigned)(x0 && now > x0 ? ticks_to_millisecs(now - x0) : 0), n); }
            wr_u64(&xfer_deadline, 0);
        }
    }
    {   u64 dl = rd_u64(&hc_dl);
        if (dl && now > dl && ticks_to_millisecs(now - dl) > 100) { int fd = hg_fd; if (fd >= 0) guard_kill_fd(fd); dlog("VIGILANTE: lista doble: la segunda conexion sin respuesta; corto su socket"); wr_u64(&hc_dl, 0); }
    }
    if (xfer_seg_live && th_net != LWP_THREAD_NULL && !net_done) {
        u64 x0 = rd_u64(&xfer_t0), rx = rd_u64(&last_rx_t);
        u32 lim = (rx > x0) ? (SEG_IDLE_LIVE_MS + 600u) : (SEG_TTFB_LIVE_MS + 600u);
        u64 ref = (rx > x0) ? rx : x0;
        if (ref && now > ref && ticks_to_millisecs(now - ref) > lim) {
            int n = kill_seg_socks();
            if (!n) n = guard_kill_socks(th_net);
            dlog("VIGILANTE: segmento en vivo sin datos %u ms; corto %d socket(s)", (unsigned)ticks_to_millisecs(now - ref), n);
            xfer_seg_live = 0;
        }
    }
    {   u64 x0 = rd_u64(&xfer_t0), rx = rd_u64(&last_rx_t);
        if (x0 && now > x0 && th_net != LWP_THREAD_NULL && !net_done) {
            u64 ref = rx > x0 ? rx : x0;
            if ((now > ref && ticks_to_millisecs(now - ref) > 12000) || ticks_to_millisecs(now - x0) > (u32)(xfer_tmo + 6) * 1000) {
                int n = guard_kill_socks(th_net);
                dlog("VIGILANTE: pedido colgado sin datos; corto %d socket(s)", n);
                wr_u64(&xfer_t0, now); wr_u64(&last_rx_t, now);
            }
        }
    }
}
static void wd_tick(void) {
    u64 now = gettime();
    if (wd_phase == 1) {
        u32 backoff = restart_streak <= 1 ? 500 : (restart_streak >= 8 ? 15000 : 2000 * (restart_streak - 1));
        if (!(net_done && dmx_done && vid_done)) {
            if (ticks_to_millisecs(now - wd_t) > 4000 && th_net != LWP_THREAD_NULL && !net_done) { guard_kill_socks(th_net); wd_t = now - (u64)secs_to_ticks(2); }
            return;
        }
        if (ticks_to_millisecs(now - wd_t) < backoff) return;
        join_and_clean();
        abort_req = 0; perr[0] = 0; pstate = TP_CONNECTING; wd_phase = 0;
        { u64 t = gettime(); play_t0 = last_show_t = last_clk_move = restart_ok_t = t; wr_u64(&last_seg_t, t); }
        if (!start_threads()) { snprintf(perr, sizeof(perr), T("No se pudieron crear los hilos.")); pstate = TP_ERROR; }
        return;
    }
    wd_socks(now);
    if (paused) { last_show_t = last_clk_move = now; wr_u64(&last_seg_t, now); return; }
    if (vod_mode || cur_vmode == VM_AUDIO) { last_show_t = last_clk_move = now; return; }
    u32 since_start = ticks_to_millisecs(now - play_t0);
    if (pstate == TP_CONNECTING || pstate == TP_BUFFERING) {
        if (since_start > 35000) wd_restart(N_("no arranca"));
        else { u64 ls0 = rd_u64(&last_seg_t); if (since_start > 20000 && now > ls0 && ticks_to_millisecs(now - ls0) > 20000) wd_restart(N_("no llegan segmentos")); }
        last_show_t = last_clk_move = now;
        return;
    }
    /* v1.8.6: si se corta el Wi-Fi o la transmision en vivo cae a TP_ERROR, reintentar hasta 5 veces (cancelable con B/HOME) */
    if (pstate == TP_ERROR && !vod_mode && !abort_req && restart_streak < 5 &&
        last_code != 401 && last_code != 403 && last_code != 404 &&
        strcmp(perr, T("Sin memoria.")) != 0) {
        wd_restart(N_("red ca\xc3\xad" "da"));
        return;
    }
    if (pstate != TP_PLAYING) { last_show_t = last_clk_move = now; return; }
    if (has_audio) {
        int v = 0; double c = tp_clock(&v);
        if (v && fabs(c - last_clk_val) > 0.05) { last_clk_val = c; last_clk_move = now; }
    } else last_clk_move = now;
    if (!has_video) last_show_t = now;
    /* r21: el hilo de red (prioridad mayor) puede escribir last_seg_t despues de que se tomo "now": sin esta guarda la resta daba la
       vuelta y salia "no llegan segmentos" con un segmento recien bajado (r21-T1: reinicio a los 0,1 s de bajar uno) */
    u64 ls = rd_u64(&last_seg_t);
    u32 no_seg = now > ls ? ticks_to_millisecs(now - ls) : 0;
    u32 no_pic = ticks_to_millisecs(now - last_show_t);
    u32 no_clk = ticks_to_millisecs(now - last_clk_move);
    if (!net_eof && no_seg > 20000) { wd_restart(N_("no llegan segmentos")); return; }
    if (has_video && no_pic > 10000) { wd_restart(N_("video congelado")); return; }
    if (has_audio && no_clk > 10000) { wd_restart(N_("audio detenido")); return; }
    if (restart_streak && (no_pic < 2000 || !has_video) && ticks_to_millisecs(now - restart_ok_t) > 30000) {
        dlog("VIGILANTE: 30 s estable despues del reinicio");
        restart_streak = 0;
    }
}
/* llamado por guard.c desde su hilo: 1 bajar prioridades, 0 restaurar, 3 cortar sockets */
void tp_guard(int level) {
    static int low = 0;
    if (level >= 1 && !low) {
        low = 1;
        if (th_net != LWP_THREAD_NULL && !net_done) LWP_SetThreadPriority(th_net, 44);
        if (th_dmx != LWP_THREAD_NULL && !dmx_done) LWP_SetThreadPriority(th_dmx, 42);
        if (th_vid != LWP_THREAD_NULL && !vid_done) LWP_SetThreadPriority(th_vid, 40);   /* v1.3: 40 (antes 36) */
    } else if (level == 0 && low) {
        low = 0;
        if (th_net != LWP_THREAD_NULL && !net_done) LWP_SetThreadPriority(th_net, pr_net);
        if (th_dmx != LWP_THREAD_NULL && !dmx_done) LWP_SetThreadPriority(th_dmx, pr_dmx);
        if (th_vid != LWP_THREAD_NULL && !vid_done) LWP_SetThreadPriority(th_vid, pr_vid);   /* v1.3: 52 (antes 40) */
    }
    if (level >= 3 && th_net != LWP_THREAD_NULL && !net_done) guard_kill_socks(th_net);
}
void tp_guard_info(char *o, int n) {
    snprintf(o, n, ("video: estado %d fase %d hilos red%d/demux%d/video%d | decod %d mostrados %d | colas seg %d vq %d audio %d blq%s | red %lld KB"),
             pstate, wd_phase, !net_done, !dmx_done, !vid_done, nframes, nshown, sq_count, vq_count(), full_blocks(), starved ? " NO AUDIO" : "", (long long)rd_u64((volatile u64 *)&net_bytes) >> 10);
}

/* ================================================================== hilo principal */
/* r21: con un menu encima del video (selector de emotes, teclado...) la UI no llama a tp_picture y el vigilante no corria: en r21-T3
   la lista en vivo quedo colgada 37,7 s con el selector abierto (sin el corte a los 3 s) y el colchon de 11 s se agoto. Los menus
   llaman a ui_begin() en cada vuelta (tambien cuando no redibujan) y ui_begin llama a esto: corta sockets colgados y termina un
   reinicio pendiente, pero no juzga "video congelado" (el video esta tapado a proposito). Solo hilo principal. */
void tp_service(void) {
    u64 now = gettime(), l = last_pic_call;
    if (pstate == TP_IDLE || !l || ticks_to_millisecs(now - l) < 150) return;   /* el video esta en pantalla: ya lo hace tp_picture */
    if (wd_phase == 1) { wd_tick(); return; }
    wd_socks(now);
    if (!paused) { last_show_t = now; }   /* tapado: no contar como video congelado al volver */
}
const tv_pic_t *tp_picture(void) {
    int i, valid = 0, best = -1, minp = -1;
    double clock = tp_clock(&valid);
    u64 now0 = gettime();
    if (last_pic_call && ticks_to_millisecs(now0 - last_pic_call) > 1000) { last_show_t = now0; last_clk_move = now0; }   /* volvemos de un menu */
#ifdef HOME_DEMO
    /* r23 (Ronda 26 nota 5): el tiempo que un menu tapa el video no es un hueco ni una PARADA: se mide desde que se vuelve a pedir el cuadro */
    if (last_pic_call && ticks_to_millisecs(now0 - last_pic_call) > 300) ps_last_show = now0;
#endif
#ifdef HOME_DEMO
    if (ps_reset_req) {
        ps_reset_req = 0; ps_last_show = 0; ps_last_call = 0;
        ps_disc = ps_shown = ps_gap100 = ps_gap200 = ps_gapmax = ps_late100 = ps_latemax = ps_call50 = ps_callmax = 0; ps_starve = 0;
        ps_aud_min = ps_vq_min = ps_sq_min = 9999; ps_seg_n = ps_seg_max = ps_seg_slow = ps_dec_max = ps_dec_slow = ps_store_wait = ps_store_max = 0;
    }
    if (paused || seek_disp >= 0) ps_last_show = 0;   /* r19: el tiempo buscando/en pausa no cuenta como hueco (los reinicios del vigilante si) */
    if (ps_last_call) { int g = (int)ticks_to_millisecs(now0 - ps_last_call); if (g > 50) ps_call50++; if (g > ps_callmax) ps_callmax = g; }
    ps_last_call = now0;
    { int fb = full_blocks(), vc = vq_count(); if (pstate == TP_PLAYING && !paused) { if (fb < ps_aud_min) ps_aud_min = fb; if (vc < ps_vq_min) ps_vq_min = vc; if (sq_count < ps_sq_min) ps_sq_min = sq_count; } }
#endif
#ifdef HOME_DEMO
    {   /* diagnostico (solo pruebas): video sin mostrar cuadros > 800 ms con el estado de cada hilo */
        static u64 st0 = 0; static int stn = 0; static u32 st_since = 0;
        u32 since = ticks_to_millisecs(now0 - (ps_last_show ? ps_last_show : now0));
        if (pstate == TP_PLAYING && !paused && has_video && since > 800 && !st0) {
            int nr = 0, k; char lst[200] = ""; double clk = clock;
            for (k = 0; k < NPIC; k++) if (pic_state[k] == P_READY) { nr++; if (strlen(lst) < 150) snprintf(lst + strlen(lst), sizeof lst - strlen(lst), " %.2f", pics[k].pts - clk); }
            st0 = now0; st_since = since; stn++;
            dlog("PARADA #%d video sin cuadros %u ms: reloj %.2f valido %d (edad %u ms) | listos %d [dpts-reloj:%s] cur %.2f | vq %d sq %d (%d B) audio %d starved %d | hilos dmx=%s net=%s vid=%s | decod %d desc %d",
                 stn, since, clk, valid, (unsigned)ticks_to_millisecs(now0 - rd_u64(&clk_t0)), nr, lst, cur_pic >= 0 ? pics[cur_pic].pts - clk : 0.0, vq_count(), sq_count, sq_bytes, full_blocks(), starved, dbg_dmx, dbg_net, dbg_vid, nframes, ndropped);
        } else if (st0 && since < 300) {
            dlog("PARADA #%d fin tras %u ms | vq %d sq %d audio %d | dmx=%s net=%s vid=%s | decod %d desc %d", stn, (unsigned)(st_since + ticks_to_millisecs(now0 - st0)), vq_count(), sq_count, full_blocks(), dbg_dmx, dbg_net, dbg_vid, nframes, ndropped);
            st0 = 0;
        }
    }
#endif
    wr_u64(&last_pic_call, now0);
    if (pstate == TP_IDLE) return NULL;
    wd_tick();
    LWP_MutexLock(mtx);   /* v1.3: store_frame tambien elige/libera pics[] bajo mtx */
    for (i = 0; i < NPIC; i++) {
        if (pic_state[i] != P_READY) continue;
        if (minp < 0 || pics[i].pts < pics[minp].pts) minp = i;
        if (valid && pics[i].pts <= clock + 0.02 && (best < 0 || pics[i].pts > pics[best].pts)) best = i;
    }
    if (best < 0 && minp >= 0) {
        if (cur_pic < 0) best = minp;                                    /* primer cuadro: mostrarlo ya */
        /* salto de tiempo. r21: solo si el cuadro esta mas alla del audio que ya esta en el anillo (o se espera > 6 s): si el audio
           de ese momento ya esta en cola, el reloj va a llegar. Antes, tras un atasco de video en VOD (la cola de video llena tira
           paquetes) los cuadros de despues del hueco iban ~5 s por delante del audio (= el anillo) y se mostraban "por salto" para
           siempre: chat y video +5,0-5,3 s adelantados (Ronda 23, nota 4). */
        else if (valid && pics[minp].pts > clock + 2.5) {
            static u64 ahead_t = 0;
            if (starved || !(has_audio && aud_wr_pts >= 0 && pics[minp].pts <= aud_wr_pts + 1.0)) { best = minp; ahead_t = 0; }
            else if (!ahead_t) ahead_t = now0;
            else if (ticks_to_millisecs(now0 - ahead_t) > 6000) { best = minp; ahead_t = 0; }
        }
        else if (!has_audio && !anchor_ok) best = minp;
        /* v1.3 (de KickWii): el reloj del audio no avanza (DSP sin datos): seguir con reloj de pared */
        else if (has_audio && (starved || !valid) && ticks_to_millisecs(now0 - last_show_t) > 700) best = minp;
    }
    if (best >= 0) {
        if (!has_audio && (!anchor_ok || fabs(pics[best].pts - clock) > 2.5)) { { u32 l = IRQ_Disable(); anchor_pts = pics[best].pts; anchor_t = gettime(); IRQ_Restore(l); } anchor_ok = 1; }
        for (i = 0; i < NPIC; i++)
            if (i != best && pic_state[i] == P_READY && pics[i].pts <= pics[best].pts) pic_state[i] = P_FREE;
        if (cur_pic >= 0 && cur_pic != best) pic_state[cur_pic] = P_FREE;
        pic_state[best] = P_CUR;
        cur_pic = best;
        nshown++; fps_cnt++;
        if (pics[best].pts >= 0) { vshown_pts = pics[best].pts; vshown_ok = 1; }
#ifdef HOME_DEMO
        if (pstate == TP_PLAYING && !paused) {
            int g = ps_last_show ? (int)ticks_to_millisecs(now0 - ps_last_show) : 0; ps_shown++;
            if (g > 100) ps_gap100++; if (g > 200) ps_gap200++; if (g > ps_gapmax) ps_gapmax = g;
            if (valid) {
                /* v1.6: la diferencia se calcula en double y un cuadro con PTS fuera de +-30 s del reloj (cuadro sin sello de tiempo = -1,
                   salto de linea de tiempo) se cuenta aparte: antes (int)(1e7 s * 1000) desbordaba y mostraba "tarde max 65261714 ms" */
                double dl = clock - pics[best].pts;
                if (dl > 30 || dl < -30) { ps_disc++; if (ps_disc <= 3) dlog("estadistica: cuadro con PTS %.2f fuera de rango (reloj %.2f)", pics[best].pts, clock); }
                else { int l = (int)(dl * 1000); if (l > 100) ps_late100++; if (l > ps_latemax) ps_latemax = l; }
            }
        }
        ps_last_show = now0;
#endif
        last_show_t = now0;
        if (pstate == TP_PLAYING) wait_pic = 0;
    }
    LWP_MutexUnlock(mtx);
    u64 now = gettime();
    if (!fps_t) fps_t = now;
    if (ticks_to_millisecs(now - fps_t) >= 1000) { fps_val = fps_cnt * 1000.0 / ticks_to_millisecs(now - fps_t); fps_cnt = 0; fps_t = now; }
    return cur_pic >= 0 ? &pics[cur_pic] : NULL;
}

void tp_stop(void) {
    abort_req = 1;
    wait_threads(8000);
    join_and_clean();
    pstate = TP_IDLE; abort_req = 0; wd_phase = 0; n_restart = 0; restart_streak = 0;
    paused = 0; pause_seen = 0; live_delay = 0; seek_target = seek_disp = -1; seek_base = skip_rel = 0; vod_total = 0;
    nframes = ndropped = nshown = 0; wait_pic = 1; wait_t = gettime();
    wr_u64((volatile u64 *)&net_bytes, 0); variant_info[0] = 0; pstatus[0] = 0;
}

/* v1.6: para salir de la app. Pide parar, corta los sockets y espera un tiempo acotado, pero NO hace join (un hilo trabado en
   un socket de IOS colgaba LWP_JoinThread para siempre y la app no volvia al Homebrew Channel). */
void tp_shutdown(void) {
    u64 sd_t0 = gettime();
    abort_req = 1;
    /* r19: los sockets del hilo de red se cortan ya (antes recien al segundo de espera) y sus esperas se cortan con abort_req
       (antes dormia 1 s entero tras una lista fallida): la salida desde el vivo volvio a ~0,1-0,3 s. El tope de 2,5 s sigue. */
    if (th_net != LWP_THREAD_NULL && !net_done) guard_kill_socks(th_net);
    wait_threads(2500);
    if (th_net != LWP_THREAD_NULL && !net_done) guard_kill_socks(th_net);
    ASND_StopVoice(0);
    ASND_Pause(1);
    dlog("player: apagado en %u ms (red %d demux %d video %d) | red=%s demux=%s video=%s", (unsigned)ticks_to_millisecs(gettime() - sd_t0), !net_done, !dmx_done, !vid_done, DWS(net), DWS(dmx), DWS(vid));
}

void tp_set_limits(int max_h, const char *api) {
    lim_h = max_h;
    snprintf(refresh_api, sizeof(refresh_api), "%s", api ? api : "");
}

int tp_play(const char *url, int vmode) {
    tp_stop();
    perr[0] = 0;
    cur_vmode = vmode;
    n_refresh = 0; n_downgrade = 0;
    lowq = 0; restart_streak = 0; last_clk_val = -1; wr_u64(&xfer_t0, 0);
    snprintf(purl, sizeof(purl), "%s", url);
    {
        char h[96]; dlog_host(purl, h, sizeof(h));
        dlog("player: play %s (limite %dp, renovable %d, modo %d, vod %d)", h, lim_h, refresh_api[0] != 0, vmode, vod_mode);
    }
    pstate = TP_CONNECTING; wait_pic = 1; wait_t = gettime();
    if (!sh_net_ready()) { snprintf(perr, sizeof(perr), T("La red no está disponible.")); pstate = TP_ERROR; return 0; }
    { u64 t = gettime(); play_t0 = last_show_t = last_clk_move = restart_ok_t = t; wr_u64(&last_seg_t, t); }
    if (!start_threads()) {
        snprintf(perr, sizeof(perr), T("No se pudieron crear los hilos.")); pstate = TP_ERROR; return 0;
    }
    return 1;
}

int tp_state(void) { return pstate; }
const char *tp_error(void) { return perr; }
const char *tp_status(void) {
    static char s[96];
    switch (pstate) {
    case TP_IDLE: return T("Detenido");
    case TP_CONNECTING: return pstatus[0] ? pstatus : T("Conectando...");
    case TP_BUFFERING: {
        if (paused) return T("En pausa");
        int fb = full_blocks();
        int sb = lb_start_need(!vod_mode && !SINVEL, START_BLK, net_eof);   /* v1.8.4 */
        snprintf(s, sizeof(s), T("Cargando %d%%"), has_audio ? (fb * 100 / sb > 99 ? 99 : fb * 100 / sb) : 50);
        return s; }
    case TP_PLAYING: if (paused) return T("En pausa"); if (seek_disp >= 0) return T("Buscando...");
        return vod_mode==2?T("Reproduciendo clip"):vod_mode?T("Reproduciendo VOD"):(live_delay >= 2 ? T("Detr\xc3\xa1s del vivo") : T("En vivo"));
    case TP_ENDED:return vod_mode==2?T("Fin del clip"):T("Fin del VOD");
    case TP_ERROR: return T("Error");
    }
    return "";
}
void tp_set_volume(int v) {
    if (v < 0) v = 0;
    if (v > 255) v = 255;
    volume = v;
    if (voice_on) ASND_ChangeVolumeVoice(0, v, v);
}
int tp_volume(void) { return volume; }
int tp_has_video(void) { return has_video; }
/* r22 (Ronda 25 nota 3): atraso del decodificador = reloj - PTS del ultimo paquete que tomo. Si el hilo de video se queda sin CPU (p. ej.
   las descargas del selector de emotes a prioridad 58) el PTS deja de avanzar y el atraso crece aunque no decodifique nada. */
/* v1.8.1: (solo en vivo) el colchon del video esta bajo (cargando, audio seco o < 5 s de audio + cola, histeresis hasta 7 s). Las descargas de emotes del
   chat esperan mientras tanto: en la Wii real comparten el Wi-Fi y la pila de red de IOS con los segmentos. */
static int net_low_st = 0;   /* histeresis de tp_net_low; la leen y escriben varios hilos de miniaturas: solo con __atomic */
int tp_net_low(void) {
    if (vod_mode || pstate == TP_IDLE || pstate == TP_ERROR || pstate == TP_ENDED || paused) { __atomic_store_n(&net_low_st, 0, __ATOMIC_RELAXED); return 0; }   /* solo en vivo */
    if (pstate == TP_CONNECTING || pstate == TP_BUFFERING || starved) return 1;
    if (!has_audio) return 0;
    double c = full_blocks() * (double)BLKFR / 48000.0 + sq_dur;
    int low = __atomic_load_n(&net_low_st, __ATOMIC_RELAXED);
    if (low ? c >= 7.0 : c < 5.0) { low = !low; __atomic_store_n(&net_low_st, low, __ATOMIC_RELAXED); }
    return low;
}
int tp_video_lag_ms(void) {
    if (!has_video || paused || pstate != TP_PLAYING) return 0;
    double p = vdec_pts; int v = 0; double c = tp_clock(&v);
    if (!v || p < 0) return 0;
    double l = c - p;
    if (l < 0 || l > 10) return 0;   /* salto de linea de tiempo (anuncio/empalme) */
    return (int)(l * 1000);
}
int tp_has_audio(void) { return has_audio; }
int tp_vmode(void) { return cur_vmode; }
const char *tp_mode_text(void) {
    if (cur_vmode == VM_AUDIO) return T("Solo audio");
    if (pstate == TP_PLAYING && !has_video) return T("Solo audio (sin video)");
    if (lim_h) return cur_h && cur_h < 300 ? T("Video 160p (liviano)") : T("Video 360p");
    if (stream_w * stream_h > 640 * 368 || !sd_stream) return T("Video HD reducido");
    return T("Video completo");
}
float tp_audio_level(void) { return voice_on ? alevel : 0; }
double tp_fps(void) { return fps_val; }
int tp_frames(void) { return nframes; }
int tp_dropped(void) { return ndropped; }
long long tp_bytes(void) { return (long long)rd_u64((volatile u64 *)&net_bytes); }
void tp_stats(char *o, int sz) {
    snprintf(o, sz, ("%s%s%dx%d  %.0f fps  buf %.1fs  net %lld KB  drop %d%s"),
             variant_info, variant_info[0] ? " | " : "", stream_w, stream_h, fps_val,
             full_blocks() * BLKFR / 48000.0, (long long)rd_u64((volatile u64 *)&net_bytes) >> 10, ndropped, n_refresh ? "  token refreshed" : "");
#ifdef AUTOTEST
    { size_t l = strlen(o); if ((int)l < sz) snprintf(o + l, sz - l, "  reopen %d", n_soft_reopen); }
#endif
}

/* ================================================================== interfaz nueva: pausa / vivo / buscar */
#ifdef HOME_DEMO
void tp_memstat(char *o, int sz) {   /* r19: memoria del reproductor (soak) */
    snprintf(o, sz, "segbuf %u nuevos %u reusados %u KB | sq %d (%d KB) vq %d (%d KB) | reaperturas %d", (unsigned)sp_new, (unsigned)sp_reuse, (unsigned)sp_kb,
             sq_count, sq_bytes / 1024, vq_count(), vq_bytes / 1024, n_soft_reopen);
#ifdef TEST_TXCANARY
    { size_t l = strlen(o); snprintf(o + l, sz - l, " | tablas fft grandes: %u palabras cambiadas", (unsigned)twitchwii_mem2_canary_bad()); }
#endif
}
void tp_pstat(char *o, int sz) {   /* una linea con la ventana desde la ultima llamada; reinicia */
    snprintf(o, sz, "mostrados %d huecos>100ms %d >200ms %d max %d ms | tarde>100ms %d max %d ms (fuera de rango %d) | bucle>50ms %d max %d ms | audio min %d blq sin_audio %d | vq min %d sq min %d | seg %d max %d ms lentos %d | dec max %d ms >40ms %d | store espera>30ms %d max %d ms | decod %d desc %d | %.1f fps | mem1_libre %u KB mem2_libre %u KB | heap libre %d KB | segbuf nuevos %u reusados %u %u KB",
             ps_shown, ps_gap100, ps_gap200, ps_gapmax, ps_late100, ps_latemax, ps_disc, ps_call50, ps_callmax, ps_aud_min == 9999 ? -1 : ps_aud_min, ps_starve,
             ps_vq_min == 9999 ? -1 : ps_vq_min, ps_sq_min == 9999 ? -1 : ps_sq_min, ps_seg_n, ps_seg_max, ps_seg_slow, ps_dec_max, ps_dec_slow, ps_store_wait, ps_store_max, nframes, ndropped, fps_val,
             (unsigned)(((u32)SYS_GetArena1Hi() - (u32)SYS_GetArena1Lo()) / 1024), (unsigned)(((u32)SYS_GetArena2Hi() - (u32)SYS_GetArena2Lo()) / 1024),
             mallinfo().fordblks / 1024, (unsigned)sp_new, (unsigned)sp_reuse, (unsigned)sp_kb);
    {   /* r20: linea aparte (la de tirones ya pasa los 400 caracteres de dlog) */
        struct mallinfo mi = mallinfo();
        u32 a1 = (u32)SYS_GetArena1Hi() - (u32)SYS_GetArena1Lo(), a2 = (u32)SYS_GetArena2Hi() - (u32)SYS_GetArena2Lo();
        dlog("r20: desc tapado %u | margen real %u KB (heap libre %u + MEM1 sin tomar %u + MEM2 sin tomar %u) | lista max %u ms | r21: tempo %.3f nivel %d estirados %u blq, estirador %u us/iter max %u | colchon %.1f s (anillo %d, cola %d seg %.1f s, publicados %.1f s)",
             (unsigned)ps_drop_hidden, (unsigned)((a1 + a2 + (u32)mi.fordblks) / 1024), (unsigned)(mi.fordblks / 1024), (unsigned)(a1 / 1024), (unsigned)(a2 / 1024),
             (unsigned)ps_list_max, (double)clk_tempo, ts_lvl, (unsigned)ts_out_blk, ts_iters ? (unsigned)(ts_us / ts_iters) : 0u, (unsigned)ts_us_max,
             full_blocks() * (BLKFR / 48000.0) + sq_dur + net_ahead_s, full_blocks(), sq_count, (double)sq_dur, (double)net_ahead_s);
        ts_us = 0; ts_iters = 0; ts_us_max = 0;
    }
    ps_list_max = 0;
    ps_disc = ps_shown = ps_gap100 = ps_gap200 = ps_gapmax = ps_late100 = ps_latemax = ps_call50 = ps_callmax = 0; ps_starve = 0;
    ps_aud_min = ps_vq_min = ps_sq_min = 9999; ps_seg_n = ps_seg_max = ps_seg_slow = ps_dec_max = ps_dec_slow = ps_store_wait = ps_store_max = 0;
}
#endif
int tp_paused(void) { return paused; }
void tp_pause(int on) {
    on = !!on;
    if (on == paused || pstate == TP_IDLE || pstate == TP_ERROR || pstate == TP_ENDED) return;
    if (on) {
        int v = 0; pause_clk = tp_clock(&v); pause_clk_ok = v; pause_t0 = gettime();
        if (voice_on) ASND_PauseVoice(0, 1);
        paused = 1; pause_seen = 1;
        dlog("player: pausa (%.1f s)", pause_clk);
    } else {
        u64 now = gettime(), dt = now - pause_t0;
        if (!vod_mode) live_delay += ticks_to_microsecs(dt) / 1e6;
        { u32 l = IRQ_Disable(); clk_t0 += dt; anchor_t += dt; IRQ_Restore(l); }   /* v1.8.7 r3: sin interrupciones en medio del += de 64 bits */
        last_show_t = last_clk_move = now; wr_u64(&last_seg_t, now); wr_u64(&unpause_t, now);
        paused = 0;
        if (voice_on) ASND_PauseVoice(0, 0);
        dlog("player: reanudar (detras del vivo %.0f s)", live_delay);
    }
}
/* reinicia los hilos sin contar como falla (volver al vivo, buscar, cambiar calidad) */
static void soft_restart(const char *st) {
    if (pstate == TP_IDLE) return;
    if (paused) { paused = 0; if (voice_on) ASND_PauseVoice(0, 0); }
    snprintf(pstatus, sizeof(pstatus), "%s", st);
    abort_req = 1; wd_phase = 1; wd_t = gettime() - (u64)secs_to_ticks(1); pstate = TP_CONNECTING;
    wait_pic = 1; wait_t = gettime();
}
/* interfaz nueva (igual que KickWii): indicador de carga mientras abre o busca, hasta el primer cuadro nuevo */
int tp_waiting(void) {
    if (paused || pstate == TP_IDLE || pstate == TP_ERROR || pstate == TP_ENDED) return 0;
    if (pstate == TP_CONNECTING || pstate == TP_BUFFERING) return 1;
    if (seek_disp >= 0) { tp_position(); if (seek_disp >= 0) return 1; }
    /* sin el primer cuadro nuevo todavia: indicador (y no "Solo audio", que al buscar al final de un VOD aparecia un
     * instante); si a los 6 s sigue sin pista de video, es de verdad solo audio */
    return wait_pic && cur_vmode != VM_AUDIO && (has_video || ticks_to_millisecs(gettime() - wait_t) < 6000);
}
double tp_live_delay(void) {
    double d = live_delay;
    if (paused && !vod_mode) d += ticks_to_microsecs(gettime() - pause_t0) / 1e6;
    return d;
}
void tp_go_live(void) {
    if (vod_mode) return;
    live_delay = 0; pause_seen = 0;
    soft_restart(T("Volviendo al vivo..."));
    dlog("player: volver al vivo");
}
double tp_duration(void) { return vod_mode ? vod_total : 0; }
double tp_position(void) {
    if (!vod_mode) return 0;
    if (seek_disp >= 0) {
        int v = 0; double c = tp_clock(&v);
        if (pstate == TP_PLAYING && v && pts_first_ok && c >= pts_first + skip_rel - 0.5) seek_disp = -1;
        else return seek_disp;
    }
    int v = 0; double c = tp_clock(&v);
    if (!v || !pts_first_ok) return seek_base + skip_rel;
    double p = seek_base + (c - pts_first);
    if (p < 0) p = 0;
    if (vod_total > 0 && p > vod_total) p = vod_total;
    return p;
}
/* v1.6: posicion para el chat del VOD. Sigue el PTS del ultimo cuadro de video MOSTRADO, no el reloj del audio: si el video se
   atasca (tras buscar hace falta una clave, o la CPU no da) el audio sigue sonando y el reloj corria hasta ~10 s por delante,
   y el chat salia adelantado hasta que volvia el video. Asi el chat espera al video y, mientras no haya un cuadro nuevo,
   se queda en el punto pedido. Sin video (solo audio, canal sin pista de video) se usa el reloj del audio como antes. */
double tp_chat_position(void) {
    if (!vod_mode) return 0;
    if (seek_disp >= 0) return seek_disp;                     /* buscando: el punto pedido */
#ifdef HOME_DEMO
    { static int am = -1; if (am < 0) { char b[16] = ""; am = sh_cfg_read("prueba-chatpos.txt", b, sizeof b) && !strcmp(b, "audio"); } if (am) return tp_position(); }
#endif
    int video = cur_vmode != VM_AUDIO && (has_video || (wait_pic && ticks_to_millisecs(gettime() - wait_t) < 6000));
    if (!video) return tp_position();
    if (!vshown_ok || !pts_first_ok) return seek_base + skip_rel;   /* aun no se mostro un cuadro desde el inicio/la busqueda */
    double p = seek_base + (vshown_pts - pts_first);
    if (p < 0) p = 0;
    if (vod_total > 0 && p > vod_total) p = vod_total;
    return p;
}
void tp_seek(double t) {
    if (!vod_mode || pstate == TP_IDLE) return;
    if (t < 0) t = 0;
    if (vod_total > 1 && t > vod_total - 1) t = vod_total - 1;
    seek_disp = t; vshown_ok = 0;
#ifdef HOME_DEMO
    ps_reset_req = 1;
#endif
    if (vod_mode == 2) { seek_base = 0; skip_rel = t; }
    else { seek_target = t; seek_base = t; skip_rel = 0; }
    if (pstate == TP_ENDED) { pstate = TP_CONNECTING; wd_phase = 1; wd_t = gettime() - (u64)secs_to_ticks(1); abort_req = 1; snprintf(pstatus, sizeof(pstatus), "%s", T("Buscando...")); }
    else soft_restart(T("Buscando..."));
    dlog("player: buscar %.1f s (de %.0f)", t, vod_total);
}
/* calidad: 0 automatica (hasta el limite), 1 liviana (160p), 2 solo audio */
void tp_set_quality(int q) {
    double pos = vod_mode ? tp_position() : 0;
    lowq = q == 1; cur_vmode = q == 2 ? VM_AUDIO : VM_AUTO;
    if (vod_mode) tp_seek(pos);
    else { live_delay = 0; soft_restart(T("Cambiando calidad...")); }
    dlog("player: calidad %d", q);
}
int tp_quality(void) { return cur_vmode == VM_AUDIO ? 2 : (lowq ? 1 : 0); }
