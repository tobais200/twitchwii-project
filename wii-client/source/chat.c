/*
 * chat.c - TwitchWii: chat de SOLO LECTURA mientras se mira un directo.
 * El servidor companion se conecta al IRC de Twitch como usuario anonimo ("justinfan")
 * y la Wii le pide los mensajes nuevos cada ~1,5 s (GET /wii/chat/<canal>?since=N)
 * desde un hilo de baja prioridad. No se puede escribir (no hay login).
 */
#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <gccore.h>
#include <ogc/lwp.h>
#include <ogc/mutex.h>
#include <unistd.h>
#include <ogc/lwp_watchdog.h>
#include <curl/curl.h>
#include "tv.h"
#include "guard.h"
#include "dlog.h"
#include "mem2.h"
#include "emote_text.h"

#define NMSG 24
static tchat_t ring[NMSG] TW_MEM2_BSS("chat_ring");   /* ~54 KB: en MEM2, no en MEM1 */
static int head = 0, count = 0;
static volatile int gen = 0, run = 0;
static char login[48];
static char authpass[2048],authnick[64],outgoing[351],outgoing_tag[2048] TW_MEM2_BSS("chat_otag");
static volatile int authenticated,write_ready;static int rejected;static u64 last_send;
static char status[96] = "";
static volatile int connected;
static mutex_t mtx;
static int mtx_ok = 0;
static lwp_t th = LWP_THREAD_NULL;

static u32 parse_color(const char *c) {
    if (c[0] != '#' || strlen(c) < 7) return 0;
    u32 v = (u32)strtoul(c + 1, NULL, 16) & 0xFFFFFF;
    /* colores muy oscuros: aclarar para que se lean sobre el fondo negro (como hace Twitch) */
    int r = v >> 16, g = (v >> 8) & 255, b = v & 255;
    if (r * 3 + g * 6 + b < 600) v = gfx_mix(v, 0xFFFFFF, 110);
    return v;
}

int emote_url(const char *id, char *out, int cap) {
    if (!id || !id[0] || strlen(id) > 47) return 0;
    snprintf(out, cap, "https://static-cdn.jtvnw.net/emoticons/v2/%s/static/dark/1.0", id);   /* static = primer cuadro, 28 px */
    return 1;
}
static void push_e(const char *name, const char *text, u32 color, int sys, const char *emotes) {
    LWP_MutexLock(mtx);
    tchat_t *m = &ring[(head + count) % NMSG];
    if (count == NMSG) { head = (head + 1) % NMSG; m = &ring[(head + count - 1) % NMSG]; }
    else count++;
    snprintf(m->name, sizeof(m->name), "%s", name);
    emote_copy_text(m->text, sizeof(m->text), text);
    m->sys = sys; emote_tag_parse(m, emotes);
    if (!sys) emote_unwrap_msg(m);   /* "[emote:ID:NOMBRE]" -> "NOMBRE" (nunca se ve el codigo), tambien junto a emotes reales del tag */
    m->color = color ? color : 0x9146FF;
    m->sys = sys;
    gen++;
    LWP_MutexUnlock(mtx);
}
static void push(const char *name, const char *text, u32 color, int sys) { push_e(name, text, color, sys, NULL); }

#include "irc_direct.inc"

