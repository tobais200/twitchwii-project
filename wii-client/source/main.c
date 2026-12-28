/*
 * TwitchWii - cliente NO OFICIAL (fan-made) de twitch.tv para la Wii (Homebrew Channel).
 * Interfaz al estilo twitch.tv: barra superior (logo, Inicio / Explorar, buscador),
 * "Canales recomendados" a la izquierda, "Canales en vivo que creemos que te gustaran"
 * con tarjetas (miniatura, EN VIVO rojo, espectadores, avatar, titulo, categoria,
 * etiquetas) y efecto hover violeta, Explorar por categorias (box art), pagina de canal
 * con videos recientes, y reproductor con chat de solo lectura a la derecha (o pantalla
 * completa). Datos: servidor companion en la LAN o directo a gql.twitch.tv.
 * Datos publicos con login opcional. No afiliado a Twitch ni a Nintendo.
 */
#define _GNU_SOURCE
#include "hwcompat.h"
#include <stdio.h>
#include <math.h>
#include <asndlib.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>
#include <gccore.h>
#include <ogc/wiilaunch.h>
#include <ogc/lwp_watchdog.h>
#include <wiiuse/wpad.h>
#include <fat.h>
#include <curl/curl.h>
#include "tv.h"
#include "wii_home.h"
#include "wii_fx.h"
#include "guard.h"
#include "dlog.h"
#include "wad_save.h"
#include "social.h"
#include "mem2.h"
#include "points.h"
static int chat_write_pressed,watch_social_pressed,pts_force;
static int pts_bx,pts_by,pts_bw,pts_bh;   /* v1.8: boton del cofre en la columna del chat (ultimo cuadro) */
static int pts_btn_hit(int x,int y){return pts_bw>0&&x>=pts_bx&&x<pts_bx+pts_bw&&y>=pts_by&&y<pts_by+pts_bh;}

/* ---------------------------------------------------------------- layout de la interfaz nueva (640/854x480) */
#define TOP_H    52
#define HINT_H   30
#define MX       (gfx_widescreen()?30:22)
#define MW       (SCR_W - 2*MX)
#define CONTENT_B (SCR_H - HINT_H)
#define HDR_Y    (TOP_H + 10)
#define CHIP_Y   (TOP_H + 38)            /* solo AUTOTEST */
#define GRID_Y_BASE TOP_H
#define GRID_Y      (GRID_Y_BASE + grid_y_extra)
#define VIEW_Y      TOP_H
#define VIEW_H      (CONTENT_B - VIEW_Y)
#define COLS     (gfx_widescreen()?4:3)
#define CGAP_X   14
#define CGAP_Y   16
#define CW       ((MW-(COLS-1)*CGAP_X)/COLS)
#define TH       (CW*9/16)
#define CH       (TH + 50)
#define MORE_H   34
#define HERO_H   136
#define CAR_H    194   /* carrusel destacado del Inicio (v1.5) */
#define LIVE_HDR_H 54
#define CAT_HDR_H 124
/* explorar */
#define BW       96
#define BH       128
#define BCOLS    (gfx_widescreen()?7:5)
#define BGAP     ((MW-BCOLS*BW)/(BCOLS-1))
#define BCH      (BH + 44)
/* buscar: teclado acoplado a la izquierda */
#define KBD_W    (gfx_widescreen()?262:220)
#define KBD_X    MX
#define KBD_Y    (TOP_H + 4)
#define KBD_H    (CONTENT_B - KBD_Y - 6)

enum { SCR_HOME = 0, SCR_BROWSE, SCR_SEARCH, SCR_CHAN, SCR_WATCH, SCR_CLIPS, SCR_FOLLOW };
static int screen = SCR_HOME, prev_screen = SCR_HOME;
static int live_tab = 0;   /* v1.6: pestana "En vivo" (grilla de los directos mas vistos, la de antes de las tiras); es una vista de SCR_HOME sin cur_game */
static int fat_ok = 0, nand_ok = 0, quit = 0;

static klist_t live;                 /* feed en vivo (o de una categoria) */
static char live_after[200] = "";
static int live_more = 0, live_loaded = 0;
static char live_err[220] = "";
static int *flt = NULL, nflt = 0, nhidden = 0;
static char cats[8][48]; static int ncats = 0, cat_sel = 0;
static int sel = 0;                  /* indice en flt (o "mostrar mas" = nflt) */
static int scroll = 0, scroll_t = 0;
static char cur_game[48] = "", cur_game_name[48] = "", cur_game_box[768] = "";
static int cur_game_viewers = 0;
static klist_t side;                 /* recomendados (barra lateral): siempre el feed general */

static tcatlist_t bcats;             /* explorar (paginado, heap) */
static int bsel = 0, bscroll = 0, bscroll_t = 0, bloaded = 0, bcats_more = 0, bcats_loading = 0;
static char berr[220] = "";
static char cat_search_q[64] = "";
#define NCAND 24     /* categorias candidatas (las mas vistas): fila de portadas + tiras */
static tcat_t home_cats[NCAND];
static int nhome_cats = 0;
static int grid_y_extra = 0;
static tcatlist_t search_cats;

static klist_t results;              /* busqueda */
static char search_q[48] = "";
static int rsel = 0, rscroll = 0;
static char search_err[220] = "";

static kstream_t chan;               /* canal abierto */
static tvod_t vods[8]; static int nvods = 0;
static char chan_err[220] = "";
static int chan_focus = 0;           /* 0 ver, 1 chat, 2 modo, 3 volver, 4.. videos */

static kstream_t pinfo;              /* canal que se esta viendo */
static tvod_t pvod; static int watching_vod = 0;
/* clips (v1.2) */
static tcliplist_t clips; static int clip_period = 2, clip_sel = 0, clips_loaded = 0, watching_clip = 0;
static int poll_sel = 0;
static char clips_for[48] = "", clips_err[220] = "";
#define CF_CLIPS 10                  /* foco del boton Clips en la pagina de canal */
static int playing = 0;
/* Presentation state is independent of the chat connection/config. */
static int watch_details = 0, watch_chat_started = 0;
static u64 layout_grace = 0;
static u64 osd_t = 0;
static const tv_pic_t *curpic = NULL;
static long k_time_off = 0;          /* reloj UTC del servidor - reloj de la Wii */
static FILE *atlog = NULL;

static u64 t_start = 0;
static int at_block = 0;
#define LOG(...) do { if (atlog) { fprintf(atlog, "[%6.1fs] ", t_start ? ticks_to_millisecs(gettime() - t_start) / 1000.0 : 0.0); fprintf(atlog, __VA_ARGS__); fputc('\n', atlog); fflush(atlog); } } while (0)
#define BUSY(x) do { at_block = 1; x; at_block = 0; in_flush(); } while (0)

/* ---------------------------------------------------------------- utilidades */
static void fmt_count(int n, char *o, int sz) {
    if (n >= 1000000) snprintf(o, sz, T("%d,%d M"), n / 1000000, (n / 100000) % 10);
    else if (n >= 10000) snprintf(o, sz, T("%d mil"), n / 1000);
    else if (n >= 1000) snprintf(o, sz, T("%d,%d mil"), n / 1000, (n / 100) % 10);
    else snprintf(o, sz, "%d", n);
}
static long days_from_civil(int y, int m, int d) {
    y -= m <= 2;
    long era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (long)doe - 719468;
}
static long secs_since(const char *start) {
    int Y, M, D, h, m, s;
    if (!k_server_ok || !start[0] || sscanf(start, "%d-%d-%d%*c%d:%d:%d", &Y, &M, &D, &h, &m, &s) != 6) return -1;
    long t0 = days_from_civil(Y, M, D) * 86400L + h * 3600 + m * 60 + s;
    return (long)sh_clock_now() + k_time_off - t0;
}
/* tiempo en vivo estilo Twitch: 2:15:03 */
static void fmt_uptime(const char *start, char *o, int sz) {
    long t = secs_since(start);
    o[0] = 0;
    if (t < 0 || t > 3600L * 96) return;
    snprintf(o, sz, "%ld:%02ld:%02ld", t / 3600, (t / 60) % 60, t % 60);
}
static void fmt_ago(const char *start, char *o, int sz) {
    long t = secs_since(start);
    o[0] = 0;
    if (t < 0) return;
    if (t < 3600) {
        long n = t / 60; if (n < 1) n = 1;
        if (n == 1) snprintf(o, sz, T("hace 1 minuto"));
        else snprintf(o, sz, T("hace %ld min"), n);
    } else if (t < 86400) {
        long n = t / 3600;
        if (n == 1) snprintf(o, sz, T("hace 1 hora"));
        else snprintf(o, sz, T("hace %ld h"), n);
    } else if (t < 86400L * 30) {
        long n = t / 86400;
        if (n == 1) snprintf(o, sz, T("hace 1 d\xc3\xad" "a"));
        else snprintf(o, sz, T("hace %ld d\xc3\xad" "as"), n);
    } else {
        long n = t / (86400L * 30); if (n < 1) n = 1;
        if (n == 1) snprintf(o, sz, T("hace 1 mes"));
        else snprintf(o, sz, T("hace %ld meses"), n);
    }
}
/* fecha de un clip: no depende del servidor companion; se omite si la Wii no tiene fecha real */
static void clip_ago(const char *start, char *o, int sz) {
    int Y, M, D, h, m, sec;
    o[0] = 0;
    if (!start[0] || sscanf(start, "%d-%d-%d%*c%d:%d:%d", &Y, &M, &D, &h, &m, &sec) != 6 || sh_clock_now() < 1700000000L) return;
    long t = (long)sh_clock_now() + k_time_off - (days_from_civil(Y, M, D) * 86400L + h * 3600 + m * 60 + sec);
    if (t < 0) return;
    if (t < 3600) {
        long n = t / 60; if (n < 1) n = 1;
        if (n == 1) snprintf(o, sz, T("hace 1 minuto"));
        else snprintf(o, sz, T("hace %ld min"), n);
    } else if (t < 86400) {
        long n = t / 3600;
        if (n == 1) snprintf(o, sz, T("hace 1 hora"));
        else snprintf(o, sz, T("hace %ld h"), n);
    } else if (t < 86400L * 30) {
        long n = t / 86400;
        if (n == 1) snprintf(o, sz, T("hace 1 d\xc3\xad" "a"));
        else snprintf(o, sz, T("hace %ld d\xc3\xad" "as"), n);
    } else {
        long n = t / (86400L * 30); if (n < 1) n = 1;
        if (n == 1) snprintf(o, sz, T("hace 1 mes"));
        else snprintf(o, sz, T("hace %ld meses"), n);
    }
}
static void fmt_dur(int s, char *o, int sz) {
    if (s >= 3600) snprintf(o, sz, "%d:%02d:%02d", s / 3600, (s / 60) % 60, s % 60);
    else snprintf(o, sz, "%d:%02d", s / 60, s % 60);
}

static void fp_sync(void);
static void view_sync(void);
static char vchip[48] = "";   /* r16: vista de la grilla de En vivo: "" = Todo (feed general) o el chip armado */
static int hidden_by_filter(const kstream_t *s) { return !k_show_mature && (s->mature || s->gambling); }

static void rebuild_filter(void) {
    int i, j;
    view_sync();   /* r16: cada chip tiene su propia lista (y su tope); Todo vuelve a la del feed general */
    int *replacement = malloc(sizeof(int) * (live.n + 1));
    int *previous = flt; flt = replacement; free(previous);
    nflt = 0; nhidden = 0;
    if (!flt || (live.n && !live.v)) {
        ncats = cat_sel = sel = 0;
        ui_toast(T("Sin memoria para filtrar la lista. Reintentá actualizar."));
        return;
    }
    if (!vchip[0]) ncats = 0;   /* en la vista de un chip los chips quedan los del feed general */
    if (!cur_game[0] && !vchip[0]) for (i = 0; i < live.n && ncats < 8; i++) {
        if (hidden_by_filter(&live.v[i]) || !live.v[i].cat[0]) continue;
        for (j = 0; j < ncats; j++) if (!strcmp(cats[j], live.v[i].cat)) break;
        if (j == ncats) snprintf(cats[ncats++], sizeof(cats[0]), "%s", live.v[i].cat);
    }
    if (cat_sel < 0 || cat_sel > ncats) cat_sel = 0;
    for (i = 0; i < live.n; i++) {
        if (hidden_by_filter(&live.v[i])) { nhidden++; continue; }
        if (cat_sel && !vchip[0] && strcmp(live.v[i].cat, cats[cat_sel - 1])) continue;
        flt[nflt++] = i;
    }
    if (sel < 0) sel = 0;
    if (sel > nflt) sel = nflt;
    fp_sync();
}

/* Language table is static; keep all three entry points in sync. */
static void next_language(void) {
    if (k_lang < 0 || k_lang >= k_nlangs) k_lang = 0;
    k_lang = (k_lang + 1) % k_nlangs;
    sel = scroll = scroll_t = rsel = rscroll = 0;
    cfg_save();
}
static const kstream_t *filtered_stream(int i) {
    if (!flt || !live.v || i < 0 || i >= nflt || flt[i] < 0 || flt[i] >= live.n) return NULL;
    return &live.v[flt[i]];
}

/* ---------------------------------------------------------------- red (a pedido) */
static const char *net_notice = NULL;   /* aviso fijo de "sin red": queda hasta que la red aparece; Actualizar lo oculta mientras reintenta */
static void net_notice_update(void) {
    if (!net_notice) return;
    if (sh_net_up()) { net_notice = NULL; ui_notice(NULL); dlog("red: lista, se quita el aviso fijo"); }
    else ui_notice(net_notice);
}
/* r7: con el aviso fijo de "sin red" activo, los errores de red al cargar listas no salen como toast
 * (el toast tapaba el aviso ~4 s; el error ya queda escrito en la pantalla) */
static void net_err_toast(const char *err) {
    if (net_notice && !sh_net_up()) { dlog("red: aviso fijo activo, sin toast: %s", err); return; }
    ui_toast(err);
}
/* carrusel destacado del Inicio (v1.5): los "featuredStreams" de la portada de twitch.tv. Si no hay
 * (servidor companion, error o vacio) se usan los primeros directos de la lista del Inicio. Hasta 6. */
#define CAR_MAX 6
static kstream_t car_items[CAR_MAX];
static int car_n = 0, car_sel = 0, car_from_feat = 0, car_stale = 0;
static void load_featured(void) {
    static klist_t fl;      /* chico: featuredStreams no trae etiquetas */
    char err[220] = "";
    int r = 0, i, j;
    klist_clear(&fl);
    if (!k_server[0]) { BUSY(r = tw_featured(&fl, CAR_MAX + 2, k_show_mature, err, sizeof(err))); }
    car_n = 0; car_sel = 0;
    for (i = 0; i < fl.n && car_n < CAR_MAX; i++) {
        if (hidden_by_filter(&fl.v[i])) continue;
        for (j = 0; j < car_n; j++) if (!strcmp(car_items[j].slug, fl.v[i].slug)) break;
        if (j < car_n) continue;
        car_items[car_n++] = fl.v[i];
    }
    car_from_feat = car_n > 0;
    car_stale = 0;
    klist_clear(&fl);
    for (i = 0; i < nflt && car_n < CAR_MAX; i++) {     /* completar / reemplazo con los directos del Inicio */
        const kstream_t *s = filtered_stream(i);
        if (!s) continue;
        for (j = 0; j < car_n; j++) if (!strcmp(car_items[j].slug, s->slug)) break;
        if (j < car_n) continue;
        car_items[car_n++] = *s;
    }
    LOG("featured: r=%d n=%d from_featured=%d err=%s", r, car_n, car_from_feat, err);
}

static void strips_reset(void);
/* tope de la grilla (En vivo / categoria): 5 paginas de 24. kstream_t pesa ~4,3 KB y la lista crece de a dobles
 * (32/64/128): con 120 queda en 128 lugares (~550 KB) y las miniaturas siguen en el LRU de 128 de thumbs.c */
#define LIVE_CAP 120
#define LIVE_SKIP_MAX 3    /* paginas seguidas con cursor pero sin canales nuevos (todas repetidas) que se saltean solas */
#define LH_N 256           /* tabla hash de slugs de live (direccionamiento abierto, > LIVE_CAP * 2) */
static short live_hash[LH_N];
static unsigned lh_key(const char *s) { unsigned h = 5381; while (*s) h = h * 33 + (unsigned char)*s++; return h & (LH_N - 1); }
static int lh_find(const char *slug) {
    unsigned h = lh_key(slug), k;
    for (k = 0; k < LH_N; k++, h = (h + 1) & (LH_N - 1)) {
        int i = live_hash[h];
        if (i < 0) return -1;
        if (i < live.n && !strcmp(live.v[i].slug, slug)) return i;
    }
    return -1;
}
static void lh_put(int i) {
    unsigned h = lh_key(live.v[i].slug), k;
    for (k = 0; k < LH_N; k++, h = (h + 1) & (LH_N - 1)) if (live_hash[h] < 0) { live_hash[h] = i; return; }
}
static void lh_build(void) { int i; memset(live_hash, 0xff, sizeof(live_hash)); for (i = 0; i < live.n; i++) lh_put(i); }
/* r15: con un chip de categoria activo en En vivo, "Mostrar mas" pide las paginas de ESA categoria (como la grilla de
 * una categoria, con su propio cursor); el cursor del feed general (live_after) queda para "Todo". Cambiar de chip o
 * volver a "Todo" reinicia este paginado; el tope, el hash de duplicados y el salto de paginas repetidas son los mismos. */
static char fp_cat[48] = "", fp_game[64] = "", fp_after[200] = "";
static int fp_more = 0;
static int chip_paging(void) { return !cur_game[0] && cat_sel > 0 && cat_sel <= ncats; }
static void fp_sync(void) {
    int i;
    if (!chip_paging()) { if (fp_cat[0]) dlog("mostrar mas: sin chip, paginado del feed general"); fp_cat[0] = fp_game[0] = fp_after[0] = 0; fp_more = 0; return; }
    if (!strcmp(fp_cat, cats[cat_sel - 1])) return;
    snprintf(fp_cat, sizeof(fp_cat), "%s", cats[cat_sel - 1]);
    fp_game[0] = fp_after[0] = 0;
    for (i = 0; i < live.n; i++) if (!strcmp(live.v[i].cat, fp_cat) && live.v[i].catslug[0]) { snprintf(fp_game, sizeof(fp_game), "%s", live.v[i].catslug); break; }
    fp_more = fp_game[0] != 0;
    dlog("mostrar mas: chip '%s' -> categoria '%s' (paginado propio)", fp_cat, fp_game);
}
static int grid_more(void) {   /* el boton "Mostrar mas" de la grilla */
    if (live.n >= LIVE_CAP) return 0;
    return chip_paging() ? fp_more : live_more;
}
/* r16: la lista de la grilla (live) vive en MEM2 con lugar fijo para LIVE_CAP (antes crecia en MEM1 hasta 128 x 3 KB,
 * con un realloc 64->128 que pedia 600 KB juntos). Al entrar a un chip, el feed general (lista + cursor live_after) se
 * guarda en otro bloque de MEM2 y la grilla se arma de cero con los canales de ese chip: su propio conteo y su propio
 * tope de 120. Cambiar a otro chip arma otra vista desde el feed guardado; "Todo" lo devuelve tal cual (mismo cursor,
 * sin repetidos). Solo hay una lista de 120 en uso + una copia en MEM2; las miniaturas siguen la grilla que se ve. */
static kstream_t *gen_v = NULL; static int gen_n = 0, live_fixed = 0;
static void live_init(void) {
    static int tried = 0;
    kstream_t *b, *g;
    if (tried) return;
    tried = 1;
    b = twitchwii_mem2_alloc(LIVE_CAP * sizeof(kstream_t), 32);
    g = b ? twitchwii_mem2_alloc(LIVE_CAP * sizeof(kstream_t), 32) : NULL;
    if (!b || !g) { dlog("grilla: sin MEM2 para la lista fija, queda en MEM1 y los chips filtran el feed general"); return; }   /* (b no se libera: MEM2 lo) */
    if (live.n > LIVE_CAP) live.n = LIVE_CAP;
    if (live.n) memcpy(b, live.v, live.n * sizeof(kstream_t));
    free(live.v);
    live.v = b; live.cap = LIVE_CAP; live_fixed = 1; gen_v = g;
    dlog("grilla: lista fija en MEM2 (%u KB x2)", (unsigned)(LIVE_CAP * sizeof(kstream_t) / 1024));
}
static void live_clear(void) { if (live_fixed) live.n = 0; else klist_clear(&live); vchip[0] = 0; gen_n = 0; }
static void view_sync(void) {
    const char *want = (gen_v && !cur_game[0] && cat_sel > 0 && cat_sel <= ncats) ? cats[cat_sel - 1] : "";
    int i;
    if (!strcmp(want, vchip)) return;
    if (!vchip[0]) { gen_n = live.n; memcpy(gen_v, live.v, gen_n * sizeof(kstream_t)); }   /* sale de Todo: se guarda el feed general */
    if (!want[0]) {
        memcpy(live.v, gen_v, gen_n * sizeof(kstream_t)); live.n = gen_n; vchip[0] = 0;
        dlog("vista: Todo (feed general restaurado: %d canales, cursor %s)", live.n, live_more ? "sigue" : "fin");
    } else {
        live.n = 0;
        for (i = 0; i < gen_n; i++) if (!strcmp(gen_v[i].cat, want)) live.v[live.n++] = gen_v[i];
        snprintf(vchip, sizeof(vchip), "%s", want);
        dlog("vista: chip '%s' (lista propia: %d canales, tope propio %d)", vchip, live.n, LIVE_CAP);
    }
    scroll = scroll_t = 0;
    thumbs_trim(0);   /* las miniaturas de la vista anterior que ya no se ven */
}
#ifdef HOME_DEMO
static int demo_dup_pages = -1;   /* solo pruebas: "prueba-repetidas.txt" = N -> las N paginas siguientes de "Mostrar mas" vuelven repetidas */
#endif
static void load_live(int reset) {
    if (net_notice) ui_notice(NULL);
    sh_net_retry();   /* Actualizar: reintenta la red aunque haya fallado hace poco */
    ui_backdrop_suspend(1);
    char err[220] = "";
    int more = 0;
    sui_busy("TwitchWii", reset ? (cur_game[0] ? T("Cargando directos de la categor\xc3\xad" "a...") : T("Cargando canales en vivo...")) : T("Cargando m\xc3\xa1s canales..."));
    live_init();
    if (reset) {
        thumbs_flush();
        /* busy_draw()/curl progress can re-enter draw_home(): never leave stale
           filter indices pointing into a cleared or partially rebuilt list. */
        free(flt); flt = NULL; nflt = nhidden = ncats = 0;
        live_more = 0; cat_sel = sel = 0; scroll = scroll_t = 0;
        live_clear(); live_after[0] = 0;
        if (!cur_game[0]) strips_reset();   /* Inicio: las tiras por categoria se vuelven a pedir (idioma / Actualizar) */
    } else thumbs_trim(3u << 20);   /* Mostrar mas: soltar las miniaturas de las filas que ya quedaron fuera de vista */
#ifdef HOME_DEMO
    if (demo_dup_pages < 0) { char b[8] = ""; demo_dup_pages = sh_cfg_read("prueba-repetidas.txt", b, sizeof b) ? atoi(b) : 0; }
#endif
    /* cada pagina llega a una lista aparte (la grilla no cambia mientras se dibuja la espera) y se agregan solo los
       canales nuevos (hash de slugs: la pagina siguiente puede repetir directos, el cursor va por espectadores) hasta LIVE_CAP.
       Una pagina con cursor pero toda repetida no corta la lista: se pide la siguiente, hasta LIVE_SKIP_MAX veces. */
    klist_t pg = { 0 };
    int r = 0, added = 0, capped = live.n >= LIVE_CAP, skips = 0, i;
    int chip = !reset && chip_paging() && fp_game[0];   /* chip activo: paginas de esa categoria */
    const char *pgame = chip ? fp_game : cur_game;
    char *pafter = chip ? fp_after : live_after; int pasz = chip ? (int)sizeof(fp_after) : (int)sizeof(live_after);
    lh_build();
    while (!capped) {
        int got = 0;
        klist_clear(&pg); more = 0;
        BUSY(r = tw_live(pgame, pafter, pasz, &pg, &more, err, sizeof(err)));
#ifdef HOME_DEMO
        if (!reset && r > 0 && demo_dup_pages > 0 && live.n) {
            demo_dup_pages--;
            for (i = 0; i < pg.n; i++) pg.v[i] = live.v[(live.n - 1 - i % live.n + live.n) % live.n];
            dlog("prueba: pagina forzada repetida (%d directos; quedan %d)", pg.n, demo_dup_pages);
        }
#endif
        for (i = 0; i < pg.n; i++) {
            kstream_t *s;
            if (live.n >= LIVE_CAP) break;
            if (lh_find(pg.v[i].slug) >= 0) continue;
            if (!(s = klist_add(&live))) break;
            *s = pg.v[i]; lh_put(live.n - 1); got++;
        }
        added += got;
        if (live.n >= LIVE_CAP) { capped = 1; break; }
        if (r <= 0 || !more || got > 0) break;
        if (skips >= LIVE_SKIP_MAX) break;
        skips++;
        dlog("mostrar mas: pagina sin canales nuevos (%d repetidos), se pide la siguiente (%d/%d)", pg.n, skips, LIVE_SKIP_MAX);
    }
    klist_clear(&pg);
    live_loaded = 1;
    if (chip) fp_more = r > 0 && more && added > 0 && !capped;
    else live_more = r > 0 && more && added > 0 && !capped;
    if (reset) snprintf(live_err, sizeof(live_err), "%s", r < 0 ? err : "");
    if (capped && !reset) { dlog("mostrar mas: tope de %d canales (nuevos=%d)", LIVE_CAP, added); ui_toast(T("Llegaste al m\xc3\xa1ximo de canales")); }
    else if (!reset && (r < 0 || added == 0) && (r >= 0 || sh_net_up())) { LOG("mostrar mas: r=%d nuevos=%d err=%s", r, added, err); dlog("mostrar mas: fin r=%d nuevos=%d saltos=%d", r, added, skips); ui_toast(T("No hay m\xc3\xa1s canales")); }   /* antes el boton desaparecia sin avisar */
    else if (r < 0) net_err_toast(err);
    if (!reset && added > 0 && !capped) dlog("mostrar mas: +%d canales (total %d, paginas repetidas salteadas %d)%s%s", added, live.n, skips, chip ? " chip " : "", chip ? fp_game : "");
    LOG("live[%s]: r=%d n=%d more=%d mock=%d err=%s", cur_game, r, live.n, live_more, k_last_mock, err);
    if (!cur_game[0] && r > 0 && reset) {      /* la barra lateral sigue el feed general */
        int i; klist_clear(&side);
        for (i = 0; i < live.n && i < 14; i++) { kstream_t *s = klist_add(&side); if (s) *s = live.v[i]; }
    }
    rebuild_filter();
    if (reset && !cur_game[0] && !live_tab) load_featured();   /* carrusel destacado (misma pantalla de carga) */
    else if (reset && !cur_game[0]) car_stale = 1;   /* En vivo: el carrusel no se ve; se rehace al volver al Inicio */
    sui_busy_end();
    ui_backdrop_suspend(0);
    net_notice_update();
}

