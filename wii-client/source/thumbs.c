/* thumbs.c - imagenes asincronas .
 *
 * antes habia UN hilo y cada imagen abria una conexion HTTPS nueva
 * (DNS + TCP + handshake TLS con mbedTLS en el CPU de la Wii + parseo del
 * paquete de CA). Ahora:
 *  - 2 hilos de descarga, cada uno con su handle de curl PERSISTENTE:
 *    keep-alive, la conexion a images.kick.com / static-cdn.jtvnw.net se
 *    reutiliza y el handshake se hace una sola vez por host y por hilo;
 *  - los banners grandes se piden a la resolucion de pantalla cuando el CDN
 *    publica ese tamano (Twitch offline 1920x1080 -> 320x180, avatar Kick
 *    fullsize -> medium), con vuelta a la URL original si falla;
 *  - JPEG se decodifica con escala DCT 1/2..1/8 (un banner Kick de 2560x1440
 *    y 3,4 MB ya no se rechaza ni se decodifica entero);
 *  - cache en disco (SD o, si no hay, USB; nunca toca un dispositivo ausente)
 *    para avatares, banners, categorias y emotes: 7 dias. Las miniaturas en
 *    vivo no se guardan (cambian cada pocos minutos);
 *  - emotes del chat (cola propia, 1 descarga a la vez, tambien durante el
 *    video).  */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <dirent.h>
#include <sys/stat.h>
#include <gccore.h>
#include <ogc/lwp.h>
#include <ogc/mutex.h>
#include <ogc/lwp_watchdog.h>
#include <curl/curl.h>
#include "tv.h"
#include "guard.h"
#include "dlog.h"
#include "image_decode.h"
#include "clock_sync.h"
#ifndef BENCH_WAIT
#define BENCH_WAIT 30
#endif

#include <malloc.h>
#define NSLOT 128
#define NWORK_BASE 3                       /* hilos siempre activos */
#define NWORK 6                            /* v1.6: +3 solo con el selector de emotes abierto (descargas en paralelo) */
#define MAXIMG (4 * 1024 * 1024)
#define DISK_TTL (7 * 86400)
#define EMOTE_H 32
#define EMOTE_MAX (384 * 1024)
/* emotes animados. Cuadros reducidos al alto del chat (RGB565), con tope por emote y
 * un presupuesto global; lo que no entra se muestra con el primer cuadro (estatico). */
#define ANIM_H 18
#define ANIM_MAXW 72
#define ANIM_MAXF 48
#define ANIM_MAXB (64 * 1024)
#define ANIM_BUDGET (1536 * 1024)
#define ANIM_DISK_SESSION (16 * 1024 * 1024)
/* con 128 slots tambien se acota la RAM de las imagenes estaticas (banners de 230 KB) */
#define IMG_BUDGET (8 * 1024 * 1024)
static volatile u32 img_bytes;
enum { A_NONE = 0, A_OK, A_STATIC, A_LATER };   /* anim_st: sin probar, cargada, no animado/no entra, reintentar */
static volatile u32 anim_bytes, anim_count, anim_peak, anim_evicted, anim_rejected, disk_anim_written;
static u32 now_ms(void) { return (u32)ticks_to_millisecs(gettime()); }
enum { S_FREE = 0, S_WANT, S_LOADING, S_READY, S_FAIL };
typedef struct {
    char path[768];
    int state, emote;
    u64 retry; unsigned failures;
    u32 used, seq;
    kimg_t img;
    kanim_t *anim; int anim_want, anim_st; u32 anim_used, anim_retry;
} slot_t;
typedef struct { CURL *c; unsigned char *buf; int cap, n, lim; u64 dl; volatile int active; volatile int warm; int id; int prio; lwp_t th; char eb[CURL_ERROR_SIZE]; } worker_t;
static slot_t slots[NSLOT];
static worker_t workers[NWORK];
static mutex_t mtx;
static volatile int paused = 0, gen = 0, burst = 0;
/* v1.6 r19: con el selector abierto los hilos suben a 58 (por encima del video, 52) para que una pagina no tarde minutos.
   Se probo bajarlos a 50 con video en marcha (r19-Ee1 vs r19-Ef1, mismo canal en vivo): pagina completa 2,9 s a 50 vs 2,6 s a 58
   y ninguna diferencia en el video al cerrar; con el redibujado completo de antes, a 50 no llegaba ni una imagen en 70 s (r19-Eb).
   El tiron de ~0,8 s al cerrar venia del decodificador frenado sin consumidor (ver store_frame en tvplayer.c), no de esta prioridad:
   queda en 58 (el video no se ve mientras el selector esta abierto). -DEMO_PRIO_VIDEO=N para probar otro valor. */
#define PRIO_IDLE 30
/* r23 (Ronda 26 nota 1): con 58 (por encima del video, 52) el decodificador se quedaba sin CPU mientras bajaban/decodificaban los emotes y el
   control de r22 (> 1 s de atraso) llegaba tarde: con 50 emotes frios al cerrar quedaban cuadros hasta 5-6 s atrasados, hueco de ~0,3-0,7 s y 50
   descartes, y la pagina tardaba 6,3-7,5 s por las pausas del control. Ahora las descargas y decodificaciones de emotes van SIEMPRE por debajo del
   video (48) mientras hay video: el decodificador nunca espera por ellos y la pagina carga con la CPU que sobra (Dolphin con reloj 0,8x: pagina
   6313 -> 3937 ms, atraso 0, 0 descartes al cerrar). */
#ifndef EMO_PRIO_VIDEO
#define EMO_PRIO_VIDEO 48
#endif
/* r22 (Ronda 25 nota 3): con 50 emotes frios y video en vivo, las descargas a 58 dejaban al decodificador (52) sin CPU: se atrasaba hasta
   7 s y al cerrar el selector habia un hueco de 717 ms y 62 cuadros descartados (con 33 emotes no pasaba). Ahora, si el video va
   atrasado mas de 1 s, las descargas bajan por debajo del video (EMO_PRIO_LAG) y los hilos extra no toman emotes nuevos, hasta que
   el atraso baja de 0,4 s. Se reevalua en cada vuelta del hilo y en cada cuadro de la UI (thumbs_frame). */
#ifndef EMO_PRIO_LAG
#define EMO_PRIO_LAG 44
#endif
static volatile int vlag = 0; static u32 vlag_n = 0, vlag_ms_max = 0; static u64 vlag_t0 = 0, vlag_cool = 0;
static int burst_prio(void) {
    if (!(tp_state() == TP_PLAYING && tp_has_video())) { vlag = 0; return 58; }
    int l = tp_video_lag_ms();
    if ((u32)l > vlag_ms_max) vlag_ms_max = l;
    u64 now = gettime();
    if (vlag) { if (l < 400 || ticks_to_millisecs(now - vlag_t0) > 2000) { vlag = 0; vlag_cool = now + millisecs_to_ticks(1500); } }   /* tope de 2 s por tanda y 1,5 s de descanso: la pagina nunca va a menos de ~57% de la velocidad */
    else if (l > 1000 && now >= vlag_cool) { vlag = 1; vlag_n++; vlag_t0 = now; }
    return vlag ? EMO_PRIO_LAG : EMO_PRIO_VIDEO;
}
static u32 tick = 0, seqn = 0;
static char cache_dir[112];
static int cache_state = 0;   /* 0 sin probar, 1 ok, -1 sin dispositivo */
static mutex_t dmtx;