static void *chat_thread(void *a) {
    (void)a;
    long long since = 0;
    char url[256];
    while (run) {
        sh_resp_t r;
        snprintf(url, sizeof(url), "%s/wii/chat/%s?since=%lld&limit=12", k_server, login, since);
        sh_request("GET", url, NULL, NULL, NULL, &r);
        if (!run) { sh_resp_free(&r); break; }
        if (r.res == 0 && r.code == 200 && r.data) {
            const char *d = jws(r.data), *arr = jget(d, "messages"), *e;
            char st[64] = "";
            const char *sv = jget(d, "status");
            if (sv) jstr(sv, st, sizeof(st));
            /* The companion server reports its IRC state in Spanish: show the known ones translated. */
            if (!strncmp(st, "conectando", 10)) { connected=0; connected=0; snprintf(status, sizeof(status), "%s", T("Conectando...")); }
            else if (!strncmp(st, "conectado", 9)) { connected=1; snprintf(status, sizeof(status), "%s", T("Conectado")); }
            else { connected=0; snprintf(status, sizeof(status), "%s", st); }
            for (e = arr ? jarr_first(arr) : NULL; e; e = jarr_next(e)) {
                char nm[28] = "", tx[CHAT_TEXT_MAX] = "", co[12] = "";
                const char *v;
                if ((v = jget(e, "id"))) { long long id = jnum(v); if (id > since) since = id; }
                if ((v = jget(e, "name")) && !jis_null(v)) jstr(v, nm, sizeof(nm));
                if ((v = jget(e, "text")) && !jis_null(v)) jstr(v, tx, sizeof(tx));
                if ((v = jget(e, "color")) && !jis_null(v)) jstr(v, co, sizeof(co));
                v = jget(e, "sys");
                push(nm, tx, parse_color(co), v && *jws(v) == 't');
            }
        } else { connected=0; snprintf(status, sizeof(status), T("sin respuesta del servidor")); }
        sh_resp_free(&r);
        int i;
        for (i = 0; i < 15 && run; i++) usleep(100 * 1000);
    }
    return NULL;
}

/* el hilo principal nunca espera sin limite al hilo del chat (ver guard.c). A los 1,5 s se le
 * cortan los sockets; a los 4 s se lo abandona (zombi) y el chat nuevo arranca cuando termine. */
static volatile int th_done = 1; static lwp_t th_zombie = LWP_THREAD_NULL;
static int pending_start, pending_kind; static char pending_who[48];
static void *(*th_body)(void *);
static void *th_wrap(void *a) { th_body(a); th_done = 1; return NULL; }
static int reap(void) { if (th_zombie == LWP_THREAD_NULL) return 1; if (!th_done) return 0; LWP_JoinThread(th_zombie, NULL); th_zombie = LWP_THREAD_NULL; dlog("chat: el hilo abandonado termino"); return 1; }
void chat_stop(void) {
    pending_start = 0;
    if (th != LWP_THREAD_NULL) {
        run = 0; u64 t0 = gettime(); int killed = 0; guard_where("chat_stop");
        LWP_SetThreadPriority(th, 60);   /* r19: el hilo (44) ve run = 0 enseguida aunque el video o las miniaturas sigan con la CPU (la salida esperaba hasta ~1 s) */
        while (!th_done) {
            u32 ms = ticks_to_millisecs(gettime() - t0);
            if (ms > 1500 && !killed) { killed = 1; int n = guard_kill_socks(th); dlog("chat: el hilo no termina en 1,5 s; corto %d socket(s)", n); }
            if (ms > 4000) { dlog("chat: hilo trabado; no se lo espera (zombi)"); th_zombie = th; break; }
            guard_beat(); usleep(10000);
        }
        if (th_zombie != th) LWP_JoinThread(th, NULL);
        th = LWP_THREAD_NULL;
    }
    write_ready=0;outgoing[0]=0;rejected=0;memset(authpass,0,sizeof(authpass));authenticated=0;connected=0;
}

void chat_start(const char *who) {
    chat_stop();
    if (!mtx_ok) { LWP_MutexInit(&mtx, false); mtx_ok = 1; }
    if (!reap()) { snprintf(pending_who, sizeof(pending_who), "%s", who); pending_start = 1; pending_kind = 0; snprintf(status, sizeof(status), T("Chat: cerrando la conexión anterior...")); connected=0; return; }
    LWP_MutexLock(mtx); head = count = 0; gen++; LWP_MutexUnlock(mtx);
    snprintf(login, sizeof(login), "%s", who);
    authenticated=auth_irc_snapshot(authpass,sizeof(authpass),authnick,sizeof(authnick));
    snprintf(status, sizeof(status), "%s", T("Conectando..."));
    run = 1;
    th_body = k_server[0] && !authenticated ? chat_thread : direct_thread; th_done = 0;
    if (LWP_CreateThread(&th, th_wrap, NULL, NULL, 160 * 1024, 44) < 0) { th = LWP_THREAD_NULL; run = 0; th_done = 1; }
}