static void load_home_cats(void) {
    char err[220] = "";
    int r, i;
    if (bcats.n > 0) {
        nhome_cats = bcats.n < NCAND ? bcats.n : NCAND;
        for (i = 0; i < nhome_cats; i++) home_cats[i] = bcats.v[i];
        return;
    }
    r = tw_top_categories(home_cats, NCAND, err, sizeof(err));
    nhome_cats = r > 0 ? r : 0;
    LOG("home_cats: r=%d err=%s", r, err);
}

/* ---------------------------------------------------------------- Inicio: tiras de directos por categoria (v1.6)
 * Como el Inicio de KickWii: debajo del carrusel y de las portadas, hasta NSTRIP tiras horizontales, cada una de una categoria
 * distinta (las mas vistas de Twitch, en ese orden; se saltean las +18/apuestas si el filtro esta activo) con el nombre de la
 * categoria de titulo y los STRIP_N (10) directos mas vistos, ordenados por espectadores. Cada tira se pide sola (directo a gql.twitch.tv,
 * 20 directos) recien cuando su lugar entra en pantalla; con 6 a 9 directos en el idioma elegido la tira muestra los que hay;
 * una categoria con menos de STRIP_MIN (6) se saltea y la tira toma la siguiente categoria. Las miniaturas se piden al dibujar cada tarjeta visible (cache LRU de
 * thumbs.c) y se sueltan las de las filas que quedan fuera de vista. */
#define NSTRIP 10
#define STRIP_N 10      /* hasta 10 directos por tira */
#define STRIP_MIN 6     /* menos de 6 en el idioma elegido: la tira toma la categoria siguiente */
#define STRIP_ASK 20    /* se piden 20 para llenar 10 despues del filtro +18/apuestas */
#define HS_ROW0 10      /* hrow >= HS_ROW0: tira (hrow - HS_ROW0) */
static int hrow = 0;   /* foco del Inicio: 0 lista, 1 portadas, 2 carrusel, HS_ROW0 + k tira k */
static klist_t hstrip[NSTRIP];
static int hstrip_state[NSTRIP];   /* 0 sin pedir, 1 lista, -1 error de red, 2 sin tira (no quedan categorias) */
static int hstrip_cat[NSTRIP];     /* indice en home_cats (tambien la categoria a reintentar tras un error) */
static int hstrip_sel[NSTRIP], hs_sc[NSTRIP], hs_sc_t[NSTRIP];
static u64 hstrip_retry[NSTRIP];   /* error: no reintentar sola antes de esto */
static int strip_next_cand = 0, strip_want = -1;
static int strip_epoch = 0, strip_job_k = -1, strip_job_cand = -1, strip_job_pin = 0;
static int home_anim = 0;          /* algo del Inicio se desliza o cambio: redibujar */
static int strips_mode(void) { return screen == SCR_HOME && !cur_game[0] && !live_tab; }
static void strips_reset(void) {
    int k;
    for (k = 0; k < NSTRIP; k++) { klist_clear(&hstrip[k]); hstrip_state[k] = 0; hstrip_cat[k] = -1; hstrip_sel[k] = hs_sc[k] = hs_sc_t[k] = 0; hstrip_retry[k] = 0; }
    strip_next_cand = 0; strip_want = -1;
    strip_epoch++; strip_job_k = -1;   /* un pedido en curso se descarta al llegar */
    /* el Inicio vuelve arriba (Actualizar / Idioma): el foco tambien */
    hrow = live_tab ? 0 : (car_n ? 2 : (nhome_cats ? 1 : 0));
    scroll_t = 0;
}
static int home_nstrips(void) {
    int k;
    if (!nhome_cats) return 0;
    for (k = 0; k < NSTRIP; k++) if (hstrip_state[k] == 2) return k;
    return NSTRIP;
}
static int strip_cand_ok(const tcat_t *c) {
    if (!c->slug[0] && !c->id[0]) return 0;
    if (c->gambling && !k_show_mature) return 0;
    return 1;
}
/* la tira k no tiene categoria (no quedan): se sacan y las de abajo suben un lugar; al final queda una "sin tira" */
static void strip_drop(int k) {
    int j;
    if (k < 0 || k >= NSTRIP) return;
    klist_clear(&hstrip[k]);
    for (j = k; j < NSTRIP - 1; j++) {
        hstrip[j] = hstrip[j + 1]; hstrip_state[j] = hstrip_state[j + 1]; hstrip_cat[j] = hstrip_cat[j + 1];
        hstrip_sel[j] = hstrip_sel[j + 1]; hs_sc[j] = hs_sc[j + 1]; hs_sc_t[j] = hs_sc_t[j + 1]; hstrip_retry[j] = hstrip_retry[j + 1];
    }
    memset(&hstrip[NSTRIP - 1], 0, sizeof(hstrip[0]));   /* su lista ya es de la fila de arriba */
    hstrip_state[NSTRIP - 1] = 2; hstrip_cat[NSTRIP - 1] = -1; hstrip_sel[NSTRIP - 1] = hs_sc[NSTRIP - 1] = hs_sc_t[NSTRIP - 1] = 0;
    if (hrow > HS_ROW0 + k) hrow--;
}
/* reintentar una tira que fallo (A sobre ella, o sola al volver a la vista despues de 10 s) */
static void strip_retry(int k) {
    if (k < 0 || k >= NSTRIP || hstrip_state[k] != -1) return;
    hstrip_state[k] = 0;
    home_anim = 1;
}
/* cada vuelta del bucle (sin esperar): recoge el pedido terminado y lanza el siguiente.
 * Cada tira prueba categorias candidatas en orden hasta una con al menos STRIP_MIN directos en el idioma elegido. */
#ifdef HOME_DEMO
#define SLOG(...) dlog(__VA_ARGS__)   /* capturas de prueba: al log.txt de la SD */
#else
#define SLOG(...) LOG(__VA_ARGS__)
#endif
static void strips_tick(void) {
    int tag, res;
    const klist_t *L; const char *err;
    if (sl_result(&tag, &L, &res, &err)) {
        int k = strip_job_k, cand = strip_job_cand;
        if (tag == strip_epoch && k >= 0 && k < NSTRIP && hstrip_state[k] == 0 && cand >= 0 && cand < nhome_cats) {
            const tcat_t *c = &home_cats[cand];
            if (res < 0) {
                hstrip_cat[k] = cand; hstrip_state[k] = -1; hstrip_retry[k] = gettime() + secs_to_ticks(10);
                if (!strip_job_pin) strip_next_cand = cand + 1;
                SLOG("tira %d %s: error %s", k, c->name, err);
            } else {
                static kstream_t tmp[STRIP_ASK];
                int i, j, o = 0;
                for (i = 0; i < L->n && o < STRIP_ASK; i++) if (!hidden_by_filter(&L->v[i]) && L->v[i].slug[0]) tmp[o++] = L->v[i];   /* sin los ocultos por el filtro */
                for (i = 1; i < o; i++) for (j = i; j > 0 && tmp[j].viewers > tmp[j - 1].viewers; j--) { kstream_t t = tmp[j]; tmp[j] = tmp[j - 1]; tmp[j - 1] = t; }   /* mas vistos primero */
                SLOG("tira %d %s (cand %d): %d directos (idioma %s)", k, c->name, cand, o, k_langs[k_lang]);
                if (!strip_job_pin) strip_next_cand = cand + 1;
                if (o >= STRIP_MIN) {
                    int keep = o < STRIP_N ? o : STRIP_N;
                    klist_clear(&hstrip[k]);
                    for (i = 0; i < keep; i++) { kstream_t *d = klist_add(&hstrip[k]); if (!d) break; *d = tmp[i]; }
                    hstrip_cat[k] = cand; hstrip_state[k] = 1; hstrip_sel[k] = hs_sc[k] = hs_sc_t[k] = 0;
                } else if (strip_job_pin) { hstrip_cat[k] = -1; }   /* el reintento trajo menos de STRIP_MIN: la tira toma la siguiente categoria sin usar (o desaparece) */
                /* si no: pocos directos en este idioma, la tira sigue en 0 y toma la categoria siguiente */
            }
            home_anim = 1;
        }
        sl_release();
        strip_job_k = -1;
    }
    if (!sl_busy() && strip_want >= 0 && strips_mode()) {
        int k = strip_want, cand, pin = 0;
        char game[64];
        if (k < home_nstrips() && hstrip_state[k] == 0) {
            if (hstrip_cat[k] >= 0) { cand = hstrip_cat[k]; pin = 1; }   /* reintento tras un error: la misma categoria */
            else {
                while (strip_next_cand < nhome_cats && !strip_cand_ok(&home_cats[strip_next_cand])) strip_next_cand++;
                cand = strip_next_cand;
            }
            if (cand >= nhome_cats) { strip_drop(k); home_anim = 1; SLOG("tira %d: no quedan categorias (%d candidatas)", k, nhome_cats); }
            else {
                const tcat_t *c = &home_cats[cand];
                if (c->slug[0]) snprintf(game, sizeof(game), "%s", c->slug); else snprintf(game, sizeof(game), "id:%s", c->id);
                if (sl_start(game, STRIP_ASK, strip_epoch) > 0) { strip_job_k = k; strip_job_cand = cand; strip_job_pin = pin; }
            }
        }
    }
    strip_want = -1;   /* el dibujo lo vuelve a pedir si sigue haciendo falta */
}

static void load_browse(void) {
    char err[220] = "";
    int more = 0, r;
    sui_busy(T("Explorar"), T("Cargando categor\xc3\xad" "as..."));
    cat_search_q[0] = 0;
    tw_categories_reset();
    tcatlist_clear(&bcats);
    bcats_more = 0;
    BUSY(r = tw_categories_page(&bcats, &more, err, sizeof(err)));
    sui_busy_end();
    bloaded = 1; bsel = 0; bscroll = bscroll_t = 0;
    bcats_more = r > 0 && more;
    snprintf(berr, sizeof(berr), "%s", r < 0 ? err : "");
    if (r < 0) net_err_toast(err);
    if (bcats.n && !nhome_cats) load_home_cats();
    LOG("categories: r=%d n=%d more=%d err=%s", r, bcats.n, bcats_more, err);
}

static void load_browse_more(void) {
    char err[220] = "";
    int more = 0, r;
    if (!bcats_more || bcats_loading || cat_search_q[0]) return;
    bcats_loading = 1;
    sui_busy(T("Explorar"), T("Cargando m\xc3\xa1s categor\xc3\xad" "as..."));
    BUSY(r = tw_categories_page(&bcats, &more, err, sizeof(err)));
    sui_busy_end();
    bcats_more = r > 0 && more;
    if (r < 0) { snprintf(berr, sizeof(berr), "%s", err); net_err_toast(err); }
    bcats_loading = 0;
    LOG("categories more: r=%d n=%d more=%d err=%s", r, bcats.n, bcats_more, err);
}

static void do_cat_search(void) {
    char q[64], err[220] = "";
    int r;
    snprintf(q, sizeof(q), "%s", cat_search_q);
    if (!sui_text_input(T("Buscar categor\xc3\xad" "a"), T("Nombre del juego o categor\xc3\xad" "a. +: buscar"), q, sizeof(q) - 1)) return;
    { char *s = q; int n; while (*s == ' ') s++; n = strlen(s); while (n && s[n - 1] == ' ') s[--n] = 0; if (!*s) return;
      snprintf(cat_search_q, sizeof(cat_search_q), "%s", s); }
    sui_busy(T("Explorar"), T("Buscando categor\xc3\xad" "as..."));
    tw_categories_reset();
    tcatlist_clear(&bcats);
    BUSY(r = tw_search_categories(cat_search_q, &bcats, err, sizeof(err)));
    sui_busy_end();
    bloaded = 1; bsel = 0; bscroll = bscroll_t = 0; bcats_more = 0;
    snprintf(berr, sizeof(berr), "%s", r < 0 ? err : "");
    if (r < 0) net_err_toast(err);
    screen = SCR_BROWSE;
    LOG("cat_search '%s': r=%d n=%d err=%s", cat_search_q, r, bcats.n, err);
}

static void open_category(const tcat_t *c) {
    live_tab = 0;
    if (hrow >= HS_ROW0) hrow = 0;   /* grilla de la categoria: foco en la primera tarjeta */
    if (c->slug[0]) snprintf(cur_game, sizeof(cur_game), "%s", c->slug);
    else if (c->id[0]) snprintf(cur_game, sizeof(cur_game), "id:%s", c->id);
    else return;
    snprintf(cur_game_name, sizeof(cur_game_name), "%s", c->name);
    snprintf(cur_game_box, sizeof(cur_game_box), "%s", c->boxart);
    cur_game_viewers = c->viewers;
    screen = SCR_HOME;
    load_live(1);
}

static int live_cat_stale = 0;   /* la lista en vivo sigue siendo la de una categoria cerrada con B */
static void go_home(void) {
    int was = cur_game[0] != 0 || live_cat_stale;
    cur_game[0] = 0; live_cat_stale = 0;
    screen = SCR_HOME;
    if (live_tab) { live_tab = 0; scroll = scroll_t = 0; hrow = 0; if (vchip[0]) { cat_sel = sel = 0; rebuild_filter(); } thumbs_trim(0); }   /* de "En vivo" a Inicio: arriba, el foco lo acomoda el Inicio */
    if (was || !live_loaded) load_live(1);
    else if (car_stale) {   /* Idioma / Actualizar en En vivo: el carrusel se pide recien ahora */
        ui_backdrop_suspend(1);
        sui_busy("TwitchWii", T("Cargando canales en vivo..."));
        load_featured();
        sui_busy_end();
        ui_backdrop_suspend(0);
    }
}

static void check_server(void) {
    char err[200] = "";
    if (!k_server[0]) { k_server_ok = 0; return; }
    sui_busy("TwitchWii", T("Conectando con el servidor companion..."));
    int ok; BUSY(ok = tw_health(err, sizeof(err)));
    sui_busy_end();
    if (ok) {
        sh_resp_t r; char url[200];
        snprintf(url, sizeof(url), "%s/wii/health", k_server);
        if (sh_request("GET", url, NULL, NULL, NULL, &r) == 0 && r.data) {
            const char *v = jget(jws(r.data), "time");
            if (v) k_time_off = (long)jnum(v) - (long)sh_clock_now();
        }
        sh_resp_free(&r);
    } else ui_toast(err);
    LOG("health: ok=%d err=%s", ok, err);
}

static void open_channel(const kstream_t *from, const char *slug) {
    char err[220] = "";
    if (from) chan = *from; else { memset(&chan, 0, sizeof(chan)); snprintf(chan.slug, sizeof(chan.slug), "%s", slug); }
    sui_busy("TwitchWii", T("Abriendo canal..."));
    int r; BUSY(r = tw_channel(slug, &chan, vods, 8, &nvods, err, sizeof(err)));
    sui_busy_end();
    snprintf(chan_err, sizeof(chan_err), "%s", r < 0 ? err : "");
    if (r < 0 && !from) { net_err_toast(err); return; }
    if (r < 0) nvods = 0;
    LOG("channel %s: r=%d live=%d viewers=%d cat=%s vods=%d err=%s", slug, r, chan.live, chan.viewers, chan.cat, nvods, err);
    chan_focus = chan.live > 0 ? 0 : (nvods ? 6 : 5);
    prev_screen = screen == SCR_CHAN ? prev_screen : screen;
    screen = SCR_CHAN;
}

static void warm_watch_images(void) {
    const char *paths[8];int n=0,i,ready;
    paths[n++]=chan.avatar;paths[n++]=chan.thumb;paths[n++]=chan.banner;
    for(i=0;i<nvods&&i<4;i++)paths[n++]=vods[i].thumb;
    ui_set_backdrop(NULL);sui_busy("TwitchWii",T("Preparando imagenes del directo..."));
    thumbs_pause(0);at_block=1;u64 start=gettime();
    do {
        thumbs_frame();ready=0;
        for(i=0;i<n;i++)if(!paths[i][0]||thumb_get(paths[i]))ready++;
        ui_busy_tick();if(ready==n)break;usleep(50000);
    } while(ticks_to_millisecs(gettime()-start)<8000);
    LOG("image prefetch: %d/%d ready",ready,n);at_block=0;
    sui_busy_end();thumbs_pause(1);
}
static void start_watch(void) {
    warm_watch_images();
    intro_music_stop();
    static char url[4096];
    char refresh[300], err[220] = "";
    int max_h = 360;
    if (!tw_play_url(&chan, url, sizeof(url), refresh, sizeof(refresh), &max_h, err, sizeof(err))) { thumbs_pause(0); ui_toast(err); LOG("play: %s", err); return; }
    pinfo = chan; watching_vod = 0; watching_clip = 0;
    recent_add(pinfo.slug, pinfo.name);
    tp_set_vod(0);
    tp_set_limits(max_h, refresh);
    tp_play(url, VM_AUTO);
    if(auth_due())auth_ensure();
    watch_details = k_chat_on; watch_chat_started = watch_details;
    if (watch_chat_started) { chat_start(pinfo.slug); poll_start(pinfo.slug); }
    points_set_channel(pinfo.slug);   /* v1.8: saldo de puntos y cofre (hilo propio, primer pedido a los ~4 s) */
    playing = 1;
    screen = SCR_WATCH;
    osd_t = gettime();
    LOG("play: channel=%s direct=%d",pinfo.slug,!k_server[0]);
}

static void start_vod(int i) {
    intro_music_stop();
    static char url[8192];
    char err[220] = "";
    if (i < 0 || i >= nvods) return;
    warm_watch_images();
    if (!tw_vod_url(&vods[i], url, sizeof(url), err, sizeof(err))) { thumbs_pause(0);ui_toast(err);LOG("vod rejected: %s",err);return; }
    pinfo = chan; pvod = vods[i]; watching_vod = 1; watching_clip = 0;
    recent_add(pinfo.slug, pinfo.name);
    snprintf(pinfo.title, sizeof(pinfo.title), "%s", pvod.title);
    tp_set_vod(1);
    tp_set_limits(360, "");
    tp_play(url, VM_AUTO);
    chat_stop(); points_stop();
    watch_details = k_chat_on; watch_chat_started = watch_details;   /* v1.6: repeticion del chat del VOD */
    if (watch_chat_started) chat_replay_start(pvod.id);
    playing = 1;
    screen = SCR_WATCH;
    osd_t = gettime();
    LOG("play vod %s direct=%d",pvod.id,!k_server[0]);
}

static void stop_watch(void) { points_stop(); poll_stop(); chat_stop(); tp_stop(); playing = 0; thumbs_pause(0); }