#ifdef IMGBENCH
static volatile int bench_on;
static void bench_start(void);
static const kimg_t *get_impl(const char *path, int emote);
#endif
#if defined(IMGTRACE) || defined(IMGBENCH)
static u64 t0;
static FILE *trace;
static char trace_fn[128];   /* se reabre en cada linea: la SD de la Wii (libfat) no vuelca el archivo abierto aunque se haga fflush */
static mutex_t tmtx;
static void tlog(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
#include <stdarg.h>
static void tlog(const char *fmt, ...) {
    if (!trace) return;
    va_list ap; LWP_MutexLock(tmtx);
    unsigned ms = (unsigned)ticks_to_millisecs(gettime() - t0);
    fclose(trace); trace = fopen(trace_fn, "a");
    if (trace) {
        fprintf(trace, "[%7u] ", ms);
        va_start(ap, fmt); vfprintf(trace, fmt, ap); va_end(ap);
        fputc('\n', trace); fclose(trace); trace = fopen(trace_fn, "a");
    }
    LWP_MutexUnlock(tmtx);
}
#define TLOG(...) tlog(__VA_ARGS__)
#else
#define TLOG(...) do { } while (0)
#endif

/* ---------------------------------------------------------- URLs */
static int starts(const char *s, const char *p) { return !strncmp(s, p, strlen(p)); }
/* Live preview thumbnails change every few minutes: RAM only. */
static int disk_ok(const char *url) {
    if (!starts(url, "https://")) return 0;                 /* companion LAN: ya es KWI1 local */
    if (strstr(url, "/video_thumbnails/") || strstr(url, "/previews-ttv/") || strstr(url, "/livestream")) return 0;
    if (strstr(url, "/cf_vods/") || strstr(url, "vod-secure") || strstr(url, "/thumb/")) return 0;
    return 1;
}
/* Display-size variant published by the CDN. *alt receives the original (fallback). */
static void rewrite(const char *in, char *out, int sz, char *alt, int asz) {
    const char *p;
    snprintf(out, sz, "%s", in); alt[0] = 0;
    if (asz < 1) return;
    /* Twitch: ...-channel_offline_image-1920x1080.png -> -320x180.png (verificado: existe) */
    if (starts(in, "https://static-cdn.jtvnw.net/") && (p = strstr(in, "-channel_offline_image-1920x1080."))) {
        snprintf(out, sz, "%.*s-channel_offline_image-320x180.%s", (int)(p - in), in, p + strlen("-channel_offline_image-1920x1080."));
        snprintf(alt, asz, "%s", in);
        return;
    }
    /* Twitch: avatares 300x300 / 600x600 -> 70x70 */
    if (starts(in, "https://static-cdn.jtvnw.net/") && strstr(in, "-profile_image-") &&
        ((p = strstr(in, "-300x300.")) || (p = strstr(in, "-600x600.")) || (p = strstr(in, "-150x150.")))) {
        snprintf(out, sz, "%.*s-70x70.%s", (int)(p - in), in, p + 9);
        snprintf(alt, asz, "%s", in);
        return;
    }
    /* Kick: avatar fullsize (350x350) -> medium (150x150) */
    if (starts(in, "https://files.kick.com/images/user/") && (p = strstr(in, "-fullsize.webp"))) {
        snprintf(out, sz, "%.*s-medium.webp%s", (int)(p - in), in, p + strlen("-fullsize.webp"));
        snprintf(alt, asz, "%s", in);
        return;
    }
    /* Kick emotes: /fullsize primero (desde 2025 casi ningun emote tiene /static: 403)
       y /static (56x56 WebP, ~1 KB) si el fullsize pasa el tope o falla */
    if (starts(in, "https://files.kick.com/emotes/") && (p = strstr(in, "/static")) && !p[7]) {
        snprintf(out, sz, "%.*s/fullsize", (int)(p - in), in);
        snprintf(alt, asz, "%s", in);
        return;
    }
}

/* ---------------------------------------------------------- disco */
static unsigned fnv(const char *s) { unsigned h = 2166136261u; while (*s) { h ^= (unsigned char)*s++; h *= 16777619u; } return h; }
static int cache_ready(void) {
    if (cache_state) return cache_state > 0;
    LWP_MutexLock(dmtx);
    if (!cache_state) {
        char d[2][96]; struct stat st;
        if (fs_data_dirs(TV_APP_NAME, d, 1) < 1) cache_state = -1;
        else {
            snprintf(cache_dir, sizeof(cache_dir), "%scache", d[0]);
            mkdir(cache_dir, 0777);   /* pasa por fsguard: un dispositivo ausente da ENODEV */
            cache_state = (!stat(cache_dir, &st) && S_ISDIR(st.st_mode)) ? 1 : -1;
        }
    }
    LWP_MutexUnlock(dmtx);
    return cache_state > 0;
}
static void cache_name(const char *url, char *out, int sz) { snprintf(out, sz, "%s/%08x.img", cache_dir, fnv(url)); }
/* "KWC1" epoch(4) urllen(2) paylen(4) url payload */
static int disk_load(const char *url, worker_t *w) {
    char fn[140]; unsigned char h[14]; int ok = 0;
    if (!cache_ready()) return 0;
    cache_name(url, fn, sizeof(fn));
    LWP_MutexLock(dmtx);
    FILE *f = fopen(fn, "rb");
    if (f) {
        if (fread(h, 1, 14, f) == 14 && !memcmp(h, "KWC1", 4)) {
            long ep = ((long)h[4] << 24) | (h[5] << 16) | (h[6] << 8) | h[7];
            int ul = (h[8] << 8) | h[9];
            int pl = (h[10] << 24) | (h[11] << 16) | (h[12] << 8) | h[13];
            long long now = sh_clock_now();
            char u[768];
            if (ul > 0 && ul < (int)sizeof(u) && pl > 8 && pl <= w->cap && now - ep < DISK_TTL && now - ep > -86400 &&
                fread(u, 1, ul, f) == (size_t)ul) {
                u[ul] = 0;
                if (!strcmp(u, url) && fread(w->buf, 1, pl, f) == (size_t)pl) { w->n = pl; ok = 1; }
            }
        }
        fclose(f);
        if (!ok) unlink(fn);
    }
    LWP_MutexUnlock(dmtx);
    return ok;
}
static void disk_save_now(const char *url, const unsigned char *data, int n, const kimg_t *im);
/* v1.6: la escritura en la SD (fopen/fwrite/fclose, 20-100 ms en la Wii real) la hacia el propio hilo de descarga con el
   candado del disco tomado, asi que tambien frenaba a los otros hilos que querian leer su emote del cache. Ahora las
   imagenes chicas (emotes) se copian a una cola y las guarda un hilo aparte de baja prioridad. */
#define SQ_N 96
typedef struct { char url[300]; unsigned char *data; int n, w, h; } sq_t;
static sq_t sq[SQ_N]; static int sq_h, sq_c; static mutex_t sqm; static lwp_t sq_th = LWP_THREAD_NULL; static int sq_up;
static void *saver(void *a) {
    (void)a;
    while (1) {
        sq_t it; int have = 0;
        LWP_MutexLock(sqm);
        if (sq_c) { it = sq[sq_h]; sq_h = (sq_h + 1) % SQ_N; sq_c--; have = 1; }
        LWP_MutexUnlock(sqm);
        if (!have) { usleep(80000); continue; }
        kimg_t im = { it.w, it.h, NULL };
        disk_save_now(it.url, it.data, it.n, &im);
        free(it.data);
    }
    return NULL;
}
static void disk_save(const char *url, const unsigned char *data, int n, const kimg_t *im) {
    if (n > 24 * 1024 || 8 + im->w * im->h * 3 < n || strlen(url) >= sizeof(sq[0].url) || !cache_ready()) { disk_save_now(url, data, n, im); return; }
    if (!sq_up) { LWP_MutexInit(&sqm, false); if (LWP_CreateThread(&sq_th, saver, NULL, NULL, 24 * 1024, 20) == 0) sq_up = 1; else { disk_save_now(url, data, n, im); return; } }
    unsigned char *cp = malloc(n);
    if (!cp) return;
    memcpy(cp, data, n);
    LWP_MutexLock(sqm);
    if (sq_c < SQ_N) { sq_t *q = &sq[(sq_h + sq_c) % SQ_N]; snprintf(q->url, sizeof q->url, "%s", url); q->data = cp; q->n = n; q->w = im->w; q->h = im->h; sq_c++; cp = NULL; }
    LWP_MutexUnlock(sqm);
    free(cp);
}
static void disk_save_now(const char *url, const unsigned char *data, int n, const kimg_t *im) {
    char fn[140]; unsigned char h[14];
    if (!cache_ready()) return;
    int ul = strlen(url), raw = 8 + im->w * im->h * 3, use_raw = raw < n;
    int pl = use_raw ? raw : n;
    long ep = (long)sh_clock_now();
    memcpy(h, "KWC1", 4);
    h[4] = ep >> 24; h[5] = ep >> 16; h[6] = ep >> 8; h[7] = ep;
    h[8] = ul >> 8; h[9] = ul; h[10] = pl >> 24; h[11] = pl >> 16; h[12] = pl >> 8; h[13] = pl;
    cache_name(url, fn, sizeof(fn));
    LWP_MutexLock(dmtx);
    FILE *f = fopen(fn, "wb");
    if (f) {
        int good = fwrite(h, 1, 14, f) == 14 && fwrite(url, 1, ul, f) == (size_t)ul;
        if (good && !use_raw) good = fwrite(data, 1, n, f) == (size_t)n;
        else if (good) {
            unsigned char hd[8] = { 'K', 'W', 'I', '1', im->w >> 8, im->w, im->h >> 8, im->h };
            unsigned char row[320 * 3];
            good = fwrite(hd, 1, 8, f) == 8;
            for (int y = 0; good && y < im->h; y++) {
                const u32 *s = im->px + y * im->w;
                for (int x = 0; x < im->w; x++) { row[x * 3] = s[x] >> 16; row[x * 3 + 1] = s[x] >> 8; row[x * 3 + 2] = s[x]; }
                good = fwrite(row, 1, im->w * 3, f) == (size_t)(im->w * 3);
            }
        }
        if (fclose(f) || !good) unlink(fn);
    }
    LWP_MutexUnlock(dmtx);
}
/* "KWA1" epoch(4) urllen(2) w(1) h(1) n(1) url delays(2*n) frames(n*w*h*2); n=0 = no animado */
static void anim_name(const char *url, char *out, int sz) { char k[800]; snprintf(k, sizeof k, "anim:%.790s", url); snprintf(out, sz, "%s/%08x.anm", cache_dir, fnv(k)); }
static int anim_disk_load(const char *url, kanim_t **out) {
    char fn[140]; unsigned char h[13]; int ok = 0;
    *out = NULL;
    if (!cache_ready()) return 0;
    anim_name(url, fn, sizeof fn);
    LWP_MutexLock(dmtx);
    FILE *f = fopen(fn, "rb");
    if (f) {
        if (fread(h, 1, 13, f) == 13 && !memcmp(h, "KWA1", 4)) {
            long ep = ((long)h[4] << 24) | (h[5] << 16) | (h[6] << 8) | h[7];
            int ul = (h[8] << 8) | h[9], w = h[10], hh = h[11], n = h[12];
            long long now = sh_clock_now(); char u[768];
            if (ul > 0 && ul < (int)sizeof u && now - ep < DISK_TTL && now - ep > -86400 && fread(u, 1, ul, f) == (size_t)ul) {
                u[ul] = 0;
                if (!strcmp(u, url)) {
                    if (!n) ok = 1;   /* marcado como no animado */
                    else if (w >= 1 && w <= ANIM_MAXW && hh == ANIM_H && n >= 2 && n <= ANIM_MAXF && n * w * hh * 2 <= ANIM_MAXB) {
                        kanim_t *a = calloc(1, sizeof *a);
                        if (a) { a->px = malloc(n * w * hh * 2); a->dly = malloc(n * 2); }
                        if (a && a->px && a->dly) {
                            unsigned char dl[2 * ANIM_MAXF];
                            if (fread(dl, 1, 2 * n, f) == (size_t)(2 * n) && fread(a->px, 2, n * w * hh, f) == (size_t)(n * w * hh)) {
                                a->n = n; a->w = w; a->h = hh; a->total = 0;
                                for (int i = 0; i < n; i++) { a->dly[i] = (dl[2 * i] << 8) | dl[2 * i + 1]; if (a->dly[i] < 20) a->dly[i] = 100; a->total += a->dly[i]; }
                                a->bytes = sizeof *a + n * w * hh * 2 + n * 2;
                                *out = a; ok = 1;
                            }
                        }
                        if (!ok && a) anim_free(a);
                    }
                }
            }
        }
        fclose(f);
        if (!ok) unlink(fn);
    }
    LWP_MutexUnlock(dmtx);
    return ok;
}
static void anim_disk_save(const char *url, const kanim_t *a) {
    char fn[140]; unsigned char h[13];
    if (!cache_ready()) return;
    u32 sz = 13 + strlen(url) + (a ? a->n * 2 + a->n * a->w * a->h * 2 : 0);
    if (disk_anim_written + sz > ANIM_DISK_SESSION) return;   /* tope por sesion */
    int ul = strlen(url); long ep = (long)sh_clock_now();
    memcpy(h, "KWA1", 4);
    h[4] = ep >> 24; h[5] = ep >> 16; h[6] = ep >> 8; h[7] = ep; h[8] = ul >> 8; h[9] = ul;
    h[10] = a ? a->w : 0; h[11] = a ? a->h : 0; h[12] = a ? a->n : 0;
    anim_name(url, fn, sizeof fn);
    LWP_MutexLock(dmtx);
    FILE *f = fopen(fn, "wb");
    if (f) {
        int good = fwrite(h, 1, 13, f) == 13 && fwrite(url, 1, ul, f) == (size_t)ul;
        if (good && a) {
            unsigned char dl[2 * ANIM_MAXF];
            for (int i = 0; i < a->n; i++) { dl[2 * i] = a->dly[i] >> 8; dl[2 * i + 1] = a->dly[i]; }
            good = fwrite(dl, 1, 2 * a->n, f) == (size_t)(2 * a->n) && fwrite(a->px, 2, a->n * a->w * a->h, f) == (size_t)(a->n * a->w * a->h);
        }
        if (fclose(f) || !good) unlink(fn); else disk_anim_written += sz;
    }
    LWP_MutexUnlock(dmtx);
}
/* Una vez por sesion, con los hilos ociosos: borra lo vencido; si hay demasiados archivos, todo. */
static void disk_sweep(void) {
    static int done = 0;
    if (done || !cache_ready()) return;
    done = 1;
    LWP_MutexLock(dmtx);
    DIR *d = opendir(cache_dir); struct dirent *e; int n = 0, del = 0; long long total = 0;
    char fn[200]; long long now = sh_clock_now();
    if (d) {
        while ((e = readdir(d)) != NULL && n < 3000) {
            if (e->d_name[0] == '.') continue;
            n++;
            snprintf(fn, sizeof(fn), "%s/%.80s", cache_dir, e->d_name);   /* los nombres del cache son cortos (hash hex) */
            FILE *f = fopen(fn, "rb"); unsigned char h[8]; int bad = 1; struct stat st;
            if (f) { if (fread(h, 1, 8, f) == 8 && (!memcmp(h, "KWC1", 4) || !memcmp(h, "KWA1", 4))) { long ep = ((long)h[4] << 24) | (h[5] << 16) | (h[6] << 8) | h[7]; bad = now - ep >= DISK_TTL || now - ep < -86400; } fclose(f); }
            if (!bad && !stat(fn, &st)) total += st.st_size;
            if (bad || n > 1200 || total > 40LL * 1024 * 1024) { unlink(fn); del++; }
        }
        closedir(d);
    }
    LWP_MutexUnlock(dmtx);
    TLOG("cache sweep: %d archivos, %d borrados", n, del); (void)del;
}

/* ---------------------------------------------------------- red */
static size_t wr(char *p, size_t s, size_t n, void *u) {
    worker_t *w = (worker_t *)u;
    size_t k = s * n;
    if (w->n + (int)k > w->lim) return 0;   /* emote GIF enorme: se queda como texto */
    if (w->n + (int)k > w->cap) {
        int nc = w->cap > 0 ? w->cap : 256 * 1024; while (nc < w->n + (int)k) nc *= 2;
        if (nc > MAXIMG || w->n + (int)k > w->lim) return 0;
        unsigned char *nb = realloc(w->buf, nc);
        if (!nb) return 0;
        w->buf = nb; w->cap = nc;
    }
    memcpy(w->buf + w->n, p, k);
    w->n += k;
    return k;
}
typedef struct { int epoch, emote; u64 dl; } prog_t;
static int image_progress(void *v, curl_off_t a, curl_off_t b, curl_off_t c, curl_off_t d) {
    (void)a; (void)b; (void)c; (void)d;
    prog_t *p = (prog_t *)v;
    return (paused && !p->emote) || p->epoch != gen || (p->dl && gettime() >= p->dl);   /* r24: tope de pared del pedido */
}
/* v1.6: sesiones TLS compartidas entre los hilos de descarga (curl share). Cada hilo tiene su conexion, pero las nuevas (los hilos extra del
   selector de emotes, o una reconexion) retoman la sesion ya negociada con el CDN en vez de repetir el handshake completo (cadena de
   certificados + intercambio de claves en el CPU de la Wii). */
static CURLSH *tls_share = NULL;
static mutex_t tls_share_mtx;
static volatile int net_ok_once = 0;   /* ya hubo una descarga HTTPS completa: la sesion TLS esta guardada */
static void ts_lock(CURL *h, curl_lock_data d, curl_lock_access a, void *u) { (void)h; (void)d; (void)a; (void)u; LWP_MutexLock(tls_share_mtx); }
static void ts_unlock(CURL *h, curl_lock_data d, void *u) { (void)h; (void)d; (void)u; LWP_MutexUnlock(tls_share_mtx); }
static void tls_share_init(void) {
    LWP_MutexInit(&tls_share_mtx, true);
    tls_share = curl_share_init();
    if (!tls_share) return;
    curl_share_setopt(tls_share, CURLSHOPT_LOCKFUNC, ts_lock);
    curl_share_setopt(tls_share, CURLSHOPT_UNLOCKFUNC, ts_unlock);
    curl_share_setopt(tls_share, CURLSHOPT_SHARE, CURL_LOCK_DATA_SSL_SESSION);
}
#ifndef EMOTE_BUDGET_MS
#define EMOTE_BUDGET_MS 20000
#endif
#ifndef EMOTE_BUDGET_PICKER_MS
#define EMOTE_BUDGET_PICKER_MS 8000   /* emotes del selector: imagenes chicas estaticas; un emote muerto reintenta 3 veces (4 s entre intentos): antes 3 x 20 s = ~68-80 s de pagina fria */
#endif
/* r24: tope de pared de todos los pedidos de UN intento de emote (animado + estatico + alternativo) */
static int net_get(worker_t *w, const char *url, int epoch, int emote, long *code_out) {
    char eb[CURL_ERROR_SIZE]; long code = 0; prog_t pr = { epoch, emote, w->dl };
    /* r24 (Ronda 27 nota 1): el tope de 20 s era POR PEDIDO y un emote hace hasta 3 seguidos (animado, estatico y alternativo): un emote
       con red lenta (llega a > 1 KB/s y no activa LOW_SPEED) o colgado podia sostener la pagina fria 60-80 s. Ahora w->dl es el tope de
       pared de todo el emote (EMOTE_BUDGET_MS): cada pedido usa lo que queda y el callback de progreso lo corta. */
    long tmo_ms = 20000;
    if (w->dl) {
        u64 now = gettime();
        if (now >= w->dl) { *code_out = 0; return 0; }
        long rem = (long)ticks_to_millisecs(w->dl - now);
        if (rem < tmo_ms) tmo_ms = rem < 300 ? 300 : rem;
    }
    if (!w->c) {
        w->c = curl_easy_init();
        if (!w->c) return 0;
        if (tls_share) curl_easy_setopt(w->c, CURLOPT_SHARE, tls_share);
    }
    CURL *c = w->c;
    sh_curl_common(c, eb);
    curl_easy_setopt(c, CURLOPT_URL, url);
    curl_easy_setopt(c, CURLOPT_HTTPGET, 1L);
    curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, image_progress);
    curl_easy_setopt(c, CURLOPT_XFERINFODATA, &pr);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, wr);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, w);
    curl_easy_setopt(c, CURLOPT_TIMEOUT_MS, tmo_ms);    /* banners grandes por Wi-Fi (20 s); emotes: lo que queda del tope de pared */
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_LIMIT, 1024L);
    curl_easy_setopt(c, CURLOPT_LOW_SPEED_TIME, 6L);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 6L);
    curl_easy_setopt(c, CURLOPT_TCP_KEEPALIVE, 1L);
    curl_easy_setopt(c, CURLOPT_MAXCONNECTS, 4L);
    w->lim = emote ? EMOTE_MAX : MAXIMG;
    curl_easy_setopt(c, CURLOPT_MAXFILESIZE, (long)w->lim);
    w->n = 0;
    int res = curl_easy_perform(c);
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
    *code_out = code;