/* ================================================================== v1.6: repeticion del chat de un VOD
 * Los comentarios originales del directo se piden por GraphQL (VideoCommentsByOffsetOrCursor: video.comments con
 * contentOffsetSeconds la primera vez y con cursor despues) con el client-id de la app de TV (acepta cursor). Un hilo
 * baja ventanas de ~13 s por delante de la reproduccion (hasta ~30 s) a una cola en MEM2 (RB_N mensajes) y vuelca al
 * anillo del chat los que ya "pasaron" segun tp_position(): sigue pausas (la posicion no avanza) y saltos (si la
 * posicion va para atras o salta mas alla de lo bajado, se vacia el chat y se vuelve a pedir desde ~12 s antes). */
typedef struct { double off; tchat_t m; } rmsg_t;
#define RB_N 256
static rmsg_t *rb = NULL;
static int rb_h = 0, rb_n = 0;
static void push_t(const tchat_t *src) {
    LWP_MutexLock(mtx);
    tchat_t *m = &ring[(head + count) % NMSG];
    if (count == NMSG) { head = (head + 1) % NMSG; m = &ring[(head + count - 1) % NMSG]; }
    else count++;
    *m = *src;
    gen++;
    LWP_MutexUnlock(mtx);
}
static void rp_clear(void) { LWP_MutexLock(mtx); head = count = 0; gen++; LWP_MutexUnlock(mtx); }
static void rp_status(int ok, const char *s) { connected = ok; snprintf(status, sizeof(status), "%s", s); }
static const char *rp_hdr[] = { "Client-Id: ue6666qo983tsx6so1t0vnawi233wa", "Content-Type: text/plain;charset=UTF-8", NULL };
#define RP_FIELDS "edges{cursor node{contentOffsetSeconds commenter{displayName login} message{userColor fragments{text emote{emoteID}}}}} pageInfo{hasNextPage}"
/* devuelve: >=0 cantidad de mensajes agregados, -1 error de red/HTTP, -2 sin datos (video o comentarios inexistentes) */
static int rp_fetch(const char *vod, int off, const char *cursor, int *hasnext, char *lastcur, int cursz, double *lastoff) {
    static char body[900];
    sh_resp_t r; int added = 0, nedges = 0;
    if (cursor[0]) snprintf(body, sizeof body, "{\"query\":\"query($v:ID!,$c:Cursor){video(id:$v){comments(after:$c){" RP_FIELDS "}}}\",\"variables\":{\"v\":\"%s\",\"c\":\"%s\"}}", vod, cursor);
    else snprintf(body, sizeof body, "{\"query\":\"query($v:ID!,$o:Int){video(id:$v){comments(contentOffsetSeconds:$o){" RP_FIELDS "}}}\",\"variables\":{\"v\":\"%s\",\"o\":%d}}", vod, off);
    *hasnext = 0;
    sh_request("POST", "https://gql.twitch.tv/gql", rp_hdr, body, NULL, &r);
    if (!(r.res == 0 && r.code == 200 && r.data)) { sh_resp_free(&r); return -1; }
    const char *d = jget(jws(r.data), "data"), *v = d ? jget(d, "video") : NULL, *c = (v && !jis_null(v)) ? jget(v, "comments") : NULL;
    if (!c || jis_null(c)) { sh_resp_free(&r); return -2; }
    const char *pi = jget(c, "pageInfo"), *hn = pi ? jget(pi, "hasNextPage") : NULL;
    *hasnext = hn && *jws(hn) == 't';
    const char *arr = jget(c, "edges"), *e;
    for (e = arr ? jarr_first(arr) : NULL; e; e = jarr_next(e)) {
        const char *node = jget(e, "node"), *x;
        if (!node || jis_null(node)) continue;
        nedges++;
        if ((x = jget(e, "cursor")) && !jis_null(x)) jstr(x, lastcur, cursz);
        double off = (x = jget(node, "contentOffsetSeconds")) ? (double)jnum(x) : 0;
        *lastoff = off;
        if (rb_n >= RB_N) continue;
        rmsg_t *q = &rb[(rb_h + rb_n) % RB_N];
        memset(&q->m, 0, sizeof q->m);
        q->off = off;
        const char *cm = jget(node, "commenter"), *ms = jget(node, "message");
        if (cm && !jis_null(cm)) { if ((x = jget(cm, "displayName")) && !jis_null(x)) jstr(x, q->m.name, sizeof q->m.name); if (!q->m.name[0] && (x = jget(cm, "login")) && !jis_null(x)) jstr(x, q->m.name, sizeof q->m.name); }
        if (!q->m.name[0]) snprintf(q->m.name, sizeof q->m.name, "?");
        char col[12] = "";
        if (ms && !jis_null(ms)) {
            if ((x = jget(ms, "userColor")) && !jis_null(x)) jstr(x, col, sizeof col);
            const char *fr = jget(ms, "fragments"), *f; int tl = 0;
            for (f = fr ? jarr_first(fr) : NULL; f; f = jarr_next(f)) {
                char ft[CHAT_TEXT_MAX] = ""; const char *t = jget(f, "text"), *em = jget(f, "emote");
                if (t && !jis_null(t)) jstr(t, ft, sizeof ft);
                int fl = strlen(ft);
                if (tl + fl >= (int)sizeof q->m.text) { fl = sizeof q->m.text - 1 - tl; while (fl > 0 && (ft[fl] & 0xC0) == 0x80) fl--; ft[fl] = 0; }
                memcpy(q->m.text + tl, ft, fl); q->m.text[tl + fl] = 0;
                if (em && !jis_null(em) && fl > 0 && fl < 64 && !strchr(ft, ' ')) {
                    char id[48] = ""; const char *ei = jget(em, "emoteID");
                    if (ei && !jis_null(ei)) jstr(ei, id, sizeof id);
                    emote_span_add(&q->m, tl, tl + fl, id);   /* si no entra (tope de emotes/ids) queda como texto con su nombre */
                }
                tl += fl;
                if (tl >= (int)sizeof q->m.text - 1) break;
            }
        }
        q->m.color = parse_color(col); if (!q->m.color) q->m.color = 0x9146FF;
        q->m.sys = 0;
        if (q->m.text[0]) { rb_n++; added++; }
    }
    sh_resp_free(&r);
    if (!nedges) *hasnext = 0;
    return added;
}
static char rp_vod[24];
static void *replay_thread(void *a) {
    (void)a;
    char cursor[300] = "", lastcur[300] = "";
    int more = 1, reset = 1, got_any = 0, start = 0, empty = 0;
    double fetched_to = 0, disp = 0, lastoff = 0;
    u64 retry_t = 0;
    rp_status(0, T("Cargando el chat del video..."));
    while (run) {
        double pos = tp_chat_position(); if (pos < 0) pos = 0;
#ifdef HOME_DEMO
        { static u64 lt = 0; if (!lt || ticks_to_millisecs(gettime() - lt) >= 2000) { lt = gettime(); dlog("chat replay: posicion usada %.1f s | reloj de audio %.1f s", pos, tp_position()); } }
#endif
        if (!reset && !empty && (pos < disp - 1.5 || (more && pos > (fetched_to > disp ? fetched_to : disp) + 25))) { reset = 1; dlog("chat replay: salto a %.0f s (antes %.0f, bajado hasta %.0f)", pos, disp, fetched_to); }
        if (reset) {
            rp_clear(); rb_h = rb_n = 0; cursor[0] = 0; more = 1; empty = 0;
            start = (int)pos - 12; if (start < 0) start = 0;
            fetched_to = start; reset = 0; retry_t = 0;
            if (!got_any) rp_status(0, T("Cargando el chat del video..."));
        }
        if (!empty && more && rb_n < RB_N - 120 && fetched_to < pos + 30 && (!retry_t || ticks_to_millisecs(gettime() - retry_t) >= 3000)) {
            int hn = 0; lastcur[0] = 0;
            int r = rp_fetch(rp_vod, start, cursor, &hn, lastcur, sizeof lastcur, &lastoff);
            if (!run) break;
            if (r == -1) { retry_t = gettime(); if (!got_any) rp_status(0, T("No se pudo cargar el chat del video.")); }
            else if (r == -2) { empty = 1; more = 0; rp_status(0, T("Este video no tiene chat disponible.")); dlog("chat replay: sin datos (video %s)", rp_vod); }
            else {
                retry_t = 0;
                if (r > 0) { got_any = 1; rp_status(1, ""); fetched_to = lastoff; }
                else if (!hn && !got_any && !cursor[0]) { empty = 1; more = 0; rp_status(0, T("Este video no tiene chat disponible.")); dlog("chat replay: el video %s no tiene comentarios", rp_vod); }
                more = hn && lastcur[0];
                if (more) snprintf(cursor, sizeof cursor, "%s", lastcur);
                dlog("chat replay: +%d mensajes hasta %.0f s (cola %d, posicion %.0f, mas=%d)", r, fetched_to, rb_n, pos, more);
            }
        }
        while (rb_n && rb[rb_h].off <= pos) { push_t(&rb[rb_h].m); rb_h = (rb_h + 1) % RB_N; rb_n--; }
        disp = pos;
        for (int i = 0; i < 2 && run; i++) usleep(100 * 1000);
    }
    return NULL;
}
void chat_replay_start(const char *vod) {
    chat_stop();
    if (!mtx_ok) { LWP_MutexInit(&mtx, false); mtx_ok = 1; }
    if (!reap()) { snprintf(pending_who, sizeof(pending_who), "%s", vod); pending_start = 1; pending_kind = 1; rp_status(0, T("Cargando el chat del video...")); return; }
    if (!rb) rb = twitchwii_mem2_alloc(RB_N * sizeof(rmsg_t), 32);
    if (!rb) { rp_status(0, T("No se pudo cargar el chat del video.")); return; }
    LWP_MutexLock(mtx); head = count = 0; gen++; LWP_MutexUnlock(mtx);
    snprintf(rp_vod, sizeof rp_vod, "%s", vod);
    rp_status(0, T("Cargando el chat del video..."));
    rb_h = rb_n = 0; pending_kind = 0;
    run = 1; th_body = replay_thread; th_done = 0;
    if (LWP_CreateThread(&th, th_wrap, NULL, NULL, 160 * 1024, 44) < 0) { th = LWP_THREAD_NULL; run = 0; th_done = 1; }
    else dlog("chat replay: video %s", rp_vod);
}