static const char *clip_period_name(int p) { return p == 0 ? T("24 horas") : p == 1 ? T("7 d\xc3\xad" "as") : p == 2 ? T("30 d\xc3\xad" "as") : T("Todo el tiempo"); }
static void load_clips(int force) {
    char err[220] = "";
    int r;
    if (!force && clips_loaded && !strcmp(clips_for, chan.slug)) { screen = SCR_CLIPS; return; }
    sui_busy("TwitchWii", T("Cargando clips..."));
    BUSY(r = tw_clips(chan.slug, clip_period, &clips, err, sizeof(err)));
    sui_busy_end();
    snprintf(clips_err, sizeof(clips_err), "%s", r < 0 ? err : "");
    snprintf(clips_for, sizeof(clips_for), "%s", chan.slug);
    clips_loaded = 1; clip_sel = 0;
    LOG("clips %s period=%d: r=%d err=%s", chan.slug, clip_period, r, err);
    screen = SCR_CLIPS;
}
static void start_clip(int i) {
    static char url[4096];
    char err[220] = "";
    if (i < 0 || i >= clips.n) return;
    intro_music_stop();
    sui_busy("TwitchWii", T("Abriendo clip..."));
    int ok; BUSY(ok = tw_clip_url(&clips.v[i], url, sizeof(url), err, sizeof(err)));
    sui_busy_end();
    if (!ok) { ui_toast(err); LOG("clip rejected: %s", err); return; }
    const tclip_t *c = &clips.v[i];
    pinfo = chan; memset(&pvod, 0, sizeof(pvod));
    recent_add(pinfo.slug, pinfo.name);
    snprintf(pvod.title, sizeof(pvod.title), "%s", c->title);
    snprintf(pvod.cat, sizeof(pvod.cat), "%s", c->cat);
    pvod.length = c->duration; pvod.views = c->views;
    snprintf(pinfo.title, sizeof(pinfo.title), "%s", c->title);
    watching_vod = 1; watching_clip = 1;
    poll_stop(); chat_stop();
    tp_set_vod(2);
    tp_set_limits(360, "");
    thumbs_pause(1);
    tp_play(url, VM_AUTO);
    watch_details = 0; watch_chat_started = 0;
    playing = 1;
    screen = SCR_WATCH;
    osd_t = gettime();
    LOG("play clip %s", c->slug);
}

static int valid_login(const char *s) {
    int i;
    if (!s[0] || strlen(s) > 25) return 0;
    for (i = 0; s[i]; i++) if (!isalnum((unsigned char)s[i]) && s[i] != '_') return 0;
    return 1;
}

static void draw_search(void);
static void run_search_q(void);
static void do_search(void) {
    char q[48];
    int from = screen;
    snprintf(q, sizeof(q), "%s", search_q);
    /* interfaz nueva: el teclado queda acoplado a la izquierda de la pantalla Buscar (mismos botones) */
    screen = SCR_SEARCH; ui_set_backdrop(draw_search);
    if (!sui_text_input_dock(T("Canal o categor\xc3\xad" "a"), q, sizeof(q) - 1, KBD_X, KBD_Y, KBD_W, KBD_H)) {
        /* interfaz nueva: se salio del teclado hacia el contenido (sin buscar): queda en Buscar */
        int ex = sui_kb_dock_exit; sui_kb_dock_exit = 0;
        if (ex) { screen = SCR_SEARCH; if (ex == 2) rsel = 0; else in_inject_btn(WPAD_BUTTON_A); return; }
        screen = from; return;
    }
    char *p = q; while (*p == ' ') p++;
    int n = strlen(p); while (n && p[n - 1] == ' ') p[--n] = 0;
    if (!*p) return;
    snprintf(search_q, sizeof(search_q), "%s", p);
    run_search_q();
}
static void run_search_q(void) {
    klist_clear(&results); tcatlist_clear(&search_cats); rsel = 0; rscroll = 0;
    char err[220] = "", cerr[220] = "";
    sui_busy(T("Buscar"), T("Buscando canales y categor\xc3\xad" "as..."));
    int r, rc; BUSY(r = tw_search(search_q, &results, err, sizeof(err)));
    BUSY(rc = tw_search_categories(search_q, &search_cats, cerr, sizeof(cerr)));
    sui_busy_end();
    snprintf(search_err, sizeof(search_err), "%s", r < 0 ? err : "");
    if (rc < 0) rc = 0;
    LOG("search '%s': r=%d cats=%d err=%s", search_q, r, search_cats.n, err);
    screen = SCR_SEARCH;
}

/* ---------------------------------------------------------------- dibujo: piezas */
static void text_bold(const Font *f, int x, int y, const char *s, u32 c) { gfx_text(f, x, y, s, c); gfx_text(f, x + 1, y, s, c); }

static int live_badge(int x, int y) {          /* T("EN VIVO") rojo (Twitch: LIVE) */
    int w = gfx_text_w(&font_small, T("EN VIVO")) + 12;
    gfx_rrect(x, y, w, 18, 4, C_LIVE, 255);
    text_bold(&font_small, x + 6, y + 1, T("EN VIVO"), 0xFFFFFF);
    return w;
}
static void offline_badge(int x, int y) {
    int w = gfx_text_w(&font_small, T("DESCONECTADO")) + 12;
    gfx_rrect(x, y, w, 18, 4, C_PANEL2, 255);
    text_bold(&font_small, x + 6, y + 1, T("DESCONECTADO"), C_DIM);
}
static void viewers_pill(int x, int y, int n, const char *suffix) {
    char v[24], t[48];
    fmt_count(n, v, sizeof(v));
    snprintf(t, sizeof(t), "%s%s", v, suffix);
    int w = gfx_text_w(&font_small, t) + 10;
    gfx_rrect(x, y, w, 18, 3, 0x000000, 170);
    gfx_text(&font_small, x + 5, y + 1, t, 0xFFFFFF);
}
static void partner_check(int cx, int cy, int r) {     /* insignia de verificado (violeta) */
    gfx_circle(cx, cy, r, C_ACCENT, 255);
    gfx_icon(IC_OK, cx, cy, r + r / 3, 0xFFFFFF);
}
static int tag_pill(int x, int y, const char *t, int maxw) {
    int w = gfx_text_w(&font_small, t) + 14;
    if (maxw && w > maxw) w = maxw;
    if (w < 24) return 0;
    gfx_rrect(x, y, w, 18, 9, C_TAG, 255);
    gfx_text_fit(&font_small, x + 7, y + 1, t, C_DIM, w - 12);
    return w;
}
static int chip(int x, int y, const char *t, int on, int maxw) {
    int w = gfx_text_w(&font_small, t) + 18;
    if (maxw && w > maxw) w = maxw;
    int hov = ui_hover(x, y, w, 22);
    gfx_rrect(x, y, w, 22, 11, on ? C_ACCENT : (hov ? 0x45454D : C_PANEL2), 255);
    gfx_text_fit(&font_small, x + 9, y + 3, t, on ? 0xFFFFFF : C_TEXT, w - 16);
    return w;
}

static void placeholder(const kstream_t *s, int x, int y, int w, int h, const Font *f) {
    gfx_vgrad(x, y, w, h, gfx_mix(s->color, C_BG, 60), gfx_mix(s->color, C_BG, 210));
    gfx_text_c(f, x + w / 2, y + h / 2 - f->line_h / 2 - 4, s->shortn, 0xFFFFFF);
    if (h > 60) {
        char t[80]; snprintf(t, sizeof(t), "twitch.tv/%s", s->slug);
        gfx_text_c(&font_small, x + w / 2, y + h / 2 + f->line_h / 2, t, gfx_mix(0xFFFFFF, s->color, 90));
    }
}

static void avatar(const kstream_t *s, const char *path, int x, int y, int d, int ring) {
    const kimg_t *im = thumb_get(path);
    if (ring) { gfx_circle(x + d / 2, y + d / 2, d / 2 + 3, C_LIVE, 255); gfx_circle(x + d / 2, y + d / 2, d / 2 + 1, C_BG, 255); }
    if (im) gfx_blit_scaled_round(im->px, im->w, im->h, x, y, d, d, d/2);
    else {
        gfx_circle(x + d / 2, y + d / 2, d / 2, s->color, 255);
        const Font *f = d >= 56 ? &font_title : (d >= 36 ? &font_bold : &font_small);
        gfx_text_c(f, x + d / 2, y + (d - f->line_h) / 2, s->shortn, 0xFFFFFF);
    }
}

/* efecto hover de Twitch: la miniatura sube a la derecha y deja ver un bloque violeta */
static void hover_slab(int x, int y, int w, int h, int o) {
    gfx_rect(x, y, w, h, C_ACCENT);
    gfx_tri(x, y, x + o, y - o, x + o, y, C_ACCENT);
    gfx_tri(x + w, y + h, x + w + o, y + h - o, x + w, y + h - o, C_ACCENT);
    gfx_rect(x + w, y - o, o, h, C_ACCENT);
    gfx_rect(x + o, y - o, w - o, o, C_ACCENT);
}

#include "home_ui.inc"

/* ---------------------------------------------------------------- pagina de canal */
static int c_act = 0, c_arg = 0;
#define PV_X 12
#define PV_Y (TOP_H + 10)
#define PV_W 384
#define PV_H 216
#define RX   (PV_X + PV_W + 12)
#define RW   (SCR_W - RX - 12)
#define VX   12
#define VY   (PV_Y + PV_H + 96)
#define VTW  140
#define VTH  79
static void draw_channel(void) {
    const kstream_t *s = &chan;
    char v[24], line[200];
    int k;
    gfx_clear(C_BG);
    const kimg_t *th = thumb_get(s->thumb);
    if (th) gfx_blit_scaled(th->px, th->w, th->h, PV_X, PV_Y, PV_W, PV_H);
    else placeholder(s, PV_X, PV_Y, PV_W, PV_H, &font_big);
    if (s->live > 0) {
        int hov = ui_hover(PV_X, PV_Y, PV_W, PV_H);
        gfx_rect_a(PV_X, PV_Y, PV_W, PV_H, 0x000000, hov ? 30 : 80);
        gfx_circle(PV_X + PV_W / 2, PV_Y + PV_H / 2, 32, hov ? C_ACCENT_HI : C_ACCENT, 255);
        gfx_icon(IC_PLAY, PV_X + PV_W / 2 + 3, PV_Y + PV_H / 2, 26, 0xFFFFFF);
        live_badge(PV_X + 10, PV_Y + 10);
        viewers_pill(PV_X + 10, PV_Y + PV_H - 28, s->viewers, T(" espectadores"));
        if (ui_click(PV_X, PV_Y, PV_W, PV_H)) c_act = 1;
    } else {
        gfx_rect_a(PV_X, PV_Y, PV_W, PV_H, 0x000000, 150);
        offline_badge(PV_X + 10, PV_Y + 10);
        gfx_text_c(&font_bold, PV_X + PV_W / 2, PV_Y + PV_H / 2 - 9, chan_err[0] ? T("No se pudo cargar el canal") : T("Desconectado"), C_DIM);
    }
    /* columna derecha */
    int y = PV_Y;
    gfx_rrect(RX, y, RW, PV_H, 6, C_PANEL, 255);
    y += 10;
    if (s->live > 0) {
        char up[24]; fmt_uptime(s->start, up, sizeof(up));
        fmt_count(s->viewers, v, sizeof(v));
        gfx_circle(RX + 16, y + 8, 4, C_LIVE, 255);
        text_bold(&font_bold, RX + 26, y, v, C_LIVE);
        if (up[0]) gfx_text(&font_small, RX + RW - 12 - gfx_text_w(&font_small, up), y + 2, up, C_DIM);
    } else gfx_text(&font_small, RX + 12, y + 2, T("Desconectado"), C_DIM);
    y += 22;
    fmt_count(s->followers, v, sizeof(v));
    snprintf(line, sizeof(line), T("%s seguidores%s"), v, s->mock ? T(" [DEMO]") : "");
    gfx_text_fit(&font_small, RX + 12, y, line, C_DIM, RW - 20);
    y += 22;
    int bw=RW-20,bx=RX+10;y=PV_Y+50;
    if(s->live>0&&ui_button(bx,y,bw,22,T("Ver en vivo"),IC_PLAY,BS_ACCENT,chan_focus==0&&!in_ptr.valid))c_act=1;
    y+=26;if(ui_button(bx,y,bw,22,social_label(s->slug),IC_HEART,BS_ACCENT,chan_focus==1&&!in_ptr.valid))c_act=6;
    y+=26;if(ui_button(bx,y,bw,22,T("Suscribirse"),0,BS_NORMAL,chan_focus==2&&!in_ptr.valid))c_act=7;
    y+=26;snprintf(line,sizeof(line),T("Chat: %s"),k_chat_on?T("Si"):T("No"));if(ui_button(bx,y,bw,22,line,0,BS_NORMAL,chan_focus==3&&!in_ptr.valid))c_act=2;
    y+=26;if(ui_button(bx,y,bw,22,k_server[0]?pm_name(k_play_mode):T("Directo"),0,BS_NORMAL,chan_focus==4&&!in_ptr.valid))c_act=3;
    y+=26;if(ui_button(bx,y,bw,22,T("Volver"),IC_BACK,BS_NORMAL,chan_focus==5&&!in_ptr.valid))c_act=4;
    /* Published profile banner, also in direct mode; absent banners remain a plain UI background. */
    const kimg_t *bn=thumb_get(s->banner);
    if(bn) {gfx_blit_scaled(bn->px,bn->w,bn->h,0,PV_Y+PV_H+4,SCR_W,76);gfx_rect_a(0,PV_Y+PV_H+4,SCR_W,76,0,155);}
    /* cabecera del canal debajo del reproductor (como en twitch.tv) */
    int hy = PV_Y + PV_H + 12;
    avatar(s, s->avatar, PV_X + 4, hy + 2, 52, s->live > 0);
    if (s->live > 0) live_badge(PV_X + 4 + 26 - (gfx_text_w(&font_small, T("EN VIVO")) + 12) / 2, hy + 41);
    int nx = PV_X + 70;
    text_bold(&font_title, nx, hy - 2, s->name, C_TEXT);
    int nw = gfx_text_w(&font_title, s->name) + 1;
    if (s->verified) partner_check(nx + nw + 12, hy + 12, 8);
    gfx_text_fit(&font_bold, nx, hy + 26, s->live > 0 ? (s->title[0] ? s->title : T("(sin t\xc3\xadtulo)")) : (s->bio[0] ? s->bio : (chan_err[0] ? chan_err : T("El canal no est\xc3\xa1 en vivo."))), C_TEXT, SCR_W - nx - 16);
    int cx = nx;
    if (s->cat[0]) { int cw = gfx_text_w(&font_small, s->cat); if (cw > 200) cw = 200; gfx_text_fit(&font_small, cx, hy + 48, s->cat, C_LINK, 200); cx += cw + 10; }
    for (k = 0; k < s->ntags && cx < SCR_W - 60; k++) { int w = tag_pill(cx, hy + 47, s->tags[k], SCR_W - 16 - cx); if (!w) break; cx += w + 4; }
    if (s->mature && cx < SCR_W - 50) tag_pill(cx, hy + 47, "+18", 0);
    /* videos recientes */
    text_bold(&font_bold, VX, VY - 22, T("Videos recientes"), C_TEXT);
    { int cw = gfx_text_w(&font_small, T("Clips")) + 44; if (cw < 96) cw = 96;
      if (ui_button(SCR_W - 12 - cw, VY - 26, cw, 22, T("Clips"), IC_PLAY, BS_NORMAL, chan_focus == CF_CLIPS && !in_ptr.valid)) c_act = 8; }
    if (!nvods) gfx_text(&font_small, VX + 150, VY - 21, T("(sin videos con miniatura disponible)"), C_FAINT);
    for (k = 0; k < nvods && k < 4; k++) {
        const tvod_t *vd = &vods[k];
        int x = VX + k * (VTW + 16), yy = VY;
        int foc = (chan_focus == 6 + k && !in_ptr.valid), hov = ui_hover(x, yy - 6, VTW + 6, VTH + 26);
        int ox = x, oy = yy;
        if (foc || hov) { hover_slab(x, yy, VTW, VTH, 5); ox += 5; oy -= 5; }
        const kimg_t *im = thumb_get(vd->thumb);
        if (im) gfx_blit_scaled(im->px, im->w, im->h, ox, oy, VTW, VTH);
        else { gfx_vgrad(ox, oy, VTW, VTH, 0x3A2A5A, 0x18181B); gfx_icon(IC_PLAY, ox + VTW / 2, oy + VTH / 2, 18, C_DIM); }
        char d[24]; fmt_dur(vd->length, d, sizeof(d));
        int dw = gfx_text_w(&font_small, d) + 8;
        gfx_rrect(ox + 4, oy + 4, dw, 17, 3, 0x000000, 180); gfx_text(&font_small, ox + 8, oy + 5, d, 0xFFFFFF);
        char ag[32]; fmt_ago(vd->created, ag, sizeof(ag));
        if (ag[0]) { int aw = gfx_text_w(&font_small, ag) + 8; gfx_rrect(ox + 4, oy + VTH - 21, aw, 17, 3, 0x000000, 180); gfx_text(&font_small, ox + 8, oy + VTH - 20, ag, 0xFFFFFF); }
        gfx_text_fit(&font_small, x, yy + VTH + 3, vd->title, foc || hov ? C_LINK : C_TEXT, VTW + 4);
        if (ui_click(x, yy - 6, VTW + 6, VTH + 26)) { c_act = 5; c_arg = k; }
    }
    int tb = topbar();
    if (tb) c_act = 100 + tb;
    ui_draw_toast(SCR_H - 30);
}

/* ---------------------------------------------------------------- clips del canal (v1.2) */
static int cl_act = 0, cl_arg = 0;
static int clip_cols(void) { return gfx_widescreen() ? 4 : 3; }
static int clip_per_page(void) { return clip_cols() * 2; }
static void draw_clips(void) {
    char line[240], v[24], d[24], ag[32];
    int cols = clip_cols(), per = clip_per_page(), k;
    int gap = 12, cw = (SCR_W - 24 - (cols - 1) * gap) / cols, th = cw * 9 / 16, chh = th + 46;
    int y0 = TOP_H + 50, pg = clips.n ? clip_sel / per : 0, np = clips.n ? (clips.n + per - 1) / per : 1;
    gfx_clear(C_BG);
    snprintf(line, sizeof(line), T("Clips de %s"), chan.name[0] ? chan.name : chan.slug);
    char pl[96]; snprintf(pl, sizeof(pl), T("Per\xc3\xado" "do: %s"), clip_period_name(clip_period));
    int bw = gfx_text_w(&font_bold, T("Volver")) + 46, pw = gfx_text_w(&font_bold, pl) + 24;
    text_bold(&font_title, 12, TOP_H + 8, line, C_TEXT);
    if (ui_button(SCR_W - 12 - bw, TOP_H + 10, bw, 26, T("Volver"), IC_BACK, BS_NORMAL, 0)) cl_act = 5;
    if (ui_button(SCR_W - 20 - bw - pw, TOP_H + 10, pw, 26, pl, 0, BS_NORMAL, 0)) cl_act = 2;
    if (!clips.n) {
        gfx_text_c(&font_bold, SCR_W / 2, y0 + 110, clips_err[0] ? clips_err : T("Este canal no tiene clips en este per\xc3\xado" "do."), C_DIM);
        gfx_text_c(&font_small, SCR_W / 2, y0 + 136, T("2: cambiar per\xc3\xado" "do   B: volver"), C_FAINT);
    }
    for (k = pg * per; k < clips.n && k < (pg + 1) * per; k++) {
        const tclip_t *c = &clips.v[k];
        int i = k - pg * per, x = 12 + (i % cols) * (cw + gap), y = y0 + (i / cols) * (chh + 10);
        int foc = k == clip_sel && !in_ptr.valid, hov = ui_hover(x, y - 6, cw + 6, chh);
        int ox = x, oy = y;
        if (foc || hov) { hover_slab(x, y, cw, th, 5); ox += 5; oy -= 5; }
        const kimg_t *im = c->thumb[0] ? thumb_get(c->thumb) : NULL;
        if (im) gfx_blit_scaled(im->px, im->w, im->h, ox, oy, cw, th);
        else { gfx_vgrad(ox, oy, cw, th, 0x3A2A5A, 0x18181B); gfx_icon(IC_PLAY, ox + cw / 2, oy + th / 2, 18, C_DIM); }
        fmt_dur(c->duration, d, sizeof(d));
        int dw = gfx_text_w(&font_small, d) + 8;
        gfx_rrect(ox + 4, oy + 4, dw, 17, 3, 0x000000, 180); gfx_text(&font_small, ox + 8, oy + 5, d, 0xFFFFFF);
        fmt_count(c->views, v, sizeof(v)); snprintf(line, sizeof(line), T("%s vistas"), v);
        int vw = gfx_text_w(&font_small, line) + 8;
        gfx_rrect(ox + 4, oy + th - 21, vw, 17, 3, 0x000000, 180); gfx_text(&font_small, ox + 8, oy + th - 20, line, 0xFFFFFF);
        gfx_text_fit(&font_bold, x, y + th + 4, c->title[0] ? c->title : T("(sin t\xc3\xadtulo)"), foc || hov ? C_LINK : C_TEXT, cw + 4);
        clip_ago(c->created, ag, sizeof(ag));
        snprintf(line, sizeof(line), T("por %s"), c->creator[0] ? c->creator : "?");
        if (ag[0]) { int l = strlen(line); snprintf(line + l, sizeof(line) - l, "  \xc2\xb7  %s", ag); }
        gfx_text_fit(&font_small, x, y + th + 24, line, C_DIM, cw + 4);
        if (ui_click(x, y - 6, cw + 6, chh)) { cl_act = 1; cl_arg = k; }
        if (hov) clip_sel = k;
    }
    int fy = SCR_H - 26;
    if (clips.n) {
        snprintf(line, sizeof(line), T("P\xc3\xa1gina %d/%d"), pg + 1, np);
        int lw = gfx_text_w(&font_small, line);
        if (ui_button(SCR_W - 12 - 30, fy - 4, 30, 24, NULL, IC_NEXT, BS_NORMAL, 0)) cl_act = 4;
        gfx_text(&font_small, SCR_W - 50 - lw, fy, line, C_DIM);
        if (ui_button(SCR_W - 88 - lw, fy - 4, 30, 24, NULL, IC_PREV, BS_NORMAL, 0)) cl_act = 3;
        gfx_text_fit(&font_small, 12, fy, T("A: ver clip   B: volver   -/+: p\xc3\xa1gina   2: per\xc3\xado" "do"), C_FAINT, SCR_W - 120 - lw);
    }
    int tb = topbar();
    if (tb) cl_act = 100 + tb;
    ui_draw_toast(SCR_H - 40);
}

/* ---------------------------------------------------------------- viendo: chat a la derecha o pantalla completa */
static unsigned char rowsrc[SCR_H];
#define OSD_TOP 60
#define OSD_BOT (SCR_H - 52)
#define CHAT_X  (gfx_widescreen()?SCR_W-240:448)
#define CHAT_W  (SCR_W - CHAT_X)
static void draw_vu(int x, int y, int w, int h) {
    float l = tp_audio_level();
    int n = 16, i, bw = (w - (n - 1) * 2) / n;
    for (i = 0; i < n; i++) {
        int on = l * n > i;
        gfx_rrect(x + i * (bw + 2), y, bw, h, 2, on ? (i > 12 ? C_LIVE : C_ACCENT) : C_PANEL2, 255);
    }
}
static int chat_layout(void) { return watch_details && !watching_clip; }   /* v1.6: los VODs tambien (repeticion del chat); los clips no */
static void watch_status(char *s, int sz) {
    if (tp_state() == TP_ERROR) snprintf(s, sz, T("Se cort\xc3\xb3: %s"), tp_error());
    else snprintf(s, sz, T("%s \xc2\xb7 %s \xc2\xb7 %.0f fps \xc2\xb7 vol %d%%"), tp_status(),
                  watching_vod ? (watching_clip ? T("Clip") : k_server[0]?T("VOD transcodificado"):T("VOD directo")) : (k_server[0] ? pm_name(k_play_mode) : tp_mode_text()), tp_fps(), tp_volume() * 100 / 255);
}
/* Encuesta visible: Arriba/Abajo eligen la opcion y A abre el QR de la
   pagina del canal (el voto se completa en el celu). Sin encuesta, A y
   la cruceta siguen con su funcion normal (OSD, etc.). */