#if defined(IMGTRACE) || defined(IMGBENCH)
    double tc = 0, ta = 0, tt = 0; long nc = 0;
    curl_easy_getinfo(c, CURLINFO_CONNECT_TIME, &tc); curl_easy_getinfo(c, CURLINFO_APPCONNECT_TIME, &ta);
    curl_easy_getinfo(c, CURLINFO_TOTAL_TIME, &tt); curl_easy_getinfo(c, CURLINFO_NUM_CONNECTS, &nc);
    TLOG("w%d net http=%ld curl=%d bytes=%d newconn=%ld tcp=%.0fms tls=%.0fms total=%.0fms %s", w->id, code, res, w->n, nc, tc * 1000, ta * 1000, tt * 1000, url);
#endif
    if (res != CURLE_OK) { curl_easy_cleanup(w->c); w->c = NULL; }   /* conexion rota: empezar limpio */
    if (res == CURLE_OK && code == 200) net_ok_once = 1;
    return res == CURLE_OK && code == 200 && w->n >= 8;
}
static int decode_buf(const unsigned char *buf, int n, kimg_t *out) {
    if (n < 8) return 0;
    if (memcmp(buf, "KWI1", 4)) return image_decode(buf, n, out);
    int w = (buf[4] << 8) | buf[5], h = (buf[6] << 8) | buf[7];
    if (w <= 0 || h <= 0 || w > 640 || h > 360 || n < 8 + w * h * 3) return 0;
    u32 *px = malloc(w * h * 4);
    if (!px) return 0;
    const unsigned char *s = buf + 8;
    for (int i = 0; i < w * h; i++, s += 3) px[i] = (s[0] << 16) | (s[1] << 8) | s[2];
    out->w = w; out->h = h; out->px = px;
    return 1;
}
/* Emotes: a lo sumo EMOTE_H px de alto (se dibujan a la altura de la linea). */
static void shrink_emote(kimg_t *im) {
    if (im->h <= EMOTE_H || !im->px) return;
    int nw = im->w * EMOTE_H / im->h; if (nw < 1) nw = 1;
    u32 *px = malloc(nw * EMOTE_H * 4);
    if (!px) return;
    for (int y = 0; y < EMOTE_H; y++) for (int x = 0; x < nw; x++) px[y * nw + x] = im->px[(y * im->h / EMOTE_H) * im->w + x * im->w / nw];
    free(im->px); im->px = px; im->w = nw; im->h = EMOTE_H;
}
/* URL de la version animada del emote (Kick /fullsize, Twitch /default/) */
static int anim_url(const char *url, char *out, int sz) {
    const char *p;
    if (starts(url, "https://files.kick.com/emotes/") && (p = strstr(url, "/static")) && !p[7]) { snprintf(out, sz, "%.*s/fullsize", (int)(p - url), url); return 1; }
    if (starts(url, "https://static-cdn.jtvnw.net/emoticons/v2/") && (p = strstr(url, "/static/"))) { snprintf(out, sz, "%.*s/default/%s", (int)(p - url), url, p + 8); return 1; }
    return 0;
}
static int fetch_anim(worker_t *w, const char *url, kimg_t *out, kanim_t **anim, int *ast, int epoch) {
    char au[900]; long code = 0;
    int dok = disk_ok(url);
    u64 s0 = gettime(); (void)s0;
    *anim = NULL;
    if (dok && anim_disk_load(url, anim)) {
        *ast = *anim ? A_OK : A_STATIC;
        if (out->px) { TLOG("w%d anim disk n=%d %s", w->id, *anim ? (*anim)->n : 0, url); return 1; }
        if (disk_load(url, w) && decode_buf(w->buf, w->n, out)) { shrink_emote(out); return 1; }
        anim_free(*anim); *anim = NULL;
    }
    if (!anim_url(url, au, sizeof au)) { *ast = A_STATIC; return 0; }
    if (!net_get(w, au, epoch, 1, &code)) {
        /* 403/404 = no hay version animada; demasiado grande (curl 63/23) = estatico */
        *ast = (code >= 400 && code < 500) || code == 200 ? A_STATIC : A_LATER;
        if (*ast == A_STATIC && dok) anim_disk_save(url, NULL);
        return 0;
    }
    u64 d0 = gettime(); (void)d0;
    kanim_t *a = image_anim(w->buf, w->n, ANIM_H, ANIM_MAXW, ANIM_MAXB, ANIM_MAXF);
    *ast = a ? A_OK : A_STATIC;
    if (dok) anim_disk_save(url, a);
    if (!out->px) {
        if (decode_buf(w->buf, w->n, out)) { shrink_emote(out); if (dok) disk_save(url, w->buf, w->n, out); }
    }
    TLOG("w%d anim decode n=%d %dx%d %ub %ums (total %ums) %s", w->id, a ? a->n : 0, a ? a->w : 0, a ? a->h : 0, a ? (unsigned)a->bytes : 0,
         (unsigned)ticks_to_millisecs(gettime() - d0), (unsigned)ticks_to_millisecs(gettime() - s0), au);
    if (w->cap > 512 * 1024) { unsigned char *nb = realloc(w->buf, 256 * 1024); if (nb) { w->buf = nb; w->cap = 256 * 1024; } }
    *anim = a;
    return out->px != NULL;
}
static int fetch_img2(worker_t *w, const char *url, kimg_t *out, int epoch, int emote, int skip_primary);
static int fetch_img(worker_t *w, const char *url, kimg_t *out, int epoch, int emote) { return fetch_img2(w, url, out, epoch, emote, 0); }
static int fetch_img2(worker_t *w, const char *url, kimg_t *out, int epoch, int emote, int skip_primary) {
    char u1[900], u2[900]; long code = 0;
    u64 s0 = gettime(); (void)s0;
    int dok = disk_ok(url);
    if (dok && disk_load(url, w)) {
        int ok = decode_buf(w->buf, w->n, out);
        TLOG("w%d disk ok=%d bytes=%d %dx%d %ums %s", w->id, ok, w->n, out->w, out->h, (unsigned)ticks_to_millisecs(gettime() - s0), url);
        if (ok) { if (emote) shrink_emote(out); return 1; }
    }
    rewrite(url, u1, sizeof(u1), u2, sizeof(u2));
    if (skip_primary && !u2[0]) return 0;
    int got = skip_primary ? 0 : net_get(w, u1, epoch, emote, &code);
    if (!got && u2[0] && epoch == gen && (!paused || emote)) got = net_get(w, u2, epoch, emote, &code);
    if (!got) return 0;
    u64 d0 = gettime(); (void)d0;
    int ok = decode_buf(w->buf, w->n, out);
    TLOG("w%d decode ok=%d %dx%d %ums (total %ums) %s", w->id, ok, out->w, out->h, (unsigned)ticks_to_millisecs(gettime() - d0), (unsigned)ticks_to_millisecs(gettime() - s0), url);
    if (ok && emote) shrink_emote(out);
    if (ok && dok) disk_save(url, w->buf, w->n, out);
    if (w->cap > 512 * 1024) { unsigned char *nb = realloc(w->buf, 256 * 1024); if (nb) { w->buf = nb; w->cap = 256 * 1024; } }
    return ok;
}