int chat_gen(void) { return gen; }
const char *chat_status(void) { return status; }
int chat_connected(void) { return connected; }

void chat_each_emote(void (*cb)(const char *id, const char *name)) {
    if (!mtx_ok) return;
    LWP_MutexLock(mtx);
    for (int i = count - 1; i >= 0; i--) {
        const tchat_t *m = &ring[(head + i) % NMSG]; int tl = (int)strlen(m->text);
        for (int k = 0; k < m->ne; k++) {
            char nm[40]; int L = m->elen[k];
            if (L <= 0 || L >= 40 || m->eat[k] + L > tl) continue;
            memcpy(nm, m->text + m->eat[k], L); nm[L] = 0;
            cb(CHAT_EID(m, k), nm);
        }
    }
    LWP_MutexUnlock(mtx);
}
int chat_get(tchat_t *out, int max) {
    int i, n;
    if (pending_start && th_done && th == LWP_THREAD_NULL) { char w[48]; snprintf(w, sizeof w, "%s", pending_who); pending_start = 0; if (pending_kind) chat_replay_start(w); else chat_start(w); }
    if (!mtx_ok) return 0;
    LWP_MutexLock(mtx);
    n = count < max ? count : max;
    for (i = 0; i < n; i++) out[i] = ring[(head + count - n + i) % NMSG];
    LWP_MutexUnlock(mtx);
    return n;
}