static int poll_handle(u32 *d, const char *slug) {
    tpoll_t p;
    if (!slug || !poll_get(&p) || p.n <= 0) return 0;
    if (poll_sel >= p.n) poll_sel = p.n - 1;
    if (poll_sel < 0) poll_sel = 0;
    if (*d & WPAD_BUTTON_UP) { if (poll_sel > 0) poll_sel--; *d &= ~WPAD_BUTTON_UP; }
    if (*d & WPAD_BUTTON_DOWN) { if (poll_sel < p.n - 1) poll_sel++; *d &= ~WPAD_BUTTON_DOWN; }
    if ((*d & WPAD_BUTTON_A) && (!in_ptr.valid || (in_ptr.x >= CHAT_X && in_ptr.y < SCR_H - 84 && !pts_btn_hit(in_ptr.x, in_ptr.y)))) {   /* interfaz nueva: el puntero sobre los controles (o el cofre, v1.8) no vota */
        char opt[64];
        snprintf(opt, sizeof(opt), "%s", p.choice[poll_sel]);
        *d &= ~WPAD_BUTTON_A;
        social_poll_vote(slug, opt);
        return 1;
    }
    return 0;
}

/* Encuesta (v1.2) arriba del chat: caja + "Toca A para votar" debajo,
   todo dentro del tercio superior; desaparece sola al terminar. */
static int draw_poll_overlay(void) {
    tpoll_t p; char s[160], v[24];
    if (!poll_get(&p)) return 40;
    if (p.n > 0 && poll_sel >= p.n) poll_sel = p.n - 1;
    if (poll_sel < 0) poll_sel = 0;
    int x = CHAT_X + 4, w = CHAT_W - 8, y0 = 38, k;
    int title_h = font_bold.line_h, sub_h = font_small.line_h + 2, rowh = font_small.line_h + 2;
    int hint_h = font_small.line_h + 2, pad = 2;
    int maxh = SCR_H / 3 - y0 - hint_h;
    int fixed = title_h + sub_h + pad, nshow = p.n;
    if (nshow > 4) nshow = 4;
    if (nshow > POLL_MAXC) nshow = POLL_MAXC;
    while (nshow > 1 && fixed + nshow * rowh > maxh) nshow--;
    int h = fixed + nshow * rowh;
    int start = 0;
    if (poll_sel >= start + nshow) start = poll_sel - nshow + 1;
    if (start < 0) start = 0;
    gfx_rrect(x, y0, w, h, 6, C_PANEL, 245);
    gfx_rect(x, y0, 3, h, C_ACCENT);
    gfx_text_fit(&font_bold, x + 8, y0, p.title[0] ? p.title : T("Encuesta"), C_TEXT, w - 14);
    long sec = (p.remain_ms + 999) / 1000;
    fmt_count(p.total, v, sizeof(v));
    snprintf(s, sizeof(s), T("Encuesta \xc2\xb7 quedan %ld:%02ld \xc2\xb7 %s votos"), sec / 60, sec % 60, v);
    gfx_text_fit(&font_small, x + 8, y0 + title_h, s, C_LINK, w - 14 - (p.n > nshow ? 44 : 0));
    if (p.n > nshow) {
        char ind[20];
        snprintf(ind, sizeof(ind), "%s%d/%d", start + nshow < p.n ? "v " : "^ ", poll_sel + 1, p.n);
        int iw = gfx_text_w(&font_small, ind);
        gfx_text(&font_small, x + w - 10 - iw, y0 + title_h, ind, C_TEXT);
    }
    int best = 0; for (k = 1; k < p.n; k++) if (p.votes[k] > p.votes[best]) best = k;
    int ry = y0 + title_h + sub_h;
    for (k = 0; k < nshow; k++, ry += rowh) {
        int i = start + k, pct = p.total > 0 ? (int)((p.votes[i] * 100LL + p.total / 2) / p.total) : 0;
        int bw = (w - 16) * pct / 100, sel = (i == poll_sel);
        gfx_rrect(x + 8, ry, w - 16, rowh - 2, 3, sel ? C_ACCENT : C_PANEL2, 255);
        if (!sel && bw > 0) gfx_rrect(x + 8, ry, bw < 6 ? 6 : bw, rowh - 2, 3, i == best && p.total ? C_ACCENT : C_ACCENT2, 200);
        if (sel) {
            gfx_rect(x + 6, ry - 2, w - 12, 1, C_TEXT);
            gfx_rect(x + 6, ry + rowh - 2, w - 12, 1, C_TEXT);
            gfx_rect(x + 6, ry - 2, 2, rowh + 1, C_TEXT);
            gfx_rect(x + w - 8, ry - 2, 2, rowh + 1, C_TEXT);
        }
        snprintf(s, sizeof(s), "%d%%", pct);
        int pw = gfx_text_w(&font_small, s);
        u32 tc = sel ? C_DARK : C_TEXT;
        gfx_text_fit(&font_small, x + 12, ry, p.choice[i], tc, w - 30 - pw);
        gfx_text(&font_small, x + w - 12 - pw, ry, s, tc);
    }
    gfx_text_fit(&font_small, x + 8, y0 + h + 2, T("Toc\xc3\xa1 A para votar"), C_FAINT, w - 14);
    return y0 + h + hint_h;
}
#include "watch_ui.inc"

static int fs_osd_was = -1, fs_layout_was = -1, fs_chat_gen = -1;
static u64 fs_last_osd = 0, fs_last_full = 0;
static double fs_last_pts = -1;
static const tv_pic_t *fs_last_pic = NULL;
/* v1.3: si el video sufre (muchos descartes o pocos cuadros por segundo) los emotes animados del
   chat se congelan en su primer cuadro; vuelven a moverse tras 6 s tranquilos. Ventanas de 2 s. */
static void anim_strain_update(void) {
    static u64 t0 = 0, calm_t = 0, play_since = 0; static int d0 = 0, f0 = 0, was_play = 0;
    u64 now = gettime();
    int d = tp_dropped(), f = tp_frames();
    int playing = tp_state() == TP_PLAYING && tp_has_video();
    if (playing && !was_play) play_since = now;   /* acaba de entrar en TP_PLAYING (o volvio de un buffer) */
    was_play = playing;
    int warming = playing && play_since && ticks_to_millisecs(now - play_since) < 3000;
    int overlay = ui_overlay_open() || ui_overlay_recent(3000);   /* + 3 s de gracia: los descartes al volver de un QR no cuentan */
    /* primera vez, reinicio de contadores, overlay (QR, etc.) o ventana vieja (volvimos del overlay) */
    if (overlay || warming || !playing || !t0 || d < d0 || f < f0 || ticks_to_millisecs(now - t0) > 4000) {
        t0 = now; d0 = d; f0 = f;
        if (warming && chat_anim_frozen()) chat_anim_freeze(0);
        return;
    }
    if (ticks_to_millisecs(now - t0) < 2000) return;
    int dd = d - d0, ff = f - f0; double fps = tp_fps();
    int strained = playing && ((dd >= 6 && dd * 100 > ff * 15) || (ff > 0 && fps > 0.5 && fps < 12.0));
    t0 = now; d0 = d; f0 = f;
    if (strained) {
        calm_t = now;
        if (!chat_anim_frozen()) { chat_anim_freeze(1); dlog("chat: emotes animados en pausa (video: %d descartes / %d cuadros en 2 s, %.1f fps)", dd, ff, fps); }
    } else if (chat_anim_frozen() && (!playing || ticks_to_millisecs(now - calm_t) >= 6000)) {
        chat_anim_freeze(0); dlog("chat: emotes animados otra vez");
    }
}
/* interfaz nueva: indicador "Cargando / Buscando..." bien visible (como KickWii); mientras se ve, el video no se dibuja */
static void draw_wait_pill(int cx, int cy) {
    const char *st = tp_status();
    /* ya reproduciendo pero sin el primer cuadro nuevo (p. ej. descartando hasta el punto buscado): no decir "Reproduciendo" */
    if (tp_state() == TP_PLAYING && !strstr(st, "...")) st = T("Cargando...");
    int w = gfx_text_w(&font_bold, st) + 76, h = 52;
    if (w < 200) w = 200;
    int x = cx - w / 2, y = cy - h / 2;
    gfx_rrect(x, y, w, h, 14, 0x000000, 215);
    gfx_rframe(x, y, w, h, 14, 1, 0x2A2D33, 255);
    ui_spinner(x + 30, y + h / 2, 13);
    text_bold(&font_bold, x + 54, y + (h - font_bold.line_h) / 2, st, C_TEXT);
}
/* v1.6: mover el puntero sobre el video NO redibuja la interfaz. Antes cada movimiento (>=2 px) marcaba "input" y el cuadro
   rehacia el panel de datos, el chat, toda la cache YUYV (480 filas) y el XFB completo, en cada vuelta del bucle: con el puntero
   en movimiento el hilo principal se llevaba la CPU del decodificador y los FPS del stream caian. Ahora, si el puntero se mueve
   solo por encima del video (sin botones ni hover que cambie), se borra y se vuelve a dibujar solo la flecha (22x32 px) en el
   lienzo/cache y se compone el video como en cualquier cuadro nuevo. Sobre los paneles / la barra, el redibujo completo se
   limita a ~25 por segundo.
   v1.8.2: el hilo principal (prioridad 64) esta por encima del decodificador de video (52): todo lo que hace por el puntero se
   lo saca al video. Quedaban tres agujeros:
   - Sobre el chat, el panel de datos o las barras del OSD cada movimiento seguia rehaciendo TODO (chat con emotes, panel,
     conversion YUYV de 480 filas y dos XFB completos) ~25 veces por segundo. Ahora la flecha es un sprite: se guarda lo que hay
     debajo y se repone al moverla, en cualquier parte de la pantalla. Solo hay redibujo completo si la flecha entra o sale de
     una zona de hover (ui_hover anota sus zonas en el redibujado completo: ui_hover_sig), en la barra de progreso del VOD
     (la hora sigue al puntero) o arrastrando con A.
   - Mientras esperaba ese redibujo (< 40 ms del anterior) el cuadro salia con "return 0" aunque hubiera un cuadro nuevo del
     video: el video quedaba atado al ritmo del redibujo (tirones). Ahora el cuadro del video se muestra igual.
   - Mover la flecha componia un cuadro extra en cada vuelta (~60 por segundo, el doble que el video a 30 fps). Ahora la flecha
     viaja con el proximo cuadro del video, o a los ~30 ms si el video no avanza (pausa, buffer). */
#define PTR_BW 26
#define PTR_BH 36
static int ptr_bx = 0, ptr_by = 0, ptr_bv = 0;      /* donde quedo dibujada la flecha en el lienzo */
static u32 ptr_save[PTR_BW * PTR_BH] TW_MEM2_BSS("ptr_save");   /* v1.8.2: lo que habia en el lienzo debajo de la flecha (3,7 KB, en MEM2) */
static int ptr_sx = 0, ptr_sy = 0, ptr_sw = 0, ptr_sh = 0;
static unsigned ptr_hsig = 0;                       /* v1.8.2: zonas de hover bajo la flecha en el ultimo redibujado completo */
static int ptr_dirty = 0;                           /* v1.8.2: la flecha se movio en el lienzo y falta mostrarla */
static u64 last_comp_t = 0;                         /* v1.8.2: ultimo cuadro compuesto del reproductor */
static void ptr_lift(void) {   /* saca la flecha del lienzo (repone lo que habia debajo) */
    if (!ptr_bv) return;
    for (int j = 0; j < ptr_sh; j++) memcpy(canvas + (ptr_sy + j) * SCR_W + ptr_sx, ptr_save + j * ptr_sw, ptr_sw * 4);
    ptr_bv = 0;
}
static void ptr_put(int x, int y) {   /* guarda lo de debajo y dibuja la flecha en (x, y) */
    int x0 = x - 2, y0 = y - 2, x1 = x0 + PTR_BW, y1 = y0 + PTR_BH;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > SCR_W) x1 = SCR_W;
    if (y1 > SCR_H) y1 = SCR_H;
    ptr_sx = x0; ptr_sy = y0; ptr_sw = x1 > x0 ? x1 - x0 : 0; ptr_sh = y1 > y0 ? y1 - y0 : 0;
    for (int j = 0; j < ptr_sh; j++) memcpy(ptr_save + j * ptr_sw, canvas + (ptr_sy + j) * SCR_W + ptr_sx, ptr_sw * 4);
    gfx_noclip(); ui_draw_cursor_at(x, y);
    ptr_bx = x; ptr_by = y; ptr_bv = 1;
}
static void draw_ptr(void) {   /* redibujado completo: el lienzo es nuevo, lo guardado antes ya no vale */
    ptr_bv = 0;
    if (in_ptr.valid) ptr_put(in_ptr.x, in_ptr.y);
}
static void ptr_hsig_take(void) { int t; ptr_hsig = ui_hover_sig(in_ptr.valid, in_ptr.x, in_ptr.y, &t); }
static void ptr_overlay(void) { if (ptr_bv) gfx_set_overlay(ptr_bx - 1, ptr_by - 1, 22, 32); }   /* encima del video, dentro de gfx_composite */
static int ptr_pending = 0;
static u64 ptr_last_full = 0;
static int watch_frame(int input, int ptrmv) {
    const tv_pic_t *pic = curpic;
    int pcur = 0;
    int wait = tp_waiting();
    { static int wait_was = 0; if (wait != wait_was) { wait_was = wait; input = 1; dlog("player: indicador de carga %s", wait ? "visible" : "oculto (primer cuadro nuevo)"); } }
    if (wait) pic = NULL;   /* abriendo / buscando: miniatura + indicador en vez de un cuadro viejo o negro */
    int wide = gfx_widescreen();
    u64 now = gettime();
    int lay = chat_layout();
    if (lay != fs_layout_was) { fs_layout_was = lay; fs_osd_was = -1; fs_chat_gen = -1; fs_last_pic = NULL; fs_last_osd = 0; input = 1; }
    if ((ptrmv || ptr_pending) && !input) {
        int trk = 0;
        unsigned hs = ui_hover_sig(in_ptr.valid, in_ptr.x, in_ptr.y, &trk);
        int drag = seek_drag || (in_ptr.held & WPAD_BUTTON_A);   /* arrastrando (progreso / volumen): el dibujo sigue al puntero */
        int osd_on = ticks_to_millisecs(now - osd_t) < 5000 || tp_state() != TP_PLAYING || tp_paused();
        int vis = pic && tp_has_video() && in_ptr.valid && ptr_bv && (lay || (osd_on && fs_osd_was == 1));
        if (vis && !trk && !drag && hs == ptr_hsig) { pcur = 1; ptr_pending = 0; }
        else if (ticks_to_millisecs(now - ptr_last_full) >= 40) { input = 1; ptr_pending = 0; }
        else ptr_pending = 1;   /* v1.8.2: sin "return 0": el cuadro del video sale igual y la interfaz se rehace en una vuelta proxima */
    }
    if (pcur) {
        int ox0 = ptr_sx, oy0 = ptr_sy, ox1 = ptr_sx + ptr_sw, oy1 = ptr_sy + ptr_sh;
        ptr_lift();
        ptr_put(in_ptr.x, in_ptr.y);
        gfx_ui_mark_rect(ox0, oy0, ox1, oy1);
        gfx_ui_mark_rect(ptr_sx, ptr_sy, ptr_sx + ptr_sw, ptr_sy + ptr_sh);
        gfx_ui_commit_rows();
        ptr_dirty = 1;
    }
    if (input) ptr_last_full = now;
    if (lay) {
        /* video arriba a la izquierda, datos debajo, chat a la derecha (estilo twitch.tv) */
        int vw = CHAT_X, vh = vw*9/16;
        int g = chat_gen() * 31 + poll_gen();
        int has = pic && tp_has_video();
        int dt=ticks_to_millisecs(now-fs_last_osd);
        int ui_dirty=input||(g!=fs_chat_gen&&dt>=250)||dt>=(has?1000:100);
        if (ui_dirty) {
            ptr_bv = 0;
            gfx_rect(0, 0, vw, vh, 0x000000);
            if (!has) {
                const kimg_t *th = thumb_get(pinfo.thumb);
                if (th) { gfx_blit_scaled(th->px, th->w, th->h, 0, 0, vw, vh); gfx_rect_a(0, 0, vw, vh, 0, 150); }
                if (tp_state() == TP_PLAYING && !wait) {
#ifdef HOME_DEMO
                    dlog("DBG: cartel Solo audio (chat)");
#endif
                    gfx_text_c(&font_bold, vw / 2, vh / 2 - 10, T("Solo audio"), C_DIM); draw_vu(vw / 2 - 100, vh / 2 + 14, 200, 10); }
                else if (tp_state() != TP_ERROR) { if (tp_paused()) { gfx_icon(IC_PAUSE, vw / 2, vh / 2 - 8, 26, C_DIM); gfx_text_c(&font_small, vw / 2, vh / 2 + 16, tp_status(), C_DIM); }
                    else if (tp_state() == TP_ENDED) { gfx_icon(IC_PLAY, vw / 2, vh / 2 - 8, 26, C_DIM); text_bold(&font_bold, vw / 2 - gfx_text_w(&font_bold, tp_status()) / 2, vh / 2 + 14, tp_status(), C_TEXT); }   /* fin: sin spinner */
                    else draw_wait_pill(vw / 2, vh / 2); }
                else gfx_text_c(&font_small, vw / 2, vh / 2, tp_error(), C_LIVE);
            }
            ui_hover_rec_begin();
            draw_info_panel(vh);
            draw_chat_panel();
            ui_hover_rec_end();
            draw_ptr();   /* puntero del reproductor (el de siempre, violeta Twitch) */
            ptr_hsig_take();
            gfx_ui_cache_rows(0, SCR_H);
            fs_chat_gen = g; fs_last_osd = now;
        }
        /* emotes animados: sólo sus filas, sin redibujar el panel (<=12,5 cuadros/s) */
        anim_strain_update();   /* v1.3 */
        int anim = 0;
        if (!ui_dirty) {
            /* v1.8.2: con la flecha sobre el chat se saca del lienzo mientras se animan los emotes y se vuelve a poner encima
               (si no, lo guardado debajo de la flecha quedaria con un cuadro viejo del emote) */
            int lift = ptr_bv && ptr_sx + ptr_sw > CHAT_X, bx = ptr_bx, by = ptr_by;
            if (lift) ptr_lift();
            anim = chat_anim_tick() > 0;
            if (lift) {
                ptr_put(bx, by);
                if (anim) { gfx_ui_mark_rect(ptr_sx, ptr_sy, ptr_sx + ptr_sw, ptr_sy + ptr_sh); gfx_ui_commit_rows(); }
            }
        }
        int newpic = has && (pic != fs_last_pic || pic->pts != fs_last_pts);
        /* v1.8.2: la flecha sola no compone un cuadro extra: espera al proximo cuadro del video o a ~30 ms sin video nuevo */
        if (!newpic && !ui_dirty && !anim && (!ptr_dirty || ticks_to_millisecs(now - last_comp_t) < 30)) return 0;
        if (has) { fs_last_pic = pic; fs_last_pts = pic->pts; }
        memset(rowsrc, 1, sizeof(rowsrc));
        ptr_overlay();
        gfx_composite(has ? pic : NULL, 0, 0, vw, vh, rowsrc);
        ptr_dirty = 0; last_comp_t = gettime();
        return 1;
    }
    int vw = SCR_W, vh = wide ? SCR_H : 360, vy = (SCR_H - vh) / 2;
    chat_anim_reset();   /* chat oculto: nada que animar */
    int osd = ticks_to_millisecs(now - osd_t) < 5000 || tp_state() != TP_PLAYING || tp_paused();   /* en pausa los controles quedan a la vista */
    if (!pic || !tp_has_video()) {
        if (!input && ticks_to_millisecs(now - fs_last_full) < 33) return 0;
        fs_last_full = now;
        ptr_bv = 0;
        gfx_clear(0x000000);
        const kimg_t *th = thumb_get(pinfo.thumb);
        if (th) { gfx_blit_scaled(th->px, th->w, th->h, 0, 60, SCR_W, 360); gfx_rect_a(0, 60, SCR_W, 360, 0, 150); }
        if (tp_state() == TP_PLAYING && !tp_has_video() && !wait) {
#ifdef HOME_DEMO
            dlog("DBG: cartel Solo audio (pantalla completa)");
#endif
            gfx_text_c(&font_bold, SCR_W / 2, 230, T("Solo audio"), C_DIM);
            draw_vu(SCR_W / 2 - 120, 260, 240, 14);
        } else if (tp_state() != TP_ERROR) {
            if (tp_paused()) { gfx_icon(IC_PAUSE, SCR_W / 2, 230, 30, C_DIM); gfx_text_c(&font_small, SCR_W / 2, 262, tp_status(), C_DIM); }
            else if (tp_state() == TP_ENDED) { gfx_icon(IC_PLAY, SCR_W / 2, 230, 30, C_DIM); text_bold(&font_bold, SCR_W / 2 - gfx_text_w(&font_bold, tp_status()) / 2, 256, tp_status(), C_TEXT); }   /* fin: sin spinner */
            else draw_wait_pill(SCR_W / 2, 240);
        }
        ui_hover_rec_begin();
        draw_osd();
        ui_hover_rec_end();
        draw_ptr();
        ptr_hsig_take();
        gfx_ui_cache_rows(0, SCR_H);
        ptr_overlay();
        gfx_composite(NULL, 0, 0, 0, 0, NULL);
        ptr_dirty = 0; last_comp_t = gettime();
        fs_osd_was = -1;
        return 1;
    }
    int osd_dirty = 0;
    /* v1.8.2: el OSD se rehace cada 1 s (como el panel del modo chat; antes cada 250 ms: mientras el puntero se mueve el OSD no se
       oculta, y cada redibujo rehace las barras, su conversion YUYV y los dos XFB completos). Con un aviso en pantalla, 250 ms (se desvanece). */
    if (osd && (osd != fs_osd_was || input || ticks_to_millisecs(now - fs_last_osd) >= (ui_toast_visible() ? 250 : 1000))) {
        ptr_bv = 0;
        gfx_rect(0, 0, SCR_W, OSD_TOP, 0); gfx_rect(0, OSD_BOT, SCR_W, SCR_H - OSD_BOT, 0);
        ui_hover_rec_begin();
        draw_osd();
        ui_hover_rec_end();
        if (in_ptr.valid) {   /* tambien las filas del puntero si esta sobre el video del medio */
            gfx_rect(0, OSD_TOP, SCR_W, OSD_BOT - OSD_TOP, 0);   /* sin restos de la posicion anterior del puntero */
            draw_ptr();
            if (in_ptr.y + 32 > OSD_TOP && in_ptr.y - 1 < OSD_BOT) gfx_ui_cache_rows(in_ptr.y - 1, in_ptr.y + 32);
        }
        ptr_hsig_take();
        gfx_ui_cache_rows(0, OSD_TOP);
        gfx_ui_cache_rows(OSD_BOT, SCR_H);
        fs_last_osd = now; osd_dirty = 1;
    }
    if (osd != fs_osd_was) osd_dirty = 1;
    fs_osd_was = osd;
    int newpic = pic != fs_last_pic || pic->pts != fs_last_pts;
    /* v1.8.2: como en el modo chat, la flecha sola no compone un cuadro extra */
    if (!newpic && !osd_dirty && (!(ptr_dirty && osd) || ticks_to_millisecs(now - last_comp_t) < 30)) return 0;
    fs_last_pic = pic; fs_last_pts = pic->pts;
    memset(rowsrc, 0, sizeof(rowsrc));
    if (osd) { memset(rowsrc, 2, OSD_TOP); memset(rowsrc + OSD_BOT, 2, SCR_H - OSD_BOT); }   /* v1.2: 2 tambien en 4:3 (con 1 la barra quedaba en negro) */
    if (osd) ptr_overlay();
    gfx_composite(pic, 0, vy, vw, vh, rowsrc);
    ptr_dirty = 0; last_comp_t = gettime();
    return 1;
}