static volatile unsigned ready_gen = 0;
/* r25 (Ronda 28 nota 2): con el selector abierto los hilos de descarga van a EMO_PRIO_VIDEO mientras haya emotes del selector por bajar. Un
   emote muerto (3 intentos fallidos) quedaba contando como pendiente a efectos de la prioridad y la pagina no se daba nunca por terminada:
   ahora un emote que agoto sus intentos cuenta como resuelto. 1 = hay trabajo del selector (o todavia no se pidio ninguno: el catalogo baja). */
static int picker_busy(void) {
    int n2 = 0;
    for (int i = 0; i < NSLOT; i++) {
        const slot_t *s = &slots[i];
        if (s->state == S_FREE || s->emote != 2) continue;
        n2++;
        if (s->state == S_WANT || s->state == S_LOADING || (s->state == S_FAIL && s->failures < 3)) return 1;
    }
    return n2 == 0;
}
int emote_dead(const char *url) {   /* r25: emote del selector que agoto sus intentos */
    int r = 0;
    if (!url || !mtx) return 0;
    LWP_MutexLock(mtx);
    for (int i = 0; i < NSLOT; i++) if (slots[i].state == S_FAIL && slots[i].failures >= 3 && !strcmp(slots[i].path, url)) { r = 1; break; }
    LWP_MutexUnlock(mtx);
    return r;
}
static int pending_locked(void) {
    int n = 0;
    for (int i = 0; i < NSLOT; i++) if (slots[i].state == S_WANT || slots[i].state == S_LOADING) n++;
    return n;
}
static void *thread(void *a) {
    worker_t *w = (worker_t *)a;
    int idle_logged = 1; (void)idle_logged;
    while (1) {
        int i, pick = -1, g;
        char url[940];
        {   /* r19: la prioridad sigue al estado del video (puede arrancar o cortarse con el selector abierto) */
            int want = burst && picker_busy() ? burst_prio() : PRIO_IDLE;
            if (want != w->prio && w->th != LWP_THREAD_NULL) {
#ifdef HOME_DEMO
                if (w->id == 0) dlog("emotes: hilo 0 a prioridad %d (selector %s)", want, picker_busy() ? "con trabajo" : "resuelto");
#endif
                w->prio = want; LWP_SetThreadPriority(w->th, want);
            }
        }
        if (w->id >= NWORK_BASE && !burst) {   /* hilo extra con el selector cerrado: suelta la conexion y la memoria y espera */
            if (w->c) { curl_easy_cleanup(w->c); w->c = NULL; }
            if (w->cap > 128 * 1024) { unsigned char *nb = realloc(w->buf, 128 * 1024); if (nb) { w->buf = nb; w->cap = 128 * 1024; } }
            usleep(50000); continue;
        }
        int nlow = paused && tp_net_low();   /* v1.8.1: con el colchon del video bajo, los emotes del chat esperan (el selector no) */
        LWP_MutexLock(mtx);
        for (i = 0; i < NSLOT; i++) {
            slot_t *s = &slots[i];
            if (s->state != S_WANT) continue;
            if (nlow && s->emote == 1) continue;
            if (paused && !(s->emote && (w->id == 0 || s->emote == 2))) continue;   /* durante el video solo emotes (los del selector, en paralelo) */
            if (s->emote == 1 && w->id != 0 && !paused) continue;   /* emotes del chat: siempre en un solo hilo */
            if (w->id >= NWORK_BASE && (s->emote != 2 || !burst || !net_ok_once || vlag)) continue;   /* r22: ni con el video atrasado */   /* v1.6: los hilos extra solo bajan emotes del selector */
            if (pick < 0 || s->used > slots[pick].used || (s->used == slots[pick].used && s->seq < slots[pick].seq)) pick = i;
        }
        if (pick >= 0) {
            w->active = !slots[pick].emote ? 1 : 2;
            slots[pick].state = S_LOADING;
            if (!strncmp(slots[pick].path, "https://", 8)) snprintf(url, sizeof(url), "%s", slots[pick].path);
            else snprintf(url, sizeof(url), "%s%s", k_server, slots[pick].path);
        }
        int emote = pick >= 0 ? slots[pick].emote : 0;
        int want_anim = pick >= 0 && slots[pick].anim_want && (slots[pick].anim_st == A_NONE || slots[pick].anim_st == A_LATER);
        kimg_t have = { 0, 0, NULL };
        if (pick >= 0 && want_anim) { have = slots[pick].img; }   /* ya tiene el estatico: no volver a bajarlo */
        g = gen;
#if defined(IMGTRACE) || defined(IMGBENCH)
        int pend = pending_locked();
#endif
        LWP_MutexUnlock(mtx);
        if (pick < 0) {
            w->dl = 0;
#if defined(IMGTRACE) || defined(IMGBENCH)
            if (!idle_logged && !pend && w->id == 0) { TLOG("IDLE: nada pendiente"); idle_logged = 1; }
#endif
            if (burst && !w->warm && !w->c && picker_busy() && w->cap >= 8192 && (w->id == 0 || net_ok_once)) {
                /* v1.6: selector de emotes abierto (o por abrirse: el catalogo del canal tarda en bajar) y esta conexion aun no existe:
                   abrirla ya con un emote chico, asi el handshake TLS se solapa con la descarga del catalogo y no con la de la grilla */
                long wc = 0; w->warm = 1;
                net_get(w, "https://static-cdn.jtvnw.net/emoticons/v2/25/static/dark/1.0", g, 2, &wc);
                continue;
            }
            if (w->id == 0 && !paused) disk_sweep();
            usleep(30000); continue;
        }
        idle_logged = 0;
        u64 slot_t0 = gettime();
        w->dl = emote ? slot_t0 + millisecs_to_ticks(emote == 2 ? EMOTE_BUDGET_PICKER_MS : EMOTE_BUDGET_MS) : 0;
        kimg_t im = { 0, 0, NULL };
        kanim_t *an = NULL; int ast = A_NONE, ok;
        if (want_anim) {
            kimg_t tmp = { 0, 0, NULL };
            if (have.px) tmp.w = 1, tmp.px = (u32 *)1;   /* marca: no decodificar el estatico */
            ok = fetch_anim(w, url, &tmp, &an, &ast, g);
            if (!have.px) {
                if (ok) im = tmp;
                else {   /* el pedido animado ya fue al /fullsize de Kick: no bajarlo otra vez */
                    char a1[900], r1[900], r2[900]; int same = anim_url(url, a1, sizeof a1);
                    rewrite(url, r1, sizeof r1, r2, sizeof r2);
                    ok = fetch_img2(w, url, &im, g, emote, same && !strcmp(a1, r1));
                }
            }
            else ok = 1;
        } else ok = fetch_img(w, url, &im, g, emote);
        w->dl = 0;
        LWP_MutexLock(mtx);
        if (want_anim && (g != gen || slots[pick].state != S_LOADING)) { anim_free(an); an = NULL; }
        else if (want_anim) {
            slots[pick].anim_st = ast;
            if (ast == A_LATER) slots[pick].anim_retry = now_ms() + 60000;
            if (an && anim_bytes + an->bytes > ANIM_BUDGET) {   /* presupuesto lleno: estatico por ahora */
                anim_free(an); an = NULL; slots[pick].anim_st = A_LATER; slots[pick].anim_retry = now_ms() + 5000; anim_rejected++;
            }
            if (an) { slots[pick].anim = an; slots[pick].anim_used = now_ms(); anim_bytes += an->bytes; anim_count++; if (anim_bytes > anim_peak) anim_peak = anim_bytes; }
            if (have.px) { slots[pick].state = S_READY; w->active = 0; LWP_MutexUnlock(mtx); usleep(20000); continue; }
        }
        if (g != gen || slots[pick].state != S_LOADING) { free(im.px); }
        else if (!ok && paused && !emote) { free(im.px); slots[pick].state = S_WANT; }
        else if (ok) { slots[pick].img = im; slots[pick].state = S_READY; img_bytes += im.w * im.h * 4; ready_gen++; }
        else { free(im.px); slots[pick].state = S_FAIL; slots[pick].failures++; slots[pick].retry = gettime() + millisecs_to_ticks(emote ? (slots[pick].failures < 3 ? 4000 : 600000) : slots[pick].failures < 3 ? 5000 : 60000); }
        w->active = 0;
        LWP_MutexUnlock(mtx);
        usleep(emote ? (burst ? 1000 : 20000) : 2000);   /* emotes: dejar respirar al video/chat (con el selector abierto, a todo vapor) */
    }
    return NULL;
}