/* The UI only enqueues; the IRC worker is the sole socket owner/writer. */
/* tag = rangos de emotes calculados en la Wii (formato del tag IRC "emotes").
 * Twitch no devuelve por IRC el mensaje propio, asi que el eco local se dibuja con esto. */
int chat_send_text_e(const char *text, const char *tag) {
 if(!mtx_ok||!auth_message_valid(text))return 0;
#ifdef SEND_DRYRUN
 /* no se envia nada; se guarda la linea IRC que se mandaria */
 {FILE*f=fopen("sd:/twitchwii-test/dryrun-payload.txt","a");if(f){fprintf(f,"PRIVMSG #%s :%s\n",login,text);fclose(f);}push_e(authnick[0]?authnick:"yo",text,C_ACCENT,0,tag);return 1;}
#endif
 LWP_MutexLock(mtx);int ok=run&&authenticated&&write_ready&&!outgoing[0]&&(!last_send||ticks_to_millisecs(gettime()-last_send)>=2000);
 if(ok){snprintf(outgoing,sizeof(outgoing),"%s",text);snprintf(outgoing_tag,sizeof(outgoing_tag),"%s",tag?tag:"");last_send=gettime();}LWP_MutexUnlock(mtx);return ok;
}
int chat_send_text(const char *text) { return chat_send_text_e(text, NULL); }
void chat_local_echo_e(const char *name,const char *text,const char *tag){if(mtx_ok)push_e(name,text,C_ACCENT,0,tag);}
void chat_local_echo(const char *name,const char *text){if(mtx_ok)push(name,text,C_ACCENT,0);}