/* ---------------------------------------------------------------- ajustes */
/* Help and About are translated paragraph by paragraph (i18n.c: tr_join). */
static const char *help_parts[] = {   /* v1.8.5: la linea de HOME cambia si no hay menu HOME (zip) */
    "CONTROLES\n",
    "Puntero + A: elegir tarjeta, pesta\xc3\xb1" "a o bot\xc3\xb3n.  Cruceta: moverse.\n",
    "1: buscar (teclado en pantalla).  2: actualizar.  -: cambiar idioma.  B: ajustes / volver.\n",
    "Viendo un directo: B vuelve al canal, Izq/Der volumen, +: chat a la derecha / pantalla completa, ",
    "1 escribir, - seguir, 2 suscribirse, puntero+A en los botones del chat, A muestra u oculta la barra en pantalla completa, HOME men\xc3\xba HOME.\n",
    "Tambi\xc3\xa9n sirven el Classic Controller, el mando de GameCube y un teclado USB.\n",
    "Iniciar sesi\xc3\xb3n: bot\xc3\xb3n violeta en la barra de arriba (QR, app WiiStream). Tambi\xc3\xa9n est\xc3\xa1 en Ajustes.\n\n",
    "IDIOMA\n",
    "Ajustes > Idioma de la interfaz (Language). Se elige solo seg\xc3\xban el idioma de la consola y se guarda en la SD/USB.\n\n",
    "SERVIDOR COMPANION (recomendado)\n",
    "En una PC de tu misma red corr\xc3\xa9: python3 twitchwii_server.py  y pon\xc3\xa9 su IP en Ajustes > Servidor ",
    "(se guarda en sd:/apps/TwitchWii/server.txt). Con el servidor ten\xc3\xa9s miniaturas, avatares, box art, ",
    "chat de solo lectura, videos (VODs) y video por HTTP sin TLS (Proxy 360p) o transcodificado a 270p con ffmpeg.\n\n",
    "SIN SERVIDOR\n",
    "La Wii habla directo con Twitch por HTTPS, ",
    "con miniaturas, avatares, box art, banners, VODs públicos y chat anónimo TCP/TLS/WSS. VOD desde el comienzo; se puede buscar con la barra de progreso o con 1/2 (-10 s/+10 s). No recuerda la posici\xc3\xb3n (sin reanudar). Tolera minutos de diferencia del reloj; conserva la fecha aproximada correcta.\n\n",
    "ANUNCIOS\n",
    "Twitch puede insertar anuncios al empezar un directo; se ven igual que en la web sin cuenta (no se saltan).\n\n",
    "FILTRO\n",
    "Por defecto se ocultan los canales +18 y las categor\xc3\xad" "as de apuestas/casino.",
    NULL };
static const char *const about_parts[] = {
    " - cliente NO OFICIAL de twitch.tv hecho por fans.\n\n",
    "NO est\xc3\xa1 afiliado, autorizado ni respaldado por Twitch (Twitch Interactive, Inc.) ni por Nintendo. ",
    "\"Twitch\" es marca de sus due\xc3\xb1os y se usa solo para decir con qu\xc3\xa9 servicio funciona. ",
    "El \xc3\xad" "cono de HBC es arte propio.\n\n",
    "Sin sesi\xc3\xb3n muestra lo mismo que twitch.tv sin iniciar sesi\xc3\xb3n. ",
    "Con el inicio de sesi\xc3\xb3n opcional pod\xc3\xa9s escribir en el chat y la app usa los beneficios de tu cuenta (Turbo, suscripciones). ",
    "Los contenidos pertenecen a sus creadores.\n\n",
    "M\xc3\xbasica de la intro: Claude Debussy, R\xc3\xaaverie (arr. saxof\xc3\xb3n soprano y piano), por David Hernando Vitores, CC BY-SA 4.0 (Wikimedia Commons). ",
    "Imagen de la intro: splash elegido por el usuario.\n\n",
    "Software: FFmpeg/libavcodec/libavformat (LGPL 2.1), libcurl, mbedTLS, zlib, libogc, fuente DejaVu Sans, fuente Noto Sans CJK (subconjunto, SIL OFL 1.1). ",
    "Reproductor, gr\xc3\xa1" "ficos y red reutilizados de KickWii.",
    NULL };
static char help_buf[6144], about_buf[4096];
static const char *help_text(void) {
    /* v1.8.5: desde el zip (sin menu HOME) la ayuda vuelve a decir "HOME salir", como antes del menu HOME */
    for (int i = 0; help_parts[i]; i++)
        if (!home_menu_enabled() && strstr(help_parts[i], "HOME men\xc3\xba HOME.")) help_parts[i] = "1 escribir, - seguir, 2 suscribirse, puntero+A en los botones del chat, A muestra u oculta la barra en pantalla completa, HOME salir.\n";
    tr_join(help_buf, sizeof(help_buf), help_parts); return help_buf;
}
static const char *about_text(void) {
    int n = snprintf(about_buf, sizeof(about_buf), "TwitchWii " TV_VERSION);
    tr_join(about_buf + n, sizeof(about_buf) - n, about_parts);
    return about_buf;
}

static void edit_server(void) {
    char b[80];
    const char *s = k_server;
    if (!strncmp(s, "http://", 7)) s += 7;
    snprintf(b, sizeof(b), "%s", s);
    if (!sui_text_input(T("Servidor companion"), T("IP de la PC con twitchwii_server.py, ej: 192.168.0.10 8788 (espacio = ':'). Vac\xc3\xad" "o = directo a Twitch"), b, sizeof(b) - 1)) return;
    char *p = b; while (*p == ' ') p++;
    int n = strlen(p); while (n && p[n - 1] == ' ') p[--n] = 0;
    char *sp = strchr(p, ' '); if (sp) { *sp = ':'; }
    if (!*p) k_server[0] = 0;
    else snprintf(k_server, sizeof(k_server), "http://%s%s", p, strchr(p, ':') ? "" : ":8788");
    cfg_save();
    thumbs_flush();
    check_server();
    load_live(1);
}


static const char *display_title(void) { return T("Tipo de pantalla"); }
static const char *display_choice(int mode) {
    static const char *const c[] = { "Autom\xc3\xa1tico (seg\xc3\xban la Wii)", "4:3 (pantalla cuadrada)", "16:9 (pantalla plana/panor\xc3\xa1mica)" };
    if (mode < 0 || mode > 2) mode = 0;
    return T(c[mode]);
}
static void display_settings(void) {
    int choice=gfx_aspect_mode();
    char *items[3]={(char *)display_choice(0),(char *)display_choice(1),(char *)display_choice(2)};
    u32 r=sui_list(display_title(),T("A: aplicar   B: volver"),items,3,&choice);
    if(r==WPAD_BUTTON_HOME){quit=1;return;}
    if(r!=WPAD_BUTTON_A)return;
    gfx_set_aspect(choice);cfg_save();
    sel=scroll=scroll_t=bsel=bscroll=bscroll_t=0;
}

/* Interface language selector: each language is shown in its own language. */
static void language_settings(void) {
    char *items[LANG_COUNT];
    int choice = ui_lang, i;
    for (i = 0; i < LANG_COUNT; i++) items[i] = (char *)lang_native_name(i);
    u32 r = sui_list(T("Idioma de la interfaz"), T("A: aplicar   B: volver"), items, LANG_COUNT, &choice);
    if (r == WPAD_BUTTON_HOME) { quit = 1; return; }
    if (r != WPAD_BUTTON_A) return;
    if (choice != ui_lang) {
        char b[32];
        i18n_set(choice);
        ui_lang_explicit = 1;
        if (!sh_cfg_read("idioma.txt", b, sizeof(b))) k_lang_default_from_ui();   /* stream filter follows until the user picks one */
        cfg_save();
        thumbs_flush();
        sel = scroll = scroll_t = bsel = bscroll = bscroll_t = rsel = rscroll = 0;
        if (screen == SCR_HOME) load_live(1);
    }
}

static const char *chat_size_choice(int sz) {
    static const char *const c[] = { "Peque\xc3\xb1o", "Mediano", "Grande" };
    if (sz < 0 || sz > 2) sz = 0;
    return T(c[sz]);
}

static void check_updates(void) {
    char ver[32] = "", err[256] = "";
    int r;
    sui_busy("TwitchWii", T("Buscando actualizaciones..."));
    BUSY(r = updater_check(ver, sizeof(ver), err, sizeof(err)));
    sui_busy_end();
    if (r < 0) {
        sui_text_view(T("Actualizaciones"), T("A/B: volver"), err[0] ? err : T("No se pudo comprobar si hay actualizaciones."));
        return;
    }
    if (r == 0) {
        char msg[160];
        snprintf(msg, sizeof(msg), T("Ya ten\xc3\xa9s la \xc3\xbaltima versi\xc3\xb3n (v%s)."), TV_VERSION);
        sui_text_view(T("Actualizaciones"), T("A/B: volver"), msg);
        return;
    }
    if (home_menu_enabled()) {
        char msg[320];
        snprintf(msg, sizeof(msg), T("Hay una versi\xc3\xb3n nueva: v%s (actual: v%s).\n\nActualiz\xc3\xa1 el canal WAD desde GitHub o tu tienda de homebrew."), ver, TV_VERSION);
        sui_text_view(T("Actualizaciones"), T("A/B: volver"), msg);
        return;
    }
    char ask[256];
    snprintf(ask, sizeof(ask), T("Hay una versi\xc3\xb3n nueva: v%s (actual: v%s). \xc2\xbf" "Descargar e instalar ahora?"), ver, TV_VERSION);
    if (!sui_confirm(T("Actualizaciones"), ask)) return;
    sui_busy("TwitchWii", T("Descargando actualizaci\xc3\xb3n..."));
    int ok;
    BUSY(ok = updater_install_hbc(err, sizeof(err)));
    sui_busy_end();
    if (!ok) {
        sui_text_view(T("Actualizaciones"), T("A/B: volver"), err[0] ? err : T("No se pudo instalar la actualizaci\xc3\xb3n."));
        return;
    }
    char done[256];
    snprintf(done, sizeof(done), T("Actualizaci\xc3\xb3n a v%s instalada.\n\n\xc2\xbfSalir al Homebrew Channel para reiniciar?"), ver);
    if (sui_confirm(T("Actualizaciones"), done)) quit = 1;
}

static void settings(void) {
    int sel_i = 0;
    while (!quit) {
        char it[14][160];
        char *items[14];
        snprintf(it[0], 160, T("Servidor companion\n%s"), k_server[0] ? k_server : T("ninguno: miniaturas y chat directos"));
        snprintf(it[1], 160, T("Modo de video\n%s"), k_server[0] ? pm_name(k_play_mode) : T("Directo (sin servidor, 360p HTTPS)"));
        snprintf(it[2], 160, T("Idioma de los directos\n%s"), k_lang_name(k_lang));
        snprintf(it[3], 160, T("Chat al ver un directo\n%s"), k_chat_on ? T("S\xc3\xad (a la derecha, solo lectura)") : T("No (pantalla completa)"));
        snprintf(it[4], 160, T("Filtro +18 / apuestas\n%s"), k_show_mature ? T("Desactivado (se muestra todo)") : T("Activado (recomendado)"));
        snprintf(it[5], 160, T("Probar conexi\xc3\xb3n\n%s"), !k_server[0] ? T("modo directo") : (k_server_ok ? T("\xc3\xbaltima prueba: OK") : T("\xc3\xbaltima prueba: sin respuesta")));
        snprintf(it[6], 160, T("Ayuda"));
        snprintf(it[7], 160, T("Acerca de (no oficial)"));
        snprintf(it[8], 160, T("Salir al Homebrew Channel"));
        snprintf(it[9], 160, "%s\n%s", display_title(), display_choice(gfx_aspect_mode()));
        snprintf(it[10],160,T("Cuenta / Iniciar sesi\xc3\xb3n\n%s"),auth_status());
        snprintf(it[11],160,"%s\n%s",T("Idioma de la interfaz"),lang_native_name(ui_lang));
        snprintf(it[12],160,"%s\n%s",T("Tama\xc3\xb1o de letra del chat"),chat_size_choice(k_chat_size));
        if (updater_available()) snprintf(it[13], 160, T("Buscar actualizaciones\nNueva versi\xc3\xb3n: v%s"), updater_latest());
        else snprintf(it[13], 160, T("Buscar actualizaciones\nActual: v%s"), TV_VERSION);
        static const int map[14] = { 10, 11, 9, 0, 1, 2, 3, 12, 4, 5, 13, 6, 7, 8 };
        for (int i = 0; i < 14; i++) items[i] = it[map[i]];
        u32 r = sui_list(T("Ajustes"), T("A: elegir   B: volver"), items, 14, &sel_i);
        if (r == WPAD_BUTTON_HOME) { quit = 1; return; }
        if (r != WPAD_BUTTON_A) return;
        switch (map[sel_i]) {
        case 11: language_settings(); break;
        case 10: chat_stop();auth_screen();thumbs_pause(0);break;
        case 9: display_settings(); break;
        case 0: edit_server(); break;
        case 1: k_play_mode = (k_play_mode + 1) % PM_N; cfg_save(); break;
        case 2: next_language(); load_live(1); break;
        case 3: k_chat_on = !k_chat_on; cfg_save(); break;
        case 12: k_chat_size = (k_chat_size + 1) % 3; cfg_save(); break;
        case 4:
            if (!k_show_mature) {
                if (!sui_confirm(T("Filtro"), T("\xc2\xbfMostrar canales +18 y de apuestas/casino? Solo para adultos."))) break;
                k_show_mature = 1;
            } else k_show_mature = 0;
            cat_sel = sel = scroll = scroll_t = 0;
            cfg_save(); rebuild_filter(); break;
        case 5: check_server(); if (k_server_ok) ui_toast(T("Servidor OK")); break;
        case 13: check_updates(); break;
        case 6: sui_text_view(T("Ayuda"), T("A/B: volver"), help_text()); break;
        case 7: sui_text_view(T("Acerca de"), T("A/B: volver"), about_text()); break;
        case 8: quit = 1; return;
        }
    }
}