void thumbs_flush(void);
#ifdef IMGBENCH
#include "imgbench.inc"
#endif

void thumbs_init(void) {
    memset(slots, 0, sizeof(slots));
    tls_share_init();
    LWP_MutexInit(&mtx, false);
    LWP_MutexInit(&dmtx, false);
#if defined(IMGTRACE) || defined(IMGBENCH)
    LWP_MutexInit(&tmtx, false);
    t0 = gettime();
    { char d[2][96], fn[128]; if (fs_data_dirs(TV_APP_NAME, d, 1) > 0) { snprintf(fn, sizeof(fn), "%simgtrace.log", d[0]); snprintf(trace_fn, sizeof(trace_fn), "%s", fn); trace = fopen(fn, "w"); } }
    TLOG("thumbs: %d hilos, %d slots, cache disco", NWORK, NSLOT);
#endif
    for (int i = 0; i < NWORK; i++) { workers[i].th = LWP_THREAD_NULL; workers[i].id = i; }   /* los extra (>= NWORK_BASE) se crean al abrir el selector */
    for (int i = 0; i < NWORK_BASE; i++) {
        workers[i].cap = 256 * 1024; workers[i].buf = malloc(workers[i].cap);
        if (!workers[i].buf) workers[i].cap = 0;
        workers[i].prio = PRIO_IDLE;
        LWP_CreateThread(&workers[i].th, thread, &workers[i], NULL, 128 * 1024, PRIO_IDLE);
    }
#ifdef IMGBENCH
    bench_start();
#endif
}
static int any_active(int normal_only) {
    for (int i = 0; i < NWORK; i++) if (workers[i].active == 1 || (!normal_only && workers[i].active)) return 1;
    return 0;
}
void thumbs_pause(int p) {
    LWP_MutexLock(mtx); paused = p; LWP_MutexUnlock(mtx);
    /* Do not enter another curl transfer until the workers released their image handles
       (emotes are tiny and keep going while the video plays). */
    /* espera acotada (antes sin limite: un worker trabado en un socket de IOS congelaba
       la pantalla cada cuadro del video). A los 1,5 s se le cortan los sockets; a los 3 s se sigue. */
    u64 t0 = gettime(); int killed = 0;
    while (p && any_active(1)) {
        u32 ms = ticks_to_millisecs(gettime() - t0);
        if (ms > 1500 && !killed) { killed = 1; for (int i = 0; i < NWORK; i++) if (workers[i].active == 1 && workers[i].th != LWP_THREAD_NULL) guard_kill_socks(workers[i].th); }
        if (ms > 3000) break;
        ui_busy_tick(); usleep(10000);
    }
}
/* v1.6: mientras el selector de emotes esta abierto los hilos de descarga suben por encima del video (52): a prioridad 30
   se quedaban sin CPU cuando el decodificador iba justo y una pagina de emotes tardaba minutos. Se restaura al cerrar. */