int chat_auth_rejected(void){if(!mtx_ok)return 0;LWP_MutexLock(mtx);int r=rejected;LWP_MutexUnlock(mtx);return r;}

#ifdef AUTOTEST_SOAK
static const char *soak_id[]={"emotesv2_004b58fc8f3b41f7b48a4c06aeff1540","emotesv2_0b84aba793f74b429b5f4c0375f1c8cb","emotesv2_155841205da744199051303d7421a19e","emotesv2_2ac70f7402324cd0926246c9d8a37ba2","emotesv2_3a5b59f49ec2433bb76a0071ec4997bb","emotesv2_408f173c2508459c9055bc9d6addd166","emotesv2_49ae8b88111a4b34826575368091fc56","emotesv2_507e418dc024418eacfb92751d345ea7","emotesv2_584a7f8bd36046b1ad96eb2d7ab8a5e8","emotesv2_64820eca5e6444479e04e77c1356bca4","emotesv2_695dc2c4d953441ab37a510befd00194","emotesv2_6a06e06a83a3442cb3784528d5d7c674","emotesv2_7573eea6f0e74d91a42d22077b017a03","emotesv2_9de08b0452e24e3a9c4e75c7b5adf263","emotesv2_c13937fb5d0341ee9fb0b7da1a6ad13b","emotesv2_c2f18c53b60f4ab6a3141d52f5c741fd","emotesv2_d210039682c6418086b5194ca24e70bd","emotesv2_d9dc5705d728493ebf3f0ae0be3fc578","emotesv2_e2fe99e21a5a4e8891c5d16bc893a4be","emotesv2_e3d80f41d5d8441d94f83b549ef68706","emotesv2_f95ba7ced8bc4c19886ceafc3294c1f7"};
static const char *soak_tok[]={"ohneDrilla","ohneRIP","ohneLamonting","kaicSturdyy","xqcSlam","kaicNaenae","ohnePIXEL","kaicWAVE","ohneCool","ohneWAS","ohneExplode","kaicFireMGM","kaicGimmiegold","ohneGABE","xqcDitch","xqcCursed","xqcSus","xqcCheer","ohneJeepers","ohneVas","ohnePls"};
/* 3 emotes (animados casi todos) por mensaje, rotando por la lista */
void chat_test_soak(int k){char t[400],tag[600];int n=sizeof(soak_id)/sizeof(soak_id[0]),p=0,q=0;if(!mtx_ok)return;
 p=snprintf(t,sizeof t,"soak%d ",k%10);
 for(int j=0;j<3;j++){int e=(k*3+j)%n,L=strlen(soak_tok[e]);q+=snprintf(tag+q,sizeof tag-q,"%s%s:%d-%d",j?"/":"",soak_id[e],p,p+L-1);p+=snprintf(t+p,sizeof t-p,"%s ",soak_tok[e]);}
 snprintf(t+p,sizeof t-p,"Kappa");q+=snprintf(tag+q,sizeof tag-q,"/25:%d-%d",p,p+4);
 push_e("Soak",t,0x53FC18,0,tag);}