/* ---------------------------------------------------------------- prueba automatica (Dolphin) */
#ifdef AUTOTEST
static u64 at_ts = 0;
static int at_step = 0;
static int at_ms(void) { return (int)ticks_to_millisecs(gettime() - at_ts); }
static void at_stats(void) {
    static u64 last = 0;
    {   /* memoria cada 10 s (mallinfo + arenas + imagenes/animaciones) */
        static u64 mlast = 0; static int pc0 = 0; static unsigned r0 = 0, t0a = 0;
        if (atlog && (!mlast || ticks_to_millisecs(gettime() - mlast) >= 10000)) {
            char mm[300]; unsigned rr, tt; thumbs_mem(mm, sizeof mm); chat_anim_stats(&rr, &tt);
            int el = mlast ? (int)ticks_to_millisecs(gettime() - mlast) : 1;
            LOG("mem: t=%us %s | vis_anim=%d anim_ticks/s=%.1f anim_px/s=%.0f presents/s=%.1f video_fps=%.1f screen=%d",
                (unsigned)ticks_to_secs(gettime() - t_start), mm, chat_anim_count(), (tt - t0a) * 1000.0 / el, (rr - r0) * 1000.0 / el,
                (gfx_present_count - pc0) * 1000.0 / el, tp_fps(), screen);
            mlast = gettime(); pc0 = gfx_present_count; r0 = rr; t0a = tt;
#ifdef MEMTRACE
            { static int mt = 0; extern void memtrace_dump(FILE *, const char *); char tg[24]; snprintf(tg, sizeof tg, "t=%us", (unsigned)ticks_to_secs(gettime() - t_start)); if (mt++ % 6 == 0) memtrace_dump(atlog, tg); }
#endif
        }
    }
    if (!atlog || screen != SCR_WATCH || ticks_to_millisecs(gettime() - last) < 2000) return;
    char st[200]; tp_stats(st, sizeof(st));
    last = gettime();
    tchat_t m[1]; int nm = chat_get(m, 1);
    LOG("watch: state=%d %s | frames=%d audio=%d video=%d | %s | chat=[%s] %s: %s | err=%s", tp_state(), tp_status(), tp_frames(), tp_has_audio(), tp_has_video(), st,
        chat_status(), nm ? m[0].name : "", nm ? m[0].text : "", tp_error());
}
static void at_next(void) { at_step++; at_ts = gettime(); LOG("step %d (screen %d)", at_step, screen); }
static void at_ptr(int x, int y) { in_set_ptr(x, y, 1); }
static void at_type(const char *s) { while (*s) in_inject_key(*s++); }
static int at_wait(int scr, int ms) { return screen == scr && at_ms() > ms; }
u32 at_hook(void) {
    u32 b = 0;
    if (!at_ts) at_ts = gettime();
    if (at_block) { at_ts = gettime(); return 0; }
#ifdef AUTOTEST_LANGUAGE
    static int phase=0, cycles=0, moves=0;
    if (phase==0 && live_loaded && at_ms()>15000) {
        in_set_ptr(MX+30,CHIP_Y+10,1); phase=1; at_next();
    } else if (phase==1 && at_ms()>600) {
        LOG("LANG click %d before=%s n=%d filter=%d",cycles+1,k_langs[k_lang],live.n,nflt);
        b=(cycles%2) ? WPAD_BUTTON_MINUS : WPAD_BUTTON_A;
        phase=2;at_next();
    } else if (phase==2 && at_ms()>8000) {
        LOG("LANG stable %d language=%s n=%d filter=%d pending=%d error=%s",cycles+1,k_langs[k_lang],live.n,nflt,thumbs_pending(),live_err);
        in_set_ptr(0,0,0);phase=3;moves=0;at_next();
    } else if (phase==3 && at_ms()>320) {
        b=WPAD_BUTTON_DOWN;at_next();if(++moves==8){phase=4;moves=0;}
    } else if (phase==4 && at_ms()>320) {
        b=WPAD_BUTTON_UP;at_next();if(++moves==8){phase=5;}
    } else if (phase==5 && at_ms()>1800) {
        if(++cycles>=12){phase=6;b=WPAD_BUTTON_2;at_next();}
        else {phase=1;in_set_ptr(MX+30,CHIP_Y+10,1);at_next();}
    } else if (phase==6 && at_ms()>8000) {
        LOG("LANG PASS: 12 changes, 3 complete cycles, 192 scroll inputs, refresh; language=%s n=%d filter=%d",k_langs[k_lang],live.n,nflt);
        quit=1;at_next();
    }
#elif defined(AUTOTEST_CATS)
    static int phase=0, downs=0, last_n=0, pages=0, pulse=0, typed=0, downs_set=0;
    static u64 p3t=0;
    if (phase==0) {
        if (!live_loaded && at_ms()>400) b=WPAD_BUTTON_A;
        if (screen==SCR_HOME && live_loaded && nhome_cats>0 && at_ms()>6000) {
            LOG("HOME shelf cats=%d live=%d", nhome_cats, live.n);
            phase=1; at_next();
        }
    } else if (phase==1) {
        int ex = 52 + gfx_text_w(&font_bold, T("Inicio")) + 22 + 24;
        at_ptr(ex, 16);
        if (at_ms()>2000) { b=WPAD_BUTTON_A; phase=2; at_next(); }
    } else if (phase==2) {
        if (screen==SCR_BROWSE && bloaded && bcats.n>=20 && at_ms()>5000) {
            LOG("BROWSE p1 n=%d more=%d", bcats.n, bcats_more);
            in_set_ptr(0,0,0);
            downs=0; last_n=bcats.n; pages=1; pulse=0; p3t=0;
            phase=3; at_next();
        }
    } else if (phase==3) {
        if (!p3t) p3t=gettime();
        if (bcats.n > last_n) {
            LOG("BROWSE more n=%d more=%d downs=%d pages=%d", bcats.n, bcats_more, downs, pages+1);
            last_n=bcats.n; pages++;
        }
        if (!bcats_loading && at_ms()-pulse>=380) {
            pulse=at_ms();
            b=WPAD_BUTTON_DOWN;
            downs++;
        }
        if ((!bcats_loading && pages>=5 && at_ms()>4000) || ticks_to_millisecs(gettime()-p3t)>110000) {
            LOG("BROWSE deep n=%d pages=%d downs=%d more=%d", bcats.n, pages, downs, bcats_more);
            phase=4; at_next();
        }
    } else if (phase==4) {
        if (at_ms()>5000) {
            if (bsel>=bcats.n) bsel=bcats.n-1;
            if (bsel<0) bsel=0;
            in_set_ptr(0,0,0);
            LOG("OPENCAT sel=%d/%d %s", bsel, bcats.n, (bsel>=0&&bsel<bcats.n)?bcats.v[bsel].name:"?");
            b=WPAD_BUTTON_A;
            phase=5; at_next();
        }
    } else if (phase==5) {
        if (screen==SCR_HOME && cur_game[0] && live_loaded && at_ms()>8000) {
            LOG("CATLIVE game=%s n=%d", cur_game, live.n);
            phase=6; at_next();
        } else if (at_ms()>20000) {
            LOG("CATLIVE timeout screen=%d game=%s n=%d", screen, cur_game, live.n);
            phase=6; at_next();
        }
    } else if (phase==6) {
        if (at_ms()>2000) { in_set_ptr(0,0,0); b=WPAD_BUTTON_B; phase=7; at_next(); }
    } else if (phase==7) {
        if (screen==SCR_BROWSE) {
            at_ptr(MX + MW - 118 + 50, TOP_H + 8 + 13);
            if (at_ms()>2000) { b=WPAD_BUTTON_A; typed=0; phase=8; at_next(); }
        } else if (at_ms()>8000) { phase=10; at_next(); }
    } else if (phase==8) {
        if (!typed && at_ms()>800) { at_type("fortnite"); typed=1; LOG("typed fortnite"); }
        if (typed && at_ms()>4000) { b=WPAD_BUTTON_PLUS; phase=9; at_next(); }
    } else if (phase==9) {
        if (at_ms()>8000) { in_set_ptr(0,0,0); phase=10; at_next(); }
    } else if (phase==10) {
        if (at_ms()>1000 && at_ms()<1500) { in_set_ptr(0,0,0); b=WPAD_BUTTON_B; }
        if (at_ms()>2800) { in_set_ptr(0,0,0); b=WPAD_BUTTON_B; downs_set=0; pulse=0; phase=11; at_next(); }
    } else if (phase==11) {
        if (downs_set<10 && at_ms()-pulse>=450) { pulse=at_ms(); b=WPAD_BUTTON_DOWN; downs_set++; }
        else if (downs_set>=10 && at_ms()-pulse>=800) { in_set_ptr(0,0,0); b=WPAD_BUTTON_A; phase=12; at_next(); }
    } else if (phase==12) {
        if (at_ms()>12000) { b=WPAD_BUTTON_B; phase=13; at_next(); }
    } else if (phase==13) {
        if (at_ms()>2000) { b=WPAD_BUTTON_B; phase=14; at_next(); }
    } else if (phase==14) {
        if (at_ms()>1500) { LOG("CATS autotest done n=%d pages=%d", bcats.n, pages); quit=1; }
    }
#elif defined(AUTOTEST_HOMEKEY)
    /* HOME en la pantalla de categorias */
    switch(at_step){
#ifdef HK_STAY_HOME
    case 0: if(at_wait(SCR_HOME,14000)){at_next();LOG("homekey: inicio, inyecto HOME");b=WPAD_BUTTON_HOME;}break;
#else
    case 0: if(at_wait(SCR_HOME,9000)){at_next();screen=SCR_BROWSE;if(!bloaded||!bcats.n)load_browse();LOG("homekey: pantalla categorias n=%d",bcats.n);}break;
    case 1: if(at_wait(SCR_BROWSE,8000)){at_next();LOG("homekey: inyecto HOME");b=WPAD_BUTTON_HOME;}break;
#endif
    case 2: if(at_ms()>15000){at_next();quit=1;}break;
    }
#elif defined(AUTOTEST_VOD_ONLY)
    switch(at_step){
    case 0:if(at_wait(SCR_HOME,6000)&&live_loaded){at_next();open_channel(NULL,"auronplay");}break;
    case 1:if(at_wait(SCR_CHAN,9000)){at_next();start_vod(0);}break;
    case 2:if(at_wait(SCR_WATCH,45000)){LOG("autotest VOD end");at_next();quit=1;}break;
    }
#elif defined(AUTOTEST_PICKER)
    /* selector de emotes en el teclado del chat; el envio es SEND_DRYRUN (no sale nada) */
    switch(at_step){
    case 0: if(at_wait(SCR_HOME,8000)&&live_loaded){at_next();open_channel(NULL,AT_CHAN);}break;
    case 1: if(at_wait(SCR_CHAN,6000)){at_next();start_watch();}break;
    case 2: if(at_wait(SCR_WATCH,25000)){at_next();LOG("picker: abrir teclado");at_ptr(6,474);b=WPAD_BUTTON_1;}break;
    case 3: if(at_ms()>3000){at_next();at_type("hola ");}break;
    case 4: if(at_ms()>1500){at_next();LOG("picker: tecla 2 -> grilla");b=WPAD_BUTTON_2;}break;
    case 5: if(at_ms()>14000){at_next();LOG("picker: shot grilla canal (t=%.0f)",ticks_to_millisecs(gettime()-t_start)/1000.0);}break;
    case 6: if(at_ms()>4000){at_next();b=WPAD_BUTTON_PLUS;LOG("picker: + -> globales");}break;
    case 7: if(at_ms()>9000){at_next();LOG("picker: shot grilla globales (t=%.0f)",ticks_to_millisecs(gettime()-t_start)/1000.0);}break;
    case 8: if(at_ms()>3000){at_next();b=WPAD_BUTTON_RIGHT;}break;
    case 9: if(at_ms()>600){at_next();at_ptr((SCR_W-600)/2+20+3*50+24,30+102+50+24);LOG("picker: puntero sobre la celda 4 de la fila 2");}break;
    case 10: if(at_ms()>1200){at_next();b=WPAD_BUTTON_A;LOG("picker: A (puntero) -> insertar");}break;
    case 11: if(at_ms()>2500){at_next();at_ptr(6,474);at_type("y ");}break;
    case 12: if(at_ms()>1500){at_next();b=WPAD_BUTTON_2;}break;
    case 13: if(at_ms()>5000){at_next();b=WPAD_BUTTON_MINUS;}break;
    case 14: if(at_ms()>4000){at_next();b=WPAD_BUTTON_A;}break;
    case 15: if(at_ms()>4000){at_next();LOG("picker: shot vista previa (t=%.0f)",ticks_to_millisecs(gettime()-t_start)/1000.0);}break;
    case 16: if(at_ms()>4000){at_next();b=WPAD_BUTTON_PLUS;LOG("picker: + -> Enviar (dry run)");}break;
    case 17: if(at_ms()>5000){at_next();LOG("picker end");quit=1;}break;
    }
#elif defined(AUTOTEST_RC11)
    /* emotes en el mensaje propio + pruebas del vigilante (GUARD_TEST) */
    switch(at_step){
    case 0: if(at_wait(SCR_HOME,8000)&&live_loaded){at_next();open_channel(NULL,AT_CHAN);}break;
    case 1: if(at_wait(SCR_CHAN,6000)){at_next();start_watch();}break;
    case 2: if(at_wait(SCR_WATCH,4000)){at_next();if(!watch_details){b=WPAD_BUTTON_PLUS;}LOG("chat visible");}break;
#ifdef AUTOTEST_OWNEMOTE
    case 3: if(at_ms()>25000){extern void auth_test_own_echo(const char*,const char*);at_next();auth_test_own_echo(pinfo.slug,"hola Kappa que buen stream LUL PogChamp");LOG("eco propio inyectado");}break;
    case 4: if(at_ms()>12000){at_next();LOG("shot emotes propios (t=%.0f)",ticks_to_millisecs(gettime()-t_start)/1000.0);}break;
    case 5: if(at_ms()>15000){at_next();quit=1;}break;
#elif defined(GUARD_TEST)
    case 3: if(at_ms()>25000){at_next();LOG("bloqueo simulado del hilo principal (esperando HOME de xdotool)");guard_test_hang(1);}break;
#endif
    }
#elif defined(AUTOTEST_SOAK)
    /* soak de memoria: canal con chat real + 3 emotes animados distintos cada 2,5 s */
    switch(at_step){
    case 0: if(at_wait(SCR_HOME,8000)&&live_loaded){at_next();open_channel(NULL,AT_CHAN);}break;
    case 1: if(at_wait(SCR_CHAN,6000)){at_next();start_watch();}break;
    case 2: if(at_wait(SCR_WATCH,2500)){static int k=0;static u64 s0=0;if(!s0)s0=gettime();at_ts=gettime();chat_test_soak(k++);
             if(ticks_to_millisecs(gettime()-s0)>=(u64)AT_SOAK_MIN*60000){LOG("soak end k=%d",k);at_next();quit=1;}}break;
    }
#elif defined(AUTOTEST_KBEMO)
    /* v1.9: teclado con 30 emotes insertados (vista previa) y eco local del mensaje; no se manda nada a Twitch */
    switch(at_step){
    case 0: if(at_wait(SCR_HOME,8000)&&live_loaded){at_next();open_channel(NULL,AT_CHAN);}break;
    case 1: if(at_wait(SCR_CHAN,6000)){at_next();start_watch();}break;
    case 2: if(at_wait(SCR_WATCH,20000)){extern void auth_test_kbd(const char*);at_next();LOG("kbemo: abre el teclado");auth_test_kbd(pinfo.slug);LOG("kbemo: teclado cerrado");}break;
    case 3: if(at_ms()>6000){at_next();LOG("kbemo: shot preview (t=%.0f)",ticks_to_millisecs(gettime()-t_start)/1000.0);}break;
    case 4: if(at_ms()>5000){at_next();at_type("jaja ");}break;
    case 5: if(at_ms()>3000){at_next();LOG("kbemo: shot preview con texto (t=%.0f)",ticks_to_millisecs(gettime()-t_start)/1000.0);}break;
    case 6: if(at_ms()>5000){at_next();b=WPAD_BUTTON_PLUS;LOG("kbemo: + -> Enviar (eco local)");}break;
    case 7: if(at_ms()>14000){at_next();LOG("kbemo: shot chat con el eco (t=%.0f)",ticks_to_millisecs(gettime()-t_start)/1000.0);}break;
    case 8: if(at_ms()>6000){at_next();quit=1;}break;
    }
#elif defined(AUTOTEST_EMOTES)
    switch(at_step){
    case 0: if(at_wait(SCR_HOME,8000)&&live_loaded){at_next();open_channel(NULL,AT_CHAN);}break;
    case 1: if(at_wait(SCR_CHAN,6000)){at_next();start_watch();}break;
    case 2: if(at_wait(SCR_WATCH,6000)){at_next();chat_test_inject();LOG("emotes: mensajes de prueba inyectados");}break;
    case 3: if(at_wait(SCR_WATCH,3000)){static int k=0;at_ts=gettime();chat_test_inject();if(++k>=40){at_next();quit=1;}}break;
    }
#else
    switch(at_step){
    case 0: if(at_wait(SCR_HOME,10000)&&live_loaded){at_next();open_channel(NULL,"twitchplayspokemon");}break;
    case 1: if(at_wait(SCR_CHAN,9000)){at_next();start_watch();}break;
    case 2: if(at_wait(SCR_WATCH,55000)){at_next();stop_watch();screen=SCR_CHAN;}break;
    case 3: if(at_wait(SCR_CHAN,2000)){at_next();open_channel(NULL,"auronplay");}break;
    case 4: if(at_wait(SCR_CHAN,9000)){at_next();start_vod(0);}break;
    case 5: if(at_wait(SCR_WATCH,45000)){LOG("autotest end");at_next();quit=1;}else if(screen==SCR_WATCH&&at_ms()%10000<35)b=WPAD_BUTTON_UP;break;
    }
#endif
    return b;
}
#endif

#ifdef HOME_DEMO
/* solo capturas de prueba en Dolphin (el puntero del mouse no es fiable alli): guion.txt en la SD con
   lineas "<segundos desde el arranque> <orden> [args]": ptr X Y | noptr | btn A|B|UP|DOWN|LEFT|RIGHT|1|2|PLUS|MINUS
   | press / release (A sostenido, para arrastrar) | canal SLUG (abre y mira) | vod K (VOD K del canal abierto) */
static struct { float t; char cmd[12]; char a[48]; int x, y; } dg[64];
static int ndg = 0, idg = 0;
u32 demo_hold = 0;
static void demo_load(void) {
    FILE *f = fopen("sd:/apps/TwitchWii/guion.txt", "rb"); char l[128];
#ifdef DEMO_GUION
    if (!f) f = fmemopen((void *)DEMO_GUION, strlen(DEMO_GUION), "r");   /* prueba sin SD ni USB: guion compilado (-include) */
#endif
    if (!f) return;
    while (ndg < 64 && fgets(l, sizeof(l), f)) {
        dg[ndg].a[0] = 0; dg[ndg].x = dg[ndg].y = 0;
        int n = sscanf(l, "%f %11s %47s %d", &dg[ndg].t, dg[ndg].cmd, dg[ndg].a, &dg[ndg].y);
        if (n >= 2) { dg[ndg].x = atoi(dg[ndg].a); ndg++; }
    }
    fclose(f); dlog("guion: %d ordenes", ndg);
}
static int demo_ro = 0;
static double demo_sweep_end = 0;
static u32 demo_tick(void) {
    u32 b = 0; double now = ticks_to_millisecs(gettime() - t_start) / 1000.0;
    if (now < demo_sweep_end) in_set_ptr(320 + (int)(250 * sin(now * 2.1)), 240 + (int)(170 * sin(now * 1.3)), 1);
    while (idg < ndg && dg[idg].t <= now) {
        const char *c = dg[idg].cmd, *a = dg[idg].a;
        dlog("guion %.1f: %s %s %d", now, c, a, dg[idg].y);
        if (!strcmp(c, "ptr")) in_set_ptr(dg[idg].x, dg[idg].y, 1);
        else if (!strcmp(c, "noptr")) in_set_ptr(0, 0, 0);
        else if (!strcmp(c, "barrer")) demo_sweep_end = now + atof(a);   /* v1.6 (prueba): mueve el puntero sin parar sobre el video durante N s */
        else if (!strcmp(c, "press")) { demo_hold = WPAD_BUTTON_A; b |= WPAD_BUTTON_A; }
        else if (!strcmp(c, "release")) demo_hold = 0;
        else if (!strcmp(c, "btn")) b |= !strcmp(a, "A") ? WPAD_BUTTON_A : !strcmp(a, "B") ? WPAD_BUTTON_B : !strcmp(a, "UP") ? WPAD_BUTTON_UP :
            !strcmp(a, "DOWN") ? WPAD_BUTTON_DOWN : !strcmp(a, "LEFT") ? WPAD_BUTTON_LEFT : !strcmp(a, "RIGHT") ? WPAD_BUTTON_RIGHT :
            !strcmp(a, "1") ? WPAD_BUTTON_1 : !strcmp(a, "2") ? WPAD_BUTTON_2 : !strcmp(a, "PLUS") ? WPAD_BUTTON_PLUS : !strcmp(a, "MINUS") ? WPAD_BUTTON_MINUS : 0;
        else if (!strcmp(c, "canal")) { open_channel(NULL, a); if (screen == SCR_CHAN && chan.live > 0) start_watch(); }
        else if (!strcmp(c, "vod")) { int k = atoi(a); if (k >= 0 && k < nvods) start_vod(k); }
        else if (!strcmp(c, "vodcanal")) { open_channel(NULL, a); if (screen == SCR_CHAN && nvods > dg[idg].y) start_vod(dg[idg].y); }   /* v1.6 (prueba): abre el canal y su VOD K sin mirar el directo */
        else if (!strcmp(c, "emotes")) { extern int demo_emote_grid(const char *); demo_emote_grid(dg[idg].a); }   /* v1.6 (prueba): abre el selector de emotes del canal */
        else if (!strcmp(c, "salir")) quit = 1;   /* v1.6 (prueba): sale como con HOME */
        else if (!strcmp(c, "buscar")) tp_seek(atof(a));   /* v1.6 (prueba): salta a S segundos del VOD */
        else if (!strcmp(c, "hls")) { static char u[128]; snprintf(u, sizeof u, "%s", a); watching_vod = 0; watching_clip = 0; tp_set_vod(0); tp_set_limits(360, ""); tp_play(u, VM_AUTO); playing = 1; screen = SCR_WATCH; dlog("prueba: hls local %s", u); }   /* v1.6 r21 (prueba, como el del tester): mira una lista HLS local */
        /* r19 (prueba): "chip N" = lo mismo que tocar el chip N de En vivo (0 = Todo); "mas" = Mostrar mas; ambos dejan la lista en el log */
        else if (!strcmp(c, "chip") || !strcmp(c, "mas")) {
            if (c[0] == 'c') { cat_sel = dg[idg].x; sel = 0; scroll_t = 0; rebuild_filter(); } else load_live(0);
            dlog("guion: %s -> chip %d '%s' (ncats %d) | lista %d visibles %d ocultos %d | mas %d | %s %s %s ... %s", c, cat_sel, cat_sel > 0 && cat_sel <= ncats ? cats[cat_sel - 1] : "Todo", ncats, live.n, nflt, nhidden, grid_more(),
                 nflt > 0 ? live.v[flt[0]].slug : "-", nflt > 1 ? live.v[flt[1]].slug : "-", nflt > 2 ? live.v[flt[2]].slug : "-", nflt > 0 ? live.v[flt[nflt - 1]].slug : "-");
        }
        /* prueba de guardado (NAND): "unavez" = solo en el primer arranque se cambian aspecto/idiomas/favorito */
        else if (!strcmp(c, "unavez")) { char b[8]; demo_ro = sh_cfg_read("prueba.txt", b, sizeof b); if (!demo_ro) sh_cfg_write("prueba.txt", "1"); }
        else if (demo_ro && (!strcmp(c, "aspecto") || !strcmp(c, "uilang") || !strcmp(c, "lang") || !strcmp(c, "fav"))) ;
        else if (!strcmp(c, "aspecto")) { gfx_set_aspect(dg[idg].x); cfg_save(); dlog("guion: aspecto %d", dg[idg].x); }
        else if (!strcmp(c, "uilang")) { i18n_set(dg[idg].x); ui_lang_explicit = 1; cfg_save(); thumbs_flush(); }
        else if (!strcmp(c, "lang")) next_language();
        else if (!strcmp(c, "acerca")) sui_text_view(T("Acerca de"), T("A/B: volver"), about_text());   /* captura de Acerca de */
        idg++;
    }
    if (demo_hold) in_ptr.held |= demo_hold;
    return b;
}
#endif
/* ---------------------------------------------------------------- principal */
static int last_px = -1, last_py = -1, last_pv = 0, last_screen = -1;
static u64 last_full = 0;

/* v1.8.3: "Reiniciar" del menu HOME: deja la app como recien abierta sin volver a cargar el .dol (sirve igual en el canal y en
 * el Homebrew Channel). Video, chat y puntos se frenan por el mismo camino que al salir de un directo. */
static void soft_reset(void) {
    dlog("reinicio: pedido desde el menu HOME (pantalla %d, mirando %d)", screen, playing);
    guard_where("reinicio");
    gfx_noclip(); gfx_clear(0x000000); gfx_present();
    stop_watch();
    wii_fx_set_watch(0);
    intro_music_stop();
    while (ui_overlay_open()) ui_overlay_leave();
    ui_backdrop_suspend(0); ui_set_backdrop(draw_home);
    sui_busy_end();
    ui_notice(NULL); net_notice = NULL; sh_net_hold(0);
    screen = prev_screen = SCR_HOME; last_screen = -1; curpic = NULL;
    watching_clip = watching_vod = 0; watch_chat_started = 0; layout_grace = 0;
    sel = scroll = scroll_t = rsel = rscroll = cat_sel = bsel = 0;
    search_q[0] = search_err[0] = 0; klist_clear(&results);
    live_loaded = 0; clips_loaded = 0; chan_focus = 0;
    watch_details = 0; live_tab = 0; hrow = 0; cur_game[0] = 0; live_cat_stale = 0; vchip[0] = 0;
    ui_quit = quit = 0;
    home_exit_clear(); (void)home_take_closed();
    in_flush();
}

/* v1.8.5: 1 si la app la abrio el Homebrew Channel (stub de recarga en 0x80001800) */
static int hbc_stub_present(void) {
    const volatile u32 *stub = (const volatile u32 *)0x80001800;
    return hbc_stub_words(stub[1], stub[2], stub[3]);   /* v1.8.5: misma comprobacion, ahora en wad_save.h */
}