void thumbs_emote_burst(int on) {
    if (on == burst) return;
    burst = on;
    for (int i = 0; i < NWORK; i++) workers[i].warm = 0;
    if (on) for (int i = NWORK_BASE; i < NWORK; i++) if (workers[i].th == LWP_THREAD_NULL) {   /* primera vez: crear los hilos extra */
        workers[i].cap = 128 * 1024; workers[i].buf = malloc(workers[i].cap);
        if (!workers[i].buf) { workers[i].cap = 0; continue; }
        workers[i].prio = burst_prio();
        if (LWP_CreateThread(&workers[i].th, thread, &workers[i], NULL, 128 * 1024, workers[i].prio) < 0) { workers[i].th = LWP_THREAD_NULL; free(workers[i].buf); workers[i].buf = NULL; workers[i].cap = 0; }
    }
    { int pr = on ? burst_prio() : PRIO_IDLE;
      for (int i = 0; i < NWORK; i++) if (workers[i].th != LWP_THREAD_NULL) { workers[i].prio = pr; LWP_SetThreadPriority(workers[i].th, pr); } }
#ifdef HOME_DEMO
    dlog("emotes: descargas a prioridad %d (video %s) | r22: video atrasado %u veces, max %u ms", on ? burst_prio() : PRIO_IDLE, tp_state() == TP_PLAYING && tp_has_video() ? "en marcha" : "no", (unsigned)vlag_n, (unsigned)vlag_ms_max);
    if (on) { vlag_n = 0; vlag_ms_max = 0; }
#endif
}
/* v1.6: salida de la app. gen++ aborta por el callback de progreso toda descarga en curso (tambien emotes), los hilos
   quedan sin trabajo, y se espera como mucho 1,5 s a que suelten sus sockets (a los 0,8 s se los corta). Sin join. */