#endif
#ifdef AUTOTEST_EMOTES
/* v1.9: mensajes con MUCHOS emotes (ids clasicos de Twitch): 12 distintos, 32 con repetidos y 70 (mas que el tope de 64) */
static void chat_test_many(void){
 static const char *nm[]={"Kappa","LUL","PogChamp","Kreygasm","4Head","BibleThump","SwiftRage","DansGame","FailFish","ResidentSleeper","TriHard","SeemsGood"};
 static const char *id[]={"25","425618","305954156","41","354","86","34","33","360","245","120232","64138"};
 static const int cnt[]={70,12,32};static const char *who[]={"Setenta","Doce","Treintaydos"};
 for(int c=0;c<3;c++){char t[CHAT_TEXT_MAX],tag[2048];int p=0,q=0,pos[80],who_[80],n=0;
  for(int i=0;i<cnt[c]&&p<480;i++){int k=c==0?i%2:c==1?i:(i*5)%12;pos[n]=p;who_[n++]=k;p+=snprintf(t+p,sizeof t-p,"%s ",nm[k]);}
  t[p-1]=0;
  for(int k=0;k<12;k++){int first=1;   /* agrupado por id, como el tag IRC */
   for(int i=0;i<n;i++)if(who_[i]==k){
    if(first)q+=snprintf(tag+q,sizeof tag-q,"%s%s:",q?"/":"",id[k]);else q+=snprintf(tag+q,sizeof tag-q,",");
    q+=snprintf(tag+q,sizeof tag-q,"%d-%d",pos[i],pos[i]+(int)strlen(nm[k])-1);first=0;}}
  push_e(who[c],t,0x53FC18,0,tag);}}
void chat_test_inject(void){if(!mtx_ok)return;
 static int many=0;if(many++%6==0)chat_test_many();   /* cada 6 llamadas (~18 s): se alcanza a ver en pantalla */
 /* "Kappa hola LUL animado PogChamp y un texto largo para probar el corte de linea Kappa" */
 push_e("PruebaEmotes","Kappa hola LUL animado catJAM y un texto largo para probar el corte de linea Kappa",0x53FC18,0,"25:0-4,77-81/425618:11-13/emotesv2_dcd06b30a5c24f6eb871e8f5edbd44f7:23-28");
 push_e("Otro","\xc3\xa1\xc3\xa9 Kappa Kappa",0xFF7A00,0,"25:3-7,9-13");}
#endif