int main(int argc, char **argv) {
    (void)argc; (void)argv;
    twitchwii_mem2_init();
#ifdef MEMTRACE
    { extern void memtrace_start(void); memtrace_start(); }
#endif
    gfx_init();
    input_init();
    fat_ok = fatInitDefault();
    tp_init();
    wii_fx_init();
    curl_global_init(CURL_GLOBAL_DEFAULT);
    { extern void sh_ca_init(void); sh_ca_init(); }   /* r22: lista de CA leida una sola vez (antes en cada conexion TLS) */
    i18n_init();               /* default: Wii system language (Spanish/French/German/Italian/Dutch), English otherwise */
    k_lang_default_from_ui();  /* stream-language filter default follows it until the user picks one */
    nand_ok = nandfs_init();   /* canal WAD: guardar en la memoria interna si no hay SD ni USB (Wii mini) */
    if (fat_ok || nand_ok) cfg_load();    /* a language saved on SD/USB overrides the console language */
    t_start = gettime();
    dlog_init(fat_ok);   /* log de diagnostico en sd:/apps/TwitchWii/log.txt (como KickWii) */
    dlog("TwitchWii " TV_VERSION " | IOS %d | pantalla %s | SD %s", IOS_GetVersion(), gfx_widescreen() ? "16:9" : "4:3", fat_ok ? "ok" : "no");
    hw_log_info(dlog);
    guard_init();        /* vigilante del hilo principal (HOME de emergencia, log, corta sockets) */
    {
        extern unsigned char __bss_end[];
        u32 a1 = (u32)SYS_GetArena1Hi() - (u32)SYS_GetArena1Lo();
        u32 a2 = (u32)SYS_GetArena2Hi() - (u32)SYS_GetArena2Lo();
        printf("MEM1 __bss_end %p arena1 %lu KB | MEM2 TX %08lx-%08lx (%lu KB) canvas %p arena2 %lu KB\n",
               (void *)__bss_end, (unsigned long)(a1 / 1024),
               (unsigned long)twitchwii_mem2_bss_start(), (unsigned long)twitchwii_mem2_bss_end(),
               (unsigned long)(twitchwii_mem2_bss_size() / 1024),
               (void *)canvas, (unsigned long)(a2 / 1024));
    }
#ifdef AUTOTEST
    mkdir("sd:/twitchwii-test", 0777);
    atlog = fopen("sd:/twitchwii-test/autotest.log", "w");
    LOG("autotest start server=%s", k_server);
#endif
    auth_init();
    recent_load();
    thumbs_init();
    ui_set_backdrop(draw_home);
    rebuild_filter();
    home_cfg_load();     /* v1.8.3: vibracion y sonido de la interfaz */
    home_first_run();    /* v1.8.3: la primera vez: pantalla de datos de guardado (v1.8.5: solo en el canal WAD) */
    int net;
restart:                 /* v1.8.3: "Reiniciar" del menu HOME vuelve aca (ver soft_reset) */
    net = intro_run();
#ifdef KBD_BENCH
    { char kbq[40] = ""; ui_set_backdrop(draw_home); sui_text_input(T("Buscar"), T("Escrib\xc3\xad el nombre de un canal"), kbq, sizeof(kbq) - 1); quit = 1; }
#endif
    if (ui_quit) { quit = 1; dlog("HOME durante la intro: no se carga nada"); }
    else if (!net) {   /* r5: aviso fijo (antes un toast de 4.3 s) hasta que la red aparezca o se reintente.
                   * r7: se arma ANTES de cargar la lista, asi aparece apenas se rinde la intro (20 s) y sin el toast de error */
        net_notice = hw_console() == HW_MINI ? T("Sin conexi\xc3\xb3n de red. La Wii mini necesita un adaptador LAN USB (activalo una vez con Ethernet Enabler).")
                                             : T("Sin conexi\xc3\xb3n de red; toc\xc3\xa1 Actualizar para reintentar.");
        ui_notice(net_notice); dlog("red: sin conexion, aviso fijo en pantalla");
        sh_net_hold(1); load_live(1); sh_net_hold(0);   /* la pantalla muestra "sin red" en vez de quedar en "Cargando..." */
    }
    else {
        check_server();
        if(auth_due())auth_ensure();
        load_live(1);
        load_home_cats();
    }
#ifdef POLL_DEMO
    { char oc[48]; if (net && sh_cfg_read("abrir-canal.txt", oc, sizeof(oc)) && oc[0]) open_channel(NULL, oc); }   /* solo capturas de prueba */
#endif
#ifdef HOME_DEMO
    if (net) demo_load();
    /* solo capturas de prueba (Dolphin nogui no tiene puntero): pantalla inicial y busqueda precargada */
    { char ps[24] = "", bq[48] = "";
      if (net && sh_cfg_read("buscar.txt", bq, sizeof(bq)) && bq[0]) snprintf(search_q, sizeof(search_q), "%s", bq);
      if (net && sh_cfg_read("pantalla.txt", ps, sizeof(ps))) {
          if (!strcmp(ps, "envivo")) { live_tab = 1; hrow = 0; }
          else if (!strcmp(ps, "explorar")) { screen = SCR_BROWSE; load_browse(); }
          else if (!strcmp(ps, "seguidos")) { screen = SCR_FOLLOW; load_follows(); }
          else if (!strcmp(ps, "buscar") && search_q[0]) { ui_set_backdrop(draw_search); run_search_q(); }
      } }
#endif
    while (SYS_MainLoop() && !quit) {
        { static int nn = 0; if (net_notice && ++nn >= 30) { nn = 0; net_notice_update(); } }   /* la red puede aparecer sola (hilo de la intro) */
        grid_y_extra = home_extra();
        if(chat_auth_rejected()){chat_stop();auth_refresh_now();watch_chat_started=0;} /* renovar en vez de borrar la sesion guardada */
        guard_where("loop: log");
        dlog_flush(0);
        /* la revision periodica de la sesion ya no corre mientras se mira un directo (cortaba el
           chat y hacia un pedido HTTP bloqueante en el hilo principal); se hace al salir del directo. */
        if(screen!=SCR_WATCH&&auth_due()){guard_where("loop: auth_ensure");chat_stop();thumbs_pause(1);auth_ensure();thumbs_pause(0);}
        guard_where("loop: botones");

        u32 d = in_poll();
        if (home_take_closed()) { last_px = -10000; fs_layout_was = fs_osd_was = -1; fs_last_pic = NULL; osd_t = gettime(); curpic = NULL; }   /* v1.8.3: se cerro el menu HOME: redibujar */
#ifdef HOME_DEMO
        d |= demo_tick();
#endif
        int k;
        intro_music_tick();
        while ((k = in_key()) != 0) {
            if (k == 13) d |= WPAD_BUTTON_A;
            else if (k == 27) d |= WPAD_BUTTON_B;
            else if (k == 's' || k == '/') d |= WPAD_BUTTON_1;
        }
        if (d & WPAD_BUTTON_HOME) break;
        int plus_go = in_plus_edge(d);
        int minus_go = in_minus_edge(d);
        ui_begin(d);
        h_act = HA_NONE; s_act = 0; c_act = 0; b_act = 0; cl_act = 0; f_act = 0;

        if (screen == SCR_WATCH) {
            wii_fx_set_watch(1);
#ifdef AUTOTEST
            at_stats();
#endif
            ui_set_backdrop(NULL);
            thumbs_pause(1);

            int osd_vis = ticks_to_millisecs(gettime() - osd_t) < 5000 || tp_state() != TP_PLAYING || tp_paused();
            u32 draw_d = d;   /* interfaz nueva: botones antes de las mascaras de VOD (1/2 buscan en VOD) */
            static int wpx = -1, wpy = -1, wpv = 0;
            int wmoved = in_ptr.valid != wpv || (in_ptr.valid && (abs(in_ptr.x - wpx) + abs(in_ptr.y - wpy) >= 2));
            wpx = in_ptr.x; wpy = in_ptr.y; wpv = in_ptr.valid;
            if (wmoved && in_ptr.valid) { osd_t = gettime(); osd_vis = 1; }   /* mover el puntero muestra los controles */
            if (seek_drag) { osd_t = gettime(); osd_vis = 1; }   /* arrastrando la barra: que no se oculte (si no, no se ve el soltar) */
#ifdef POLL_DEMO
            { static int lastdet=-1; if (d || watch_details!=lastdet) { dlog("DBG d=%08x plus_go=%d media=%d det=%d lay=%d vis=%d", (unsigned)d, plus_go, (watching_clip||watching_vod), watch_details, chat_layout(), osd_vis); dlog_flush(1); } lastdet=watch_details; }
#endif
            if (watching_clip || watching_vod) {
                if (plus_go && watching_clip) {
                    ui_toast(T("Los clips no tienen chat."));
                    osd_t = gettime();
                }
                /* no cancelar el flanco aca: plus_go ya se consumio arriba; cancelar
                   cada cuadro vacia la ventana de 90 ms y el toast nunca aparece */
                if (watch_details && watching_clip) watch_details = 0;
                d &= ~(WPAD_BUTTON_PLUS | WPAD_BUTTON_MINUS | WPAD_BUTTON_1 | WPAD_BUTTON_2);
                minus_go = 0;   /* el follow usa minus_go, no d; si no, - abre Seguir en un VOD */
            }
            /* v1.8: puntos del canal. El hilo trae el saldo cada ~50 s; el cofre solo se reclama a mano:
               boton con el puntero o A sin puntero (en pantalla completa, con la barra a la vista). Va antes que la
               encuesta: mientras se ve el boton del cofre, A (sin puntero) reclama; despues A vuelve a votar. */
            {
                points_tick(!watching_vod && !watching_clip && auth_ready() && !auth_session_legacy(), tp_state() == TP_PLAYING && !tp_paused());
                const char *pt = points_take_toast();
                if (pt) { ui_toast(pt); osd_t = gettime(); osd_vis = 1; fs_osd_was = -1; pts_force = 1; }
                /* El boton se ve mientras hay cofre o se esta reclamando: en los dos casos A (sin puntero) se consume, asi que
                   machacar A durante el pedido no abre la encuesta ni alterna la barra. Solo reclama si todavia se puede. */
                if ((d & WPAD_BUTTON_A) && !in_ptr.valid && !watching_vod && !watching_clip && points_visible() &&
                    (points_claimable() || points_claiming()) && (chat_layout() || osd_vis)) {
                    if (points_claimable()) points_claim();
                    d &= ~WPAD_BUTTON_A; osd_t = gettime(); pts_force = 1;
                }
                static int pts_was = -1;
                int pts_now = (points_visible() ? 1 : 0) | (points_claimable() ? 2 : 0) | (points_claiming() ? 4 : 0) | (int)((points_balance() & 0xFFFFF) << 3);
                if (pts_now != pts_was) { pts_was = pts_now; pts_force = 1; fs_osd_was = -1; }
            }
            /* La encuesta/QR solo si la columna del chat llevaba visible >=500 ms. */
            if (layout_grace && ticks_to_millisecs(gettime() - layout_grace) < 500)
                d &= ~WPAD_BUTTON_A;
            if (chat_layout() && !watching_vod &&
                (!layout_grace || ticks_to_millisecs(gettime() - layout_grace) >= 500) &&
                poll_handle(&d, pinfo.slug)) {
                thumbs_pause(1);
                fs_layout_was = fs_osd_was = -1;
                fs_last_pic = NULL; osd_t = gettime(); curpic = NULL;
                continue;
            }
            /* Solo un + fresco (pendiente 90 ms, debounce, no junto con A) cambia la vista.
               En pantalla completa A solo alterna el OSD; poll_handle solo corre
               si chat_layout() (columna del chat realmente dibujada). */
            if (!watching_clip && plus_go) {
                watch_details = !watch_details;
                layout_grace = gettime();
                ui_toast(watch_details ? T("Chat visible") : T("Chat oculto"));
                /* One bounded read-only worker per playback. No SD writes,
                   joins, decoder or framebuffer reallocation on +. */
                if (watch_details && !watch_chat_started) {
                    watch_chat_started = 1;
                    if (watching_vod) chat_replay_start(pvod.id); else chat_start(pinfo.slug);
                }
                /* v1.3: pausa/reanuda (no bloquea); antes poll_stop() podia trabar el + hasta 1,5 s */
                if (!watching_vod) {
                    if (watch_details) { if (poll_running()) poll_pause(0); else poll_start(pinfo.slug); }
                    else poll_pause(1);
                }
            }
            guard_where("watch: tp_picture");
            curpic = tp_picture();
#ifdef HOME_DEMO
            { static u64 pl = 0; if (!pl) pl = gettime(); if (ticks_to_millisecs(gettime() - pl) >= 5000) { char ps[600]; extern void tp_pstat(char *, int); pl = gettime(); tp_pstat(ps, sizeof ps); { char gl[200]; extern int guard_long(char *, int); guard_long(gl, sizeof gl); dlog("tirones: %s | tramos>40ms del bucle: %s", ps, gl); }
              { char tm[300], vm[200]; extern void tp_memstat(char *, int); thumbs_mem(tm, sizeof tm); tp_memstat(vm, sizeof vm); dlog("memoria: %s | %s", vm, tm); } } }
#endif
            guard_where("watch: dibujo");
            /* v1.8.2: A mantenido ya no rehace toda la interfaz en cada vuelta (60 por segundo): solo al apretar/soltar; mientras se
               arrastra, el movimiento rehace la interfaz con el limite de ~25 por segundo de watch_frame */
            static int held_was = 0;
            int held_now = (in_ptr.held & WPAD_BUTTON_A) != 0, held_edge = held_now != held_was;
            held_was = held_now;
            int wrote = watch_frame(d != 0 || held_edge || pts_force, wmoved);
            pts_force = 0;
            guard_where("watch: acciones");
            if(watching_clip||watching_vod){watch_social_pressed=0;chat_write_pressed=0;}
            if(watch_social_pressed||(minus_go||(d&WPAD_BUTTON_2))){int sub=watch_social_pressed?watch_social_pressed==2:!!(d&WPAD_BUTTON_2);watch_social_pressed=0;chat_stop();social_screen(pinfo.slug,sub);if(watch_chat_started)chat_start(pinfo.slug);thumbs_pause(1);fs_layout_was=fs_osd_was=-1;fs_last_pic=NULL;osd_t=gettime();curpic=NULL;continue;}
            if(chat_write_pressed||(d&WPAD_BUTTON_1)){chat_write_pressed=0;if(!auth_ready()){chat_stop();auth_screen();if(watch_chat_started)chat_start(pinfo.slug);}if(auth_ready()&&!watch_chat_started){watch_chat_started=1;chat_start(pinfo.slug);}if(auth_ready())auth_compose(pinfo.slug,0);thumbs_pause(1);fs_layout_was=fs_osd_was=-1;fs_last_pic=NULL;osd_t=gettime();curpic=NULL;continue;}

            if (!wrote) VIDEO_WaitVSync();
            {   /* interfaz nueva: controles con el puntero (barra de control) y atajos nuevos sin pisar los de v1.3:
                   Arriba pausa/reanuda, Abajo vuelve al vivo; en VOD/clip 1 = -10 s y 2 = +10 s */
                int ca = ctrl_act; double cv = ctrl_val; ctrl_act = 0;
                if (draw_d & WPAD_BUTTON_UP) ca = CA_PAUSE;
                if ((draw_d & WPAD_BUTTON_DOWN) && !watching_vod) ca = CA_LIVE;
                if (watching_vod && (draw_d & (WPAD_BUTTON_1 | WPAD_BUTTON_2))) { ca = CA_SEEK; cv = tp_position() + ((draw_d & WPAD_BUTTON_2) ? 10 : -10); }
                if (ca) osd_t = gettime();
                if (ca == CA_PAUSE) { if (tp_state() == TP_ENDED) tp_seek(0); else tp_pause(!tp_paused()); }
                else if (ca == CA_MUTE) { static int vol_before = 160; if (tp_volume()) { vol_before = tp_volume(); tp_set_volume(0); } else tp_set_volume(vol_before > 0 ? vol_before : 160); }
                else if (ca == CA_VOL) tp_set_volume((int)cv);
                else if (ca == CA_LIVE) { if (tp_paused() || tp_live_delay() >= 2) tp_go_live(); }
                else if (ca == CA_SEEK) tp_seek(cv);
                else if (ca == CA_CHAT || ca == CA_FULL) {
                    if (watching_clip) ui_toast(T("Los clips no tienen chat."));
                    else {
                        watch_details = !watch_details; layout_grace = gettime();
                        if (watch_details && !watch_chat_started) { watch_chat_started = 1; if (watching_vod) chat_replay_start(pvod.id); else chat_start(pinfo.slug); }
                        if (!watching_vod) { if (watch_details) { if (poll_running()) poll_pause(0); else poll_start(pinfo.slug); } else poll_pause(1); }
                    }
                } else if (ca == CA_QUAL) {
                    if (watching_clip) ui_toast(T("Los clips tienen una sola calidad."));
                    else if (k_server[0]) ui_toast(T("Con servidor companion el modo se elige en Ajustes > Modo de video."));
                    else {
                        char a0[64], a1[64], a2[64]; char *it[3] = { a0, a1, a2 }; int sel = tp_quality();
                        snprintf(a0, sizeof(a0), "%s", T("Autom\xc3\xa1tica (hasta 360p)"));
                        snprintf(a1, sizeof(a1), "%s", T("160p (liviana)"));
                        snprintf(a2, sizeof(a2), "%s", T("Solo audio"));
                        u32 r = sui_list(T("Calidad del video"), T("A: elegir  B: cancelar"), it, 3, &sel);
                        if (r == WPAD_BUTTON_A && sel >= 0 && sel < 3 && sel != tp_quality()) tp_set_quality(sel);
                        thumbs_pause(1); fs_layout_was = fs_osd_was = -1; fs_last_pic = NULL; osd_t = gettime(); curpic = NULL;
                        continue;
                    }
                } else if (ca == CA_VOD && (int)cv >= 0 && (int)cv < nvods) {
                    poll_stop(); chat_stop(); watch_chat_started = 0; watch_details = 0;
                    start_vod((int)cv);
                    fs_layout_was = fs_osd_was = -1; fs_last_pic = NULL; curpic = NULL;
                    continue;
                }
                if (ca) { d &= ~WPAD_BUTTON_A; fs_osd_was = -1; }
            }
            if (d & WPAD_BUTTON_B) { stop_watch(); screen = watching_clip ? SCR_CLIPS : SCR_CHAN; watching_clip = 0; watching_vod = 0; }
            if (d & WPAD_BUTTON_LEFT) { tp_set_volume(tp_volume() - 24); osd_t = gettime(); }
            if (d & WPAD_BUTTON_RIGHT) { tp_set_volume(tp_volume() + 24); osd_t = gettime(); }
            /* vis se calcula arriba, antes de tocar osd_t: si no, A nunca vuelve a mostrar el OSD */
            if ((d & WPAD_BUTTON_A) && !UI.consumed) osd_t = osd_vis ? 0 : gettime();
            else if (d) osd_t = gettime();
            continue;
        }

        wii_fx_set_watch(0);
        if (last_screen >= 0 && last_screen != SCR_WATCH && screen != last_screen) wii_fx_start_transition();
        if (d & WPAD_BUTTON_B) wii_fx_play(WII_SFX_BACK);
        strips_tick();   /* tiras del Inicio: pedido en segundo plano */
        u64 now = gettime();
        int moved = abs(in_ptr.x - last_px) + abs(in_ptr.y - last_py) >= 2 || in_ptr.valid != last_pv;
        int ms = ticks_to_millisecs(now - last_full);
        int dirty = d || plus_go || minus_go || moved || (screen == SCR_HOME && home_anim) || scroll != scroll_t || bscroll != bscroll_t || fscroll != fscroll_t || (screen == SCR_SEARCH && s_vy != s_vy_t) || screen != last_screen || ms >= 250 || wii_fx_animating();
        if (!dirty) { VIDEO_WaitVSync(); continue; }
        wii_fx_frame_begin();
        thumbs_frame();
        if (screen == SCR_BROWSE || screen == SCR_FOLLOW) live_tab = 0;
        if (screen == SCR_HOME) { ui_set_backdrop(draw_home); draw_home(); }
        else if (screen == SCR_BROWSE) { ui_set_backdrop(draw_browse); draw_browse(); }
        else if (screen == SCR_SEARCH) { ui_set_backdrop(draw_search); draw_search(); }
        else if (screen == SCR_CLIPS) { ui_set_backdrop(draw_clips); draw_clips(); }
        else if (screen == SCR_FOLLOW) { ui_set_backdrop(draw_follow); draw_follow(); }
        else { ui_set_backdrop(draw_channel); draw_channel(); }
        ui_present();
        last_full = now; last_px = in_ptr.x; last_py = in_ptr.y; last_pv = in_ptr.valid; last_screen = screen;
        if (UI.consumed) d &= ~WPAD_BUTTON_A;
        else if ((d & WPAD_BUTTON_A) && !in_ptr.valid) { wii_fx_play(WII_SFX_CLICK); wii_fx_rumble(45); }

        int tb = 0;
        if (h_act >= 100) tb = h_act - 100;
        if (s_act >= 100) tb = s_act - 100;
        if (c_act >= 100) tb = c_act - 100;
        if (b_act >= 100) tb = b_act - 100;
        if (cl_act >= 100) tb = cl_act - 100;
        if (f_act >= 100) tb = f_act - 100;
        if (tb == TB_HOME) { go_home(); continue; }
        if (tb == TB_LIVE) {   /* En vivo: los directos mas vistos (la grilla del Inicio de antes), con Idioma y filtros; comparte el idioma con el Inicio */
            int was = cur_game[0] != 0 || live_cat_stale || !live_loaded;
            if (screen == SCR_HOME && live_tab && !cur_game[0]) continue;
            cur_game[0] = 0; live_cat_stale = 0; screen = SCR_HOME; live_tab = 1;
            hrow = 0; sel = 0; cat_sel = 0; scroll = scroll_t = 0; thumbs_trim(0);
            if (was) load_live(1); else rebuild_filter();
            continue;
        }
        if (tb == TB_BROWSE) { live_tab = 0; screen = SCR_BROWSE; if (!bloaded || !bcats.n) load_browse(); continue; }
        if (tb == TB_SEARCH || (d & WPAD_BUTTON_1)) { do_search(); continue; }
        if (tb == TB_SETTINGS) { settings(); continue; }
        if (tb == TB_ACCOUNT) { chat_stop(); auth_screen(); thumbs_pause(0); fol_loaded = 0; if (screen == SCR_FOLLOW) load_follows(); continue; }
        if (tb == TB_FOLLOW) { live_tab = 0; screen = SCR_FOLLOW; if (!fol_loaded) load_follows(); continue; }

        if (screen == SCR_HOME) {
            int sm = strips_mode();
            int ncards = sm ? 0 : nflt + (grid_more() ? 1 : 0);
            switch (h_act) {
            case HA_STRIP: { int k = h_arg / 100, i = h_arg % 100; if (k < NSTRIP && i < hstrip[k].n) { kstream_t it = hstrip[k].v[i]; hstrip_sel[k] = i; hrow = HS_ROW0 + k; open_channel(&it, it.slug); } continue; }
            case HA_STRIPALL: { int k = h_arg; if (k >= 0 && k < NSTRIP && hstrip_cat[k] >= 0 && hstrip_cat[k] < nhome_cats) open_category(&home_cats[hstrip_cat[k]]); continue; }
            case HA_OPEN: { const kstream_t *card = filtered_stream(h_arg); sel = h_arg; if (card) open_channel(card, card->slug); continue; }
            case HA_OPENCAR: if (h_arg >= 0 && h_arg < car_n) { kstream_t it = car_items[h_arg]; open_channel(&it, it.slug); } continue;
            case HA_MORE: load_live(0); continue;
            case HA_LANG: next_language(); load_live(1); continue;
            case HA_REFRESH: load_live(1); continue;
            case HA_CAT: cat_sel = h_arg; sel = 0; scroll_t = 0; rebuild_filter(); continue;
            case HA_BACKCAT: cur_game[0] = 0; live_cat_stale = 1; screen = SCR_BROWSE; if (!bcats.n) load_browse(); continue;
            case HA_OPENCAT: if (h_arg >= 0 && h_arg < nhome_cats) { open_category(&home_cats[h_arg]); } continue;
            case HA_ALLCATS: screen = SCR_BROWSE; if (!bloaded || !bcats.n) load_browse(); continue;
            case HA_WATCHNOW: { const kstream_t *card = filtered_stream(h_arg); if (card) { open_channel(card, card->slug); if (screen == SCR_CHAN && chan.live > 0) start_watch(); } continue; }
            case HA_RECENT: { const recent_t *rc = recent_get(h_arg); if (rc) open_channel(NULL, rc->slug); continue; }
            }
            if (sm) {   /* v1.8.6: carrusel (2), recientes (3), portadas (1) y tiras por categoria (HS_ROW0 + k) */
                int nc = home_cat_n(), ncar = car_n > 0 ? car_n : 0, nrec = recent_count(), ns = home_nstrips();
                if (hrow >= HS_ROW0 && hrow - HS_ROW0 >= ns && ns) hrow = HS_ROW0 + ns - 1;   /* la tira de abajo no existia: quedarse en la ultima */
                if (hrow == 0 || (hrow >= HS_ROW0 && !ns) || (hrow == 1 && !nc) || (hrow == 2 && !ncar) || (hrow == 3 && !nrec))
                    hrow = ncar ? 2 : (nrec ? 3 : (nc ? 1 : (ns ? HS_ROW0 : 0)));
                int mv = d & (WPAD_BUTTON_LEFT | WPAD_BUTTON_RIGHT | WPAD_BUTTON_UP | WPAD_BUTTON_DOWN);
                if (hrow == 2) {   /* carrusel destacado: Izq/Der cambian, A abre el canal, Abajo baja */
                    if (d & WPAD_BUTTON_LEFT)  car_move(-1);
                    if (d & WPAD_BUTTON_RIGHT) car_move(1);
                    if (d & WPAD_BUTTON_DOWN) hrow = nrec ? 3 : (nc ? 1 : ((ns && (hstrip_state[0] == 1 || hstrip_state[0] == -1)) ? HS_ROW0 : 2));
                    if (mv) { scroll_t = 0; if (hrow >= HS_ROW0) strip_ensure_visible(hrow - HS_ROW0); if (in_ptr.virt) in_ptr.valid = 0; }
                    if ((d & WPAD_BUTTON_A) && !in_ptr.valid && car_sel < car_n) { kstream_t it = car_items[car_sel]; open_channel(&it, it.slug); continue; }
                } else if (hrow == 3) {   /* recientes: Izq/Der, A abre el canal */
                    if (rec_sel >= nrec) rec_sel = nrec - 1;
                    if (d & WPAD_BUTTON_LEFT)  rec_sel = rec_sel > 0 ? rec_sel - 1 : 0;
                    if (d & WPAD_BUTTON_RIGHT) rec_sel = rec_sel < nrec - 1 ? rec_sel + 1 : rec_sel;
                    if (d & WPAD_BUTTON_DOWN)  hrow = nc ? 1 : ((ns && (hstrip_state[0] == 1 || hstrip_state[0] == -1)) ? HS_ROW0 : 3);
                    if ((d & WPAD_BUTTON_UP) && ncar) hrow = 2;
                    if (mv) { scroll_t = hrow == 1 || hrow == 2 || hrow == 3 ? 0 : scroll_t; if (hrow >= HS_ROW0) strip_ensure_visible(hrow - HS_ROW0); if (in_ptr.virt) in_ptr.valid = 0; }
                    if ((d & WPAD_BUTTON_A) && !in_ptr.valid && hrow == 3) { const recent_t *rc = recent_get(rec_sel); if (rc) open_channel(NULL, rc->slug); continue; }
                } else if (hrow == 1) {
                    if (hcsel >= nc) hcsel = nc - 1;
                    if (d & WPAD_BUTTON_LEFT)  hcsel = hcsel > 0 ? hcsel - 1 : 0;
                    if (d & WPAD_BUTTON_RIGHT) hcsel = hcsel < nc - 1 ? hcsel + 1 : hcsel;
                    if ((d & WPAD_BUTTON_DOWN) && ns && (hstrip_state[0] == 1 || hstrip_state[0] == -1)) hrow = HS_ROW0;
                    if (d & WPAD_BUTTON_UP) hrow = nrec ? 3 : (ncar ? 2 : 1);
                    if (mv) { scroll_t = hrow == 1 || hrow == 2 || hrow == 3 ? 0 : scroll_t; if (hrow >= HS_ROW0) strip_ensure_visible(hrow - HS_ROW0); if (in_ptr.virt) in_ptr.valid = 0; }
                    if ((d & WPAD_BUTTON_A) && !in_ptr.valid && hrow == 1) { open_category(&home_cats[hcsel]); continue; }
                } else if (hrow >= HS_ROW0) {
                    int k = hrow - HS_ROW0, items = (hstrip_state[k] > 0 ? hstrip[k].n : 0) + 1;
                    if (hstrip_sel[k] >= items) hstrip_sel[k] = items - 1;
                    if (d & WPAD_BUTTON_LEFT)  hstrip_sel[k] = hstrip_sel[k] > 0 ? hstrip_sel[k] - 1 : 0;
                    if (d & WPAD_BUTTON_RIGHT) hstrip_sel[k] = hstrip_sel[k] < items - 1 ? hstrip_sel[k] + 1 : hstrip_sel[k];
                    if ((d & WPAD_BUTTON_DOWN) && k + 1 < ns && (hstrip_state[k + 1] == 1 || hstrip_state[k + 1] == -1)) hrow++;   /* no entrar en tiras que todavia buscan categoria */
                    if (d & WPAD_BUTTON_UP) hrow = k > 0 ? hrow - 1 : (nc ? 1 : (nrec ? 3 : (ncar ? 2 : hrow)));
                    if (mv) {
                        if (hrow >= HS_ROW0) strip_ensure_visible(hrow - HS_ROW0); else scroll_t = 0;
                        if (in_ptr.virt) in_ptr.valid = 0;
                    }
                    if ((d & WPAD_BUTTON_A) && !in_ptr.valid && hrow == HS_ROW0 + k) {
                        if (hstrip_state[k] > 0 && hstrip_sel[k] < hstrip[k].n) { kstream_t it = hstrip[k].v[hstrip_sel[k]]; open_channel(&it, it.slug); continue; }
                        if (hstrip_state[k] > 0 && hstrip_cat[k] >= 0 && hstrip_cat[k] < nhome_cats) { open_category(&home_cats[hstrip_cat[k]]); continue; }
                        if (hstrip_state[k] == -1) strip_retry(k);
                    }
                }
                d &= ~(WPAD_BUTTON_LEFT | WPAD_BUTTON_RIGHT | WPAD_BUTTON_UP | WPAD_BUTTON_DOWN | WPAD_BUTTON_A);
            } else
            {   /* interfaz nueva: fila de categorias (Arriba desde la primera fila; Abajo vuelve a los directos) */
                int nc = live_tab ? 0 : home_cat_n();
                int ncar = (!cur_game[0] && !live_tab && car_n > 0) ? car_n : 0;
                if (live_tab && hrow) hrow = 0;
                if (hrow == 1 && !nc) hrow = 0;
                if (hrow == 2 && !ncar) hrow = nc ? 1 : 0;
                if (hrow == 2) {   /* carrusel destacado: Izq/Der cambian, A abre el canal, Abajo baja */
                    if (d & WPAD_BUTTON_LEFT)  car_move(-1);
                    if (d & WPAD_BUTTON_RIGHT) car_move(1);
                    if (d & WPAD_BUTTON_DOWN) hrow = nc ? 1 : 0;
                    if (d & (WPAD_BUTTON_LEFT | WPAD_BUTTON_RIGHT | WPAD_BUTTON_UP | WPAD_BUTTON_DOWN)) { scroll_t = 0; if (in_ptr.virt) in_ptr.valid = 0; }
                    if ((d & WPAD_BUTTON_A) && !in_ptr.valid && car_sel < car_n) {
                        kstream_t it = car_items[car_sel];
                        d &= ~(WPAD_BUTTON_LEFT | WPAD_BUTTON_RIGHT | WPAD_BUTTON_UP | WPAD_BUTTON_DOWN | WPAD_BUTTON_A);
                        open_channel(&it, it.slug); continue;
                    }
                    d &= ~(WPAD_BUTTON_LEFT | WPAD_BUTTON_RIGHT | WPAD_BUTTON_UP | WPAD_BUTTON_DOWN | WPAD_BUTTON_A);
                } else if (hrow == 1) {
                    if (hcsel >= nc) hcsel = nc - 1;
                    if (d & WPAD_BUTTON_LEFT)  hcsel = hcsel > 0 ? hcsel - 1 : 0;
                    if (d & WPAD_BUTTON_RIGHT) hcsel = hcsel < nc - 1 ? hcsel + 1 : hcsel;
                    if ((d & WPAD_BUTTON_DOWN) && ncards) { hrow = 0; ensure_visible(); }
                    if ((d & WPAD_BUTTON_UP) && ncar) hrow = 2;
                    if (d & (WPAD_BUTTON_LEFT | WPAD_BUTTON_RIGHT | WPAD_BUTTON_UP | WPAD_BUTTON_DOWN)) { scroll_t = hrow ? 0 : scroll_t; if (in_ptr.virt) in_ptr.valid = 0; }
                    if ((d & WPAD_BUTTON_A) && !in_ptr.valid && hrow == 1) { open_category(&home_cats[hcsel]); continue; }
                    d &= ~(WPAD_BUTTON_LEFT | WPAD_BUTTON_RIGHT | WPAD_BUTTON_UP | WPAD_BUTTON_DOWN | WPAD_BUTTON_A);
                } else if ((d & WPAD_BUTTON_UP) && (sel < COLS || !ncards) && (nc || ncar)) {
                    hrow = nc ? 1 : 2; scroll_t = 0; if (in_ptr.virt) in_ptr.valid = 0;
                    d &= ~WPAD_BUTTON_UP;
                }
            }
            if (ncards) {
                int os = sel;
                if (d & WPAD_BUTTON_LEFT)  sel = sel > 0 ? sel - 1 : 0;
                if (d & WPAD_BUTTON_RIGHT) sel = sel < ncards - 1 ? sel + 1 : sel;
                if (d & WPAD_BUTTON_UP)    sel = sel >= nflt ? (nflt ? nflt - 1 : 0) : (sel >= COLS ? sel - COLS : sel);
                if (d & WPAD_BUTTON_DOWN)  sel = sel + COLS < ncards ? sel + COLS : ncards - 1;
                if (os != sel || (d & (WPAD_BUTTON_LEFT | WPAD_BUTTON_RIGHT | WPAD_BUTTON_UP | WPAD_BUTTON_DOWN))) { ensure_visible(); if (in_ptr.virt) in_ptr.valid = 0; }
                if ((d & WPAD_BUTTON_A) && !in_ptr.valid) {
                    if (sel < nflt) { const kstream_t *card = filtered_stream(sel); if (card) open_channel(card, card->slug); continue; }
                    load_live(0); continue;
                }
            }
            if (d & WPAD_BUTTON_2) load_live(1);
            if (minus_go) { next_language(); load_live(1); }
            if (d & WPAD_BUTTON_B) { if (live_tab) { go_home(); continue; } if (cur_game[0]) { cur_game[0] = 0; live_cat_stale = 1; screen = SCR_BROWSE; if (!bcats.n) load_browse(); } else settings(); }
        } else if (screen == SCR_BROWSE) {
            int nshow = bcats.n + ((bcats_more && !cat_search_q[0]) ? 1 : 0);
            if (b_act == 1 && b_arg >= 0 && b_arg < bcats.n) { tcat_t c = bcats.v[b_arg]; open_category(&c); continue; }
            if (b_act == 2) { go_home(); continue; }
            if (b_act == 3) { load_browse_more(); continue; }
            if (b_act == 4) { cat_search_q[0] = 0; load_browse(); continue; }
            if (b_act == 5) { do_cat_search(); continue; }
            if (nshow) {
                int os = bsel;
                if (d & WPAD_BUTTON_LEFT)  bsel = bsel > 0 ? bsel - 1 : 0;
                if (d & WPAD_BUTTON_RIGHT) bsel = bsel < nshow - 1 ? bsel + 1 : bsel;
                if (d & WPAD_BUTTON_UP)    bsel = bsel >= BCOLS ? bsel - BCOLS : bsel;
                if (d & WPAD_BUTTON_DOWN)  bsel = bsel + BCOLS < nshow ? bsel + BCOLS : nshow - 1;
                if (os != bsel && in_ptr.virt) in_ptr.valid = 0;
                if ((d & WPAD_BUTTON_A) && !in_ptr.valid) {
                    if (bsel < bcats.n) { tcat_t c = bcats.v[bsel]; open_category(&c); continue; }
                    load_browse_more(); continue;
                }
            }
            if (d & WPAD_BUTTON_2) load_browse();
            if (d & WPAD_BUTTON_B) go_home();
        } else if (screen == SCR_SEARCH) {
            int extra = valid_login(search_q) ? 1 : 0, n = results.n + extra, tot = n + s_ncat + s_nlive;
            /* la fila de canales ahora es horizontal: Izq/Der tambien mueven (Arriba/Abajo igual que antes).
               interfaz nueva: la cruceta sigue de canales a categorias y a la fila de directos; Izquierda en el
               primero vuelve al teclado */
            if (rsel >= tot) rsel = tot ? tot - 1 : 0;
            if ((d & WPAD_BUTTON_LEFT) && rsel == 0 && !in_ptr.valid) { do_search(); continue; }
            if (d & WPAD_BUTTON_LEFT) { if (rsel > 0) rsel--; if (in_ptr.virt) in_ptr.valid = 0; }
            if (d & WPAD_BUTTON_RIGHT) { if (rsel < tot - 1) rsel++; if (in_ptr.virt) in_ptr.valid = 0; }
            if ((d & (WPAD_BUTTON_UP | WPAD_BUTTON_DOWN)) && tot) {
                /* Arriba/Abajo saltan de fila (canales / categorias / directos) manteniendo la columna;
                   el panel se desplaza solo para que la fila enfocada quede entera a la vista */
                int rs[3] = { 0, n, n + s_ncat }, rl[3] = { n, s_ncat, s_nlive }, r = rsel < n ? 0 : (rsel < n + s_ncat ? 1 : 2);
                int col = r == 0 ? rsel - rscroll : rsel - rs[r], t = r, dir = (d & WPAD_BUTTON_DOWN) ? 1 : -1;
                if (col < 0) col = 0;
                do t += dir; while (t >= 0 && t < 3 && !rl[t]);
                if (t >= 0 && t < 3) { int c = t == 0 ? rscroll + col : col; if (c > rl[t] - 1) c = rl[t] - 1; rsel = rs[t] + c; }
                else if (dir < 0 && r == 0 && rsel > 0) rsel--;
                if (in_ptr.virt) in_ptr.valid = 0;
            }
            if (s_act == 4) { do_search(); continue; }
            if (!s_act && (d & WPAD_BUTTON_A) && !in_ptr.valid && tot) {
                if (rsel < n) { s_act = 1; s_arg = rsel; }
                else if (rsel < n + s_ncat) { s_act = 3; s_arg = rsel - n; }
                else { s_act = 5; s_arg = rsel - n - s_ncat; }
            }
            if (s_act == 5 && s_arg >= 0 && s_arg < s_nlive) { kstream_t r = *s_live[s_arg]; open_channel(&r, r.slug); continue; }
            if (s_act == 3 && s_arg >= 0 && s_arg < search_cats.n) { open_category(&search_cats.v[s_arg]); continue; }
            if (s_act == 1) {
                if (extra && s_arg == 0) open_channel(NULL, search_q);
                else { kstream_t r = results.v[s_arg - extra]; open_channel(&r, r.slug); }
                continue;
            }
            if (d & WPAD_BUTTON_B) screen = SCR_HOME;
        } else if (screen == SCR_FOLLOW) {
            int nl = fol_live.n, no = nfol_off, nt = nl + no;
            if (f_act == 2 || (fol_state && fol_state != 3 && (d & WPAD_BUTTON_A) && !in_ptr.valid)) { chat_stop(); auth_screen(); thumbs_pause(0); load_follows(); continue; }
            if (f_act == 1 && f_arg >= 0 && f_arg < nl) { kstream_t c = fol_live.v[f_arg]; fsel = f_arg; open_channel(&c, c.slug); continue; }
            if (f_act == 3 && f_arg >= 0 && f_arg < no) { char sl[48]; snprintf(sl, sizeof(sl), "%s", fol_off[f_arg].slug); fsel = nl + f_arg; open_channel(NULL, sl); continue; }
            if (!fol_state && nt) {
                int os = fsel;
                if (d & WPAD_BUTTON_LEFT)  fsel = fsel > 0 ? fsel - 1 : 0;
                if (d & WPAD_BUTTON_RIGHT) fsel = fsel < nt - 1 ? fsel + 1 : fsel;
                if (d & WPAD_BUTTON_UP) {
                    if (fsel < nl) fsel = fsel >= FCOLS ? fsel - FCOLS : fsel;
                    else if (fsel - nl >= OCOLS) fsel -= OCOLS;
                    else if (nl) fsel = nl - 1;
                }
                if (d & WPAD_BUTTON_DOWN) {
                    if (fsel < nl) fsel = fsel + FCOLS < nl ? fsel + FCOLS : (no ? nl : fsel);
                    else fsel = fsel + OCOLS < nt ? fsel + OCOLS : nt - 1;
                }
                if (os != fsel || (d & (WPAD_BUTTON_LEFT | WPAD_BUTTON_RIGHT | WPAD_BUTTON_UP | WPAD_BUTTON_DOWN))) { fol_ensure_visible(); if (in_ptr.virt) in_ptr.valid = 0; }
                if ((d & WPAD_BUTTON_A) && !in_ptr.valid) {
                    if (fsel < nl) { kstream_t c = fol_live.v[fsel]; open_channel(&c, c.slug); }
                    else { char sl[48]; snprintf(sl, sizeof(sl), "%s", fol_off[fsel - nl].slug); open_channel(NULL, sl); }
                    continue;
                }
            }
            if (d & WPAD_BUTTON_2) load_follows();
            if (d & WPAD_BUTTON_B) go_home();
        } else if (screen == SCR_CLIPS) {
            int per = clip_per_page(), np = clips.n ? (clips.n + per - 1) / per : 1, pg = clip_sel / per, cols = clip_cols();
            if (cl_act == 1 && cl_arg >= 0 && cl_arg < clips.n) { clip_sel = cl_arg; start_clip(cl_arg); continue; }
            if (cl_act == 2 || (d & WPAD_BUTTON_2)) { clip_period = (clip_period + 1) % 4; load_clips(1); continue; }
            if (cl_act == 5 || (d & WPAD_BUTTON_B)) { screen = SCR_CHAN; continue; }
            if ((cl_act == 3 || minus_go) && pg > 0) clip_sel = (pg - 1) * per;
            if ((cl_act == 4 || plus_go) && pg < np - 1) clip_sel = (pg + 1) * per;
            if (clips.n) {
                int os = clip_sel;
                if (d & WPAD_BUTTON_LEFT)  clip_sel = clip_sel > 0 ? clip_sel - 1 : 0;
                if (d & WPAD_BUTTON_RIGHT) clip_sel = clip_sel < clips.n - 1 ? clip_sel + 1 : clip_sel;
                if (d & WPAD_BUTTON_UP)    clip_sel = clip_sel >= cols ? clip_sel - cols : clip_sel;
                if (d & WPAD_BUTTON_DOWN)  clip_sel = clip_sel + cols < clips.n ? clip_sel + cols : clips.n - 1;
                if (os != clip_sel && in_ptr.virt) in_ptr.valid = 0;
                if ((d & WPAD_BUTTON_A) && !in_ptr.valid) { start_clip(clip_sel); continue; }
            }
        } else if (screen == SCR_CHAN) {
            int nv=nvods<4?nvods:4,minb=chan.live>0?0:1;
            if((d&(WPAD_BUTTON_UP|WPAD_BUTTON_DOWN|WPAD_BUTTON_LEFT|WPAD_BUTTON_RIGHT))&&in_ptr.virt)in_ptr.valid=0;
            /* orden: botones 0..5, Clips (CF_CLIPS), videos 6.. */
            if(d&WPAD_BUTTON_UP){if(chan_focus==CF_CLIPS)chan_focus=5;else if(chan_focus>=6)chan_focus=CF_CLIPS;else chan_focus=chan_focus>minb?chan_focus-1:minb;}
            else if(d&WPAD_BUTTON_DOWN){if(chan_focus==5)chan_focus=CF_CLIPS;else if(chan_focus==CF_CLIPS){if(nv)chan_focus=6;}else if(chan_focus<5)chan_focus++;}
            if((d&WPAD_BUTTON_LEFT)&&chan_focus>=6&&chan_focus!=CF_CLIPS)chan_focus=chan_focus>6?chan_focus-1:CF_CLIPS;
            if((d&WPAD_BUTTON_RIGHT)&&nv&&chan_focus!=CF_CLIPS)chan_focus=chan_focus<6?6:(chan_focus<5+nv?chan_focus+1:chan_focus);
            else if((d&WPAD_BUTTON_RIGHT)&&nv&&chan_focus==CF_CLIPS)chan_focus=6;
            if(!c_act&&(d&WPAD_BUTTON_A)&&!in_ptr.valid){static const int actions[]={1,6,7,2,3,4};if(chan_focus==CF_CLIPS)c_act=8;else if(chan_focus<6)c_act=actions[chan_focus];else{c_act=5;c_arg=chan_focus-6;}}
            if(c_act==8||minus_go){load_clips(0);continue;}
            if(c_act==6||c_act==7){chat_stop();social_screen(chan.slug,c_act==7);thumbs_pause(0);continue;}
            if (c_act == 1 && chan.live > 0) { start_watch(); continue; }
            if (c_act == 2) { k_chat_on = !k_chat_on; cfg_save(); }
            if (c_act == 3) { if (k_server[0]) { k_play_mode = (k_play_mode + 1) % PM_N; cfg_save(); } else ui_toast(T("Configur\xc3\xa1 un servidor companion para elegir el modo.")); }
            if (c_act == 5) { start_vod(c_arg); continue; }
            if (c_act == 4 || (d & WPAD_BUTTON_B)) { screen = prev_screen == SCR_SEARCH ? SCR_SEARCH : (prev_screen == SCR_BROWSE ? SCR_BROWSE : (prev_screen == SCR_FOLLOW ? SCR_FOLLOW : SCR_HOME)); continue; }
            if (d & WPAD_BUTTON_2) { kstream_t c = chan; open_channel(&c, c.slug); }
        }
    }
    /* HOME / Salir: primero se muestra T("Saliendo...") (antes se detenia todo antes de dibujar y, con las
     * miniaturas de Categorias bajando, el cierre podia quedar colgado con el cuadro a medias); despues se
     * cortan los pedidos de red, se frenan los hilos de miniaturas y la pantalla se deja en negro. */
    if (home_exit_mode() == HOME_EXIT_RESET) { soft_reset(); goto restart; }
    u64 ex_t0 = gettime();
    dlog("salida: pedida (video %d)", playing);
    gfx_clear(C_BG);
    ui_logo(SCR_W / 2 - 24, 180, 48);
    gfx_text_c(&font_bold, SCR_W / 2, 250, T("Saliendo..."), C_DIM);
    gfx_present();
    int to_menu = 0, to_hbc = 0;
    if (home_exit_mode() == HOME_EXIT_MENU) {
        /* sin menu de la Wii instalado (Dolphin) SYS_RETURNTOMENU falla y deja todo a medio cerrar: ahi se sale como siempre */
        const volatile u32 *stub = (const volatile u32 *)0x80001800;
        u32 tmd = 0;
        int hbc = stub[1] == 0x53545542 || stub[2] == 0x53545542, es = ES_GetStoredTMDSize(0x0000000100000002ULL, &tmd);
        to_menu = hbc && es >= 0 && tmd > 0;
        dlog("salida: menu de la Wii (stub %d, es %d, tmd %u) -> %s", hbc, es, (unsigned)tmd, to_menu ? "directo" : "exit");
    } else if (home_exit_mode() == HOME_EXIT_HBC) {
        to_hbc = 1;
        dlog("salida: Homebrew Channel");
    }
    guard_exiting();            /* v1.6: si la salida no termina en 6 s, el vigilante sale por la fuerza */
    thumbs_quiesce();           /* r19: ninguna descarga nueva despues del corte de sockets */
    guard_kill_socks(LWP_THREAD_NULL);
    u32 ex_a = (u32)ticks_to_millisecs(gettime() - ex_t0);
    /* r19: primero el video (antes iba despues del chat): con el decodificador corriendo, el hilo del chat (prioridad 44) casi no
       tenia CPU para ver que tenia que terminar y chat_stop esperaba hasta ~1 s */
    wii_fx_shutdown();
    tp_shutdown(); playing = 0;     /* v1.6: parada acotada del video (el join sin limite podia colgar la salida) */
    u32 ex_b = (u32)ticks_to_millisecs(gettime() - ex_t0);
    poll_stop(); chat_stop();
    u32 ex_c = (u32)ticks_to_millisecs(gettime() - ex_t0);
    thumbs_shutdown();
    ASND_End();
    dlog("salida (%u ms: pantalla %u, video %u, chat/encuestas %u, miniaturas %u)", (u32)ticks_to_millisecs(gettime() - ex_t0), ex_a, ex_b - ex_a, ex_c - ex_b, (u32)ticks_to_millisecs(gettime() - ex_t0) - ex_c);
    input_shutdown();
    dlog("salida: entrada apagada a los %u ms", (u32)ticks_to_millisecs(gettime() - ex_t0));
    dlog_close();
    if (atlog) { fclose(atlog); atlog = NULL; }
    if (fat_ok) { fatUnmount("sd:"); fatUnmount("usb:"); }   /* v1.6: vaciar la cache FAT antes de volver */
    gfx_black_now();
    hw_shutdown();
    /* v1.8.3: "Menu de Wii" va al menu de la Wii tambien desde el Homebrew Channel (hay stub en 0x80001800: se llama directo).
     * En el canal (WAD, sin stub) exit() ya hace SYS_RETURNTOMENU. Ajustes > Salir si vuelve al Homebrew Channel. */
    if (to_menu) SYS_ResetSystem(SYS_RETURNTOMENU, 0, 0);
    /* v1.8.5: "Homebrew Channel" del menu HOME. Si la app la abrio el Homebrew Channel, el stub de recarga esta en
     * 0x80001800 y exit(0) vuelve a ese mismo Homebrew Channel (igual que libogc en __syscall_exit: "STUB" en
     * 0x80001804 y "HAXX" en 0x80001808, o corrido 4 bytes: "STUB" en 0x80001808 y "HAXX" en 0x8000180C).
     * Desde el canal (WAD) no hay stub: se abre el Homebrew Channel instalado, probando sus Title ID conocidos. */
    if (to_hbc && !hbc_stub_present()) {
        static const u64 hbc_ids[] = { 0x000100014C554C5AULL, 0x000100014F484243ULL, 0x000100014A4F4449ULL, 0x0001000148415858ULL };   /* LULZ, OHBC, JODI, HAXX */
        s32 e = WII_Initialize();
        for (unsigned i = 0; e >= 0 && i < sizeof hbc_ids / sizeof hbc_ids[0]; i++)
            WII_LaunchTitle(hbc_ids[i]);    /* si sale bien no vuelve */
        /* no hay Homebrew Channel instalado: al menu de la Wii. Sin stub, exit() ya vuelve al menu de la Wii, igual que
         * "Menu de Wii" cuando no se puede llamar directo (sin menu de la Wii instalado, p. ej. Dolphin, la llamada directa falla). */
        u32 tmd = 0;
        if (ES_GetStoredTMDSize(0x0000000100000002ULL, &tmd) >= 0 && tmd > 0) SYS_ResetSystem(SYS_RETURNTOMENU, 0, 0);
    }
    return 0;
}