/* r19: al empezar la salida (antes de cortar los sockets): ningun hilo arranca una descarga nueva. Antes, entre el corte de
   sockets del principio y thumbs_shutdown un hilo podia empezar otro emote del chat y la salida esperaba 0,8 s su socket. */
void thumbs_quiesce(void) { LWP_MutexLock(mtx); paused = 1; gen++; burst = 0; LWP_MutexUnlock(mtx); }
void thumbs_shutdown(void) {
    LWP_MutexLock(mtx); paused = 1; gen++; burst = 0; LWP_MutexUnlock(mtx);
    u64 t0 = gettime(); int killed = 0;
    while (any_active(0)) {
        u32 ms = ticks_to_millisecs(gettime() - t0);
        if (ms > 100 && !killed) {   /* r19: 100 ms (antes 800): es la salida, el corte es seguro */ killed = 1; for (int i = 0; i < NWORK; i++) if (workers[i].active && workers[i].th != LWP_THREAD_NULL) guard_kill_socks(workers[i].th); }
        if (ms > 1500) break;
        usleep(10000);
    }
    dlog("miniaturas: apagado (%s)", any_active(0) ? "con descargas todavia activas" : "ok");
}
void thumbs_frame(void) {   /* una vez por cuadro dibujado */
    tick++;
    if (burst) {   /* r22: seguir el atraso del video tambien en medio de una descarga larga */
        int pr = picker_busy() ? burst_prio() : PRIO_IDLE;   /* r25: resuelto = baja a reposo (antes pisaba la prioridad de los hilos en cada cuadro) */
        for (int i = 0; i < NWORK; i++) if (workers[i].th != LWP_THREAD_NULL && workers[i].prio != pr) { workers[i].prio = pr; LWP_SetThreadPriority(workers[i].th, pr); }
    }
}
unsigned thumbs_ready_gen(void) { return ready_gen; }   /* interfaz nueva: sube con cada imagen lista (teclado de Buscar redibuja el fondo) */

static void drop_img(slot_t *s) {
    if (s->img.px) { img_bytes -= s->img.w * s->img.h * 4; free(s->img.px); }
    s->img.px = NULL;
}
static void drop_anim(slot_t *s) {
    if (!s->anim) return;
    anim_bytes -= s->anim->bytes; anim_count--;
    anim_free(s->anim); s->anim = NULL;
}
/* emote: 0 imagen, 1 emote del chat (con animacion), 2 emote estatico (selector) */
static const kimg_t *get_impl2(const char *path, int emote, const kanim_t **anim) {
    int i, fr = -1, old = -1;
    const kimg_t *r = NULL;
    u32 nm = now_ms();
    if (anim) *anim = NULL;
    if (!path || !path[0] || (!k_server[0] && strncmp(path, "https://", 8))) return NULL;
    LWP_MutexLock(mtx);
    for (i = 0; i < NSLOT; i++) {
        if (slots[i].state != S_FREE && !strcmp(slots[i].path, path)) {
            slot_t *s = &slots[i];
            s->used = tick;
            if (s->state == S_FAIL && (!paused || emote) && gettime() >= s->retry) s->state = S_WANT;
            if (emote == 1) {
                if (!s->anim_want) { s->anim_want = 1; s->emote = 1; }
                if (s->anim) { s->anim_used = nm; if (anim) *anim = s->anim; }
                else if (s->state == S_READY && (s->anim_st == A_NONE || (s->anim_st == A_LATER && (int)(nm - s->anim_retry) >= 0))) s->state = S_WANT;
            }
            r = (s->state == S_READY || (s->state != S_FAIL && s->img.px)) ? &s->img : NULL;
            LWP_MutexUnlock(mtx);
            return r;
        }
        if (slots[i].state == S_FREE && fr < 0) fr = i;
        /* no expulsar algo que se esta mostrando (ni una animacion vista hace < 3 s) */
        if (slots[i].state != S_LOADING && !(slots[i].anim && nm - slots[i].anim_used < 3000) &&
            (old < 0 || slots[i].used < slots[old].used)) old = i;
    }
    if (fr < 0 && old >= 0 && tick - slots[old].used > 2) {
        fr = old;
        drop_img(&slots[fr]);
        drop_anim(&slots[fr]);
    }
    /* presupuesto de imagenes estaticas: soltar las menos usadas (no visibles) */
    while (fr >= 0 && img_bytes > IMG_BUDGET) {
        int v = -1;
        for (i = 0; i < NSLOT; i++) if (i != fr && slots[i].state == S_READY && slots[i].img.px && tick - slots[i].used > 2 &&
                                        !(slots[i].anim && nm - slots[i].anim_used < 3000) && (v < 0 || slots[i].used < slots[v].used)) v = i;
        if (v < 0) break;
        drop_img(&slots[v]); drop_anim(&slots[v]); slots[v].state = S_FREE;
    }
    if (fr >= 0) {
        slot_t *s = &slots[fr];
        snprintf(s->path, sizeof(s->path), "%s", path);
        s->failures = 0; s->retry = 0;
        s->state = S_WANT; s->emote = emote;
        s->used = tick; s->seq = seqn++;
        s->anim = NULL; s->anim_want = emote == 1; s->anim_st = A_NONE; s->anim_used = nm; s->anim_retry = 0;
    }
    LWP_MutexUnlock(mtx);
    return NULL;
}
static const kimg_t *get_impl(const char *path, int emote) { return get_impl2(path, emote, NULL); }
/* sólo desde el hilo principal, con la lista de animaciones visibles vacia
 * (chat_anim_reset): libera las animaciones menos usadas hasta quedar bajo 7/8 del presupuesto. */
void thumbs_anim_gc(void) {
    u32 nm = now_ms();
    LWP_MutexLock(mtx);
    while (anim_bytes > ANIM_BUDGET * 7 / 8) {
        int v = -1;
        for (int i = 0; i < NSLOT; i++) if (slots[i].anim && slots[i].state != S_LOADING && (v < 0 || slots[i].anim_used < slots[v].anim_used)) v = i;
        if (v < 0 || nm - slots[v].anim_used < 1500) break;   /* lo visible se queda */
        drop_anim(&slots[v]); slots[v].anim_st = A_LATER; slots[v].anim_retry = nm + 3000; anim_evicted++;
    }
    LWP_MutexUnlock(mtx);
}
void thumbs_mem(char *out, int cap) {
    struct mallinfo mi = mallinfo();
    int ns = 0; u32 sb = img_bytes;
    LWP_MutexLock(mtx);
    for (int i = 0; i < NSLOT; i++) if (slots[i].state != S_FREE) ns++;
    LWP_MutexUnlock(mtx);
    snprintf(out, cap, "slots=%d img=%uKB anim=%u/%uKB peak=%uKB evict=%u rej=%u heap_used=%dKB heap_free=%dKB mem1_free=%uKB mem2_free=%uKB",
             ns, (unsigned)(sb / 1024), (unsigned)anim_count, (unsigned)(anim_bytes / 1024), (unsigned)(anim_peak / 1024), (unsigned)anim_evicted, (unsigned)anim_rejected,
             mi.uordblks / 1024, mi.fordblks / 1024,
             (unsigned)(((u32)SYS_GetArena1Hi() - (u32)SYS_GetArena1Lo()) / 1024), (unsigned)(((u32)SYS_GetArena2Hi() - (u32)SYS_GetArena2Lo()) / 1024));
}
#ifdef IMGBENCH
const kimg_t *thumb_get(const char *path) { return bench_on ? NULL : get_impl(path, 0); }
#else
const kimg_t *thumb_get(const char *path) { return get_impl(path, 0); }
#endif
const kimg_t *emote_get(const char *url) { return get_impl(url, 2); }
/* precarga (pagina siguiente del selector): entra a la cola con menos prioridad que lo visible (que se toca en cada cuadro) */
void emote_prefetch(const char *url) {
    u32 save = tick; tick = tick > 40 ? tick - 40 : 0;
    get_impl(url, 2);
    tick = save;
}
const kimg_t *emote_get_anim(const char *url, const kanim_t **anim) { return get_impl2(url, 1, anim); }

void chat_anim_reset(void);
void thumbs_flush(void) {
    int i;
    chat_anim_reset();
    LWP_MutexLock(mtx);
    gen++;
    for (i = 0; i < NSLOT; i++) {
        if (slots[i].state == S_LOADING) {
            /* el hilo descarta su resultado; lo que ya tenia el slot se libera aca */
            drop_img(&slots[i]); drop_anim(&slots[i]);
            slots[i].state = S_FREE; continue;
        }
        drop_img(&slots[i]);
        drop_anim(&slots[i]);
        slots[i].state = S_FREE;
    }
    LWP_MutexUnlock(mtx);
}

int thumbs_pending(void) {
    LWP_MutexLock(mtx);
    int n = pending_locked();
    LWP_MutexUnlock(mtx);
    return n;
}

/* interfaz nueva: soltar miniaturas que ya no estan a la vista (no usadas en los ultimos
 * cuadros) mientras la memoria de imagenes pase de keep_bytes, y cancelar descargas pendientes
 * de tarjetas que se scrollearon fuera de la pantalla. Los emotes y lo visible no se tocan. */
void thumbs_trim(unsigned keep_bytes) {
    u32 nm = now_ms();
    LWP_MutexLock(mtx);
    for (int i = 0; i < NSLOT; i++)
        if (slots[i].state == S_WANT && !slots[i].emote && tick - slots[i].used > 3) { drop_img(&slots[i]); slots[i].state = S_FREE; }
    while (img_bytes > keep_bytes) {
        int v = -1;
        for (int i = 0; i < NSLOT; i++) if (slots[i].state == S_READY && slots[i].img.px && !slots[i].emote && tick - slots[i].used > 3 &&
                                            !(slots[i].anim && nm - slots[i].anim_used < 3000) && (v < 0 || slots[i].used < slots[v].used)) v = i;
        if (v < 0) break;
        drop_img(&slots[v]); drop_anim(&slots[v]); slots[v].state = S_FREE;
    }
    LWP_MutexUnlock(mtx);
}
