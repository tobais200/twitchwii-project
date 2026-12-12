/* points.c - v1.8: puntos del canal y cofre de bonificacion (boton manual, nunca automatico).
 *
 * Mismos encabezados que el resto de TwitchWii con la sesion del cliente de TV: Authorization: OAuth,
 * Client-Id del cliente de TV y JSON. Probado con una cuenta real (dic. 2026): la consulta del saldo responde
 * normal y ClaimCommunityPoints contesta con errores del dominio (NOT_FOUND), sin pedir Client-Integrity.
 *
 * Los pedidos van en un hilo propio con prioridad 60 (por encima del decodificador de video, pr_vid 52, y por
 * debajo del bucle principal, 64: la leccion del login de v1.7). Cada pedido tiene un limite duro monotono de
 * 10 s ademas del de curl, se puede cortar (cancel + guard_kill_socks del hilo) y la UI nunca lo espera. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <ctype.h>
#include <curl/curl.h>
#ifdef POINTS_HOST_TEST
#include <pthread.h>
#include <time.h>
#include "points_test_shim.h"
#else
#include <gccore.h>
#include <ogc/lwp.h>
#include <ogc/lwp_watchdog.h>
#include "tv.h"
#include "auth.h"
#include "guard.h"
#include "dlog.h"
#endif
#include "points.h"

#ifndef POINTS_GQL_URL
#define POINTS_GQL_URL "https://gql.twitch.tv/gql"
#endif
#define CLAIM_HASH "46aaeebe02c99afdf4fc97c7c0cba964124bf6b0af229395f1f6d1feed05b3d0"
#define PTS_PRIO 60
#define PTS_REQ_MS 10000                 /* limite duro de cada pedido (igual que CURLOPT_TIMEOUT) */
#define PTS_STUCK_MS (PTS_REQ_MS + 3000)  /* ultimo recurso: se cortan los sockets del hilo */
#ifndef PTS_FIRST_MS
#define PTS_FIRST_MS 4000                /* primer pedido unos segundos despues de arrancar el directo */
#endif
#ifndef PTS_POLL_MS
#define PTS_POLL_MS 50000                /* despues, cada ~50 s */
#endif
#ifndef PTS_RETRY_MS
#define PTS_RETRY_MS 60000
#endif
#define PTS_AFTER_CLAIM_MS 1500

static uint64_t pts_millis(void) {
#ifdef POINTS_HOST_TEST
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return (uint64_t)t.tv_sec * 1000 + (uint64_t)(t.tv_nsec / 1000000);
#else
    return ticks_to_millisecs(gettime());
#endif
}

/* ---------------------------------------------------------------- partes puras */
static int login_ok(const char *s) {
    size_t n = s ? strlen(s) : 0; if (!n || n > 40) return 0;
    for (size_t i = 0; i < n; i++) if (!isalnum((unsigned char)s[i]) && s[i] != '_') return 0;
    return 1;
}
static int digits_ok(const char *s) {
    size_t n = s ? strlen(s) : 0; if (!n || n > 20) return 0;
    for (size_t i = 0; i < n; i++) if (!isdigit((unsigned char)s[i])) return 0;
    return 1;
}
static int claim_ok(const char *s) {
    size_t n = s ? strlen(s) : 0; if (!n || n > 60) return 0;
    for (size_t i = 0; i < n; i++) if (!isxdigit((unsigned char)s[i]) && s[i] != '-') return 0;
    return 1;
}
int points_body_context(const char *login, char *out, size_t cap) {
    if (!out || !cap) return 0;
    out[0] = 0;
    if (!login_ok(login)) return 0;
    int n = snprintf(out, cap, "{\"query\":\"query($l:String!){user(login:$l){id channel{self{communityPoints{balance availableClaim{id}}} communityPointsSettings{isEnabled}}}}\",\"variables\":{\"l\":\"%s\"}}", login);
    if (n <= 0 || (size_t)n >= cap) { out[0] = 0; return 0; }
    return 1;
}
int points_body_claim(const char *channel_id, const char *claim_id, char *out, size_t cap) {
    if (!out || !cap) return 0;
    out[0] = 0;
    if (!digits_ok(channel_id) || !claim_ok(claim_id)) return 0;
    int n = snprintf(out, cap, "{\"operationName\":\"ClaimCommunityPoints\",\"variables\":{\"input\":{\"channelID\":\"%s\",\"claimID\":\"%s\"}},\"extensions\":{\"persistedQuery\":{\"version\":1,\"sha256Hash\":\"" CLAIM_HASH "\"}}}", channel_id, claim_id);
    if (n <= 0 || (size_t)n >= cap) { out[0] = 0; return 0; }
    return 1;
}
/* un nivel del objeto, NULL si falta o es null */
static const char *obj(const char *o, const char *k) {
    if (!o) return NULL;
    o = jws(o); if (!o || *o != '{') return NULL;
    const char *v = jget(o, k);
    if (!v || jis_null(v)) return NULL;
    return jws(v);
}
static const char *first_doc(const char *json) {   /* respuesta suelta u en lote ([{...}]) */
    const char *p = json ? jws(json) : NULL;
    if (p && *p == '[') p = jarr_first(p);
    return p && *jws(p) == '{' ? jws(p) : NULL;
}
static int is_bool_true(const char *v) { return v && !strncmp(jws(v), "true", 4); }
int points_parse_context(const char *json, pts_ctx_t *o) {
    if (!o) return 0;
    memset(o, 0, sizeof(*o)); o->balance = -1;
    const char *d = obj(first_doc(json), "data");
    if (!d) return 0;
    const char *u = obj(d, "user");
    if (!u) return 1;                                /* el canal no existe: respuesta valida, sin puntos */
    o->found = 1;
    const char *id = obj(u, "id"); if (id && *id == '"') jstr(id, o->channel_id, sizeof(o->channel_id));
    if (!digits_ok(o->channel_id)) o->channel_id[0] = 0;
    const char *ch = obj(u, "channel");
    const char *st = obj(ch, "communityPointsSettings");
    o->enabled = st ? is_bool_true(obj(st, "isEnabled")) : 0;
    const char *cp = obj(obj(ch, "self"), "communityPoints");
    if (cp) {
        const char *b = obj(cp, "balance");
        if (b && (isdigit((unsigned char)*b) || *b == '-')) { o->has_self = 1; o->balance = (long)jnum(b); if (o->balance < 0) o->balance = 0; }
        const char *cid = obj(obj(cp, "availableClaim"), "id");
        if (cid && *cid == '"') jstr(cid, o->claim_id, sizeof(o->claim_id));
        if (!claim_ok(o->claim_id)) o->claim_id[0] = 0;
    }
    return 1;
}
int points_parse_claim(const char *json, long *earned, long *current, char *code, int codesz) {
    if (earned) *earned = -1;
    if (current) *current = -1;
    if (code && codesz) code[0] = 0;
    const char *doc = first_doc(json);
    if (!doc) return -1;
    const char *c = obj(obj(doc, "data"), "claimCommunityPoints");
    if (!c) {   /* errores de GraphQL (p. ej. "failed integrity check"): se muestran tal cual, cortos */
        const char *e = obj(doc, "errors");
        if (e && *e == '[') { const char *m = obj(jarr_first(e), "message"); if (m && code) jstr(m, code, codesz); return 0; }
        return -1;
    }
    const char *err = obj(c, "error");
    if (err) { const char *k = obj(err, "code"); if (k && code) jstr(k, code, codesz); if (code && !code[0]) snprintf(code, codesz, "ERROR"); return 0; }
    const char *cur = obj(c, "currentPoints");
    if (cur && current && isdigit((unsigned char)*cur)) *current = (long)jnum(cur);
    const char *cl = obj(c, "claim");
    if (cl && earned) {
        const char *t = obj(cl, "pointsEarnedTotal"); if (!t) t = obj(cl, "pointsEarnedBaseline");
        if (t && isdigit((unsigned char)*t)) *earned = (long)jnum(t);
    }
    return cl || cur ? 1 : -1;
}

/* ---------------------------------------------------------------- hilo */
enum { PK_CTX = 1, PK_CLAIM };
typedef struct { char data[8192]; size_t n; } preply;
static struct {
    int kind, gen; long http;
    char body[640], h_auth[2100], h_cid[160];
    preply r;
} job;
static volatile int jb_done = 1, jb_cancel;
static int th_have, jb_gen, jb_killed;
static uint64_t jb_started;
#ifdef POINTS_HOST_TEST
static pthread_t jb_th;
#else
static lwp_t jb_th = LWP_THREAD_NULL;
#endif
static size_t pts_write(char *p, size_t s, size_t n, void *u) {
    preply *r = u; size_t k = s * n;
    if (k >= sizeof(r->data) - r->n) return 0;
    memcpy(r->data + r->n, p, k); r->n += k; r->data[r->n] = 0; return k;
}
typedef struct { uint64_t deadline; } pctl;
static int pts_progress(void *u, curl_off_t a, curl_off_t b, curl_off_t c, curl_off_t d) {
    (void)a; (void)b; (void)c; (void)d;
    const pctl *k = u;
    if (jb_cancel) return 1;
    return pts_millis() >= k->deadline ? 1 : 0;
}
static void *jb_main(void *a) {
    (void)a;
    job.http = 0;
    if (sh_net_ready()) {
        CURL *c = curl_easy_init();
        if (c) {
            char err[CURL_ERROR_SIZE];
            sh_curl_common(c, err);
            curl_easy_setopt(c, CURLOPT_URL, POINTS_GQL_URL);
            curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 0L);
#ifdef POINTS_HOST_TEST
            curl_easy_setopt(c, CURLOPT_PROTOCOLS_STR, "HTTP");
#else
            curl_easy_setopt(c, CURLOPT_PROTOCOLS_STR, "HTTPS");
#endif
            curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 5L);
            curl_easy_setopt(c, CURLOPT_TIMEOUT, 10L);
            curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
            curl_easy_setopt(c, CURLOPT_POSTFIELDS, job.body);
            curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, pts_write);
            curl_easy_setopt(c, CURLOPT_WRITEDATA, &job.r);
            pctl ctl; ctl.deadline = pts_millis() + PTS_REQ_MS;
            curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
            curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, pts_progress);
            curl_easy_setopt(c, CURLOPT_XFERINFODATA, &ctl);
            struct curl_slist *h = NULL;
            h = curl_slist_append(h, job.h_auth);
            h = curl_slist_append(h, job.h_cid);
            h = curl_slist_append(h, "Content-Type: application/json");
            h = curl_slist_append(h, "Accept: application/json");
            curl_easy_setopt(c, CURLOPT_HTTPHEADER, h);
            CURLcode rc = curl_easy_perform(c);
            long code = 0; curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
            curl_slist_free_all(h); curl_easy_cleanup(c);
            job.http = rc == CURLE_OK ? code : 0;
        }
    }
    memset(job.h_auth, 0, sizeof(job.h_auth));
    jb_done = 1;
    return NULL;
}
static void jb_kill(void) {
#ifndef POINTS_HOST_TEST
    if (th_have && !jb_done && jb_th != LWP_THREAD_NULL) guard_kill_socks(jb_th);
#endif
    jb_killed = 1;
}
static void jb_reap(void) {   /* solo con el hilo ya terminado */
    if (!th_have) return;
#ifdef POINTS_HOST_TEST
    pthread_join(jb_th, NULL);
#else
    LWP_JoinThread(jb_th, NULL); jb_th = LWP_THREAD_NULL;
#endif
    th_have = 0;
}
static int jb_launch(int kind, const char *body) {
    if (th_have) return 0;
    const char *tok = auth_access_token(), *cid = auth_client_id();
    if (!tok || !tok[0] || !cid || !cid[0] || strlen(tok) > 2000 || strlen(cid) > 128) return 0;
    memset(&job.r, 0, sizeof(job.r));
    job.kind = kind; job.gen = jb_gen; job.http = 0;
    snprintf(job.body, sizeof(job.body), "%s", body);
    snprintf(job.h_auth, sizeof(job.h_auth), "Authorization: OAuth %s", tok);
    snprintf(job.h_cid, sizeof(job.h_cid), "Client-Id: %s", cid);
    jb_cancel = 0; jb_done = 0; jb_killed = 0; jb_started = pts_millis();
#ifdef POINTS_HOST_TEST
    int ok = pthread_create(&jb_th, NULL, jb_main, NULL) == 0;
#else
    int ok = LWP_CreateThread(&jb_th, jb_main, NULL, NULL, 128 * 1024, PTS_PRIO) >= 0;
#endif
    if (!ok) { memset(job.h_auth, 0, sizeof(job.h_auth)); jb_done = 1; return 0; }   /* nunca en el hilo principal: se reintenta despues */
    th_have = 1;
    return 1;
}

/* ---------------------------------------------------------------- estado */
static char p_login[48];
static pts_ctx_t p_ctx;
static int p_have, p_claiming, p_want_claim;
static uint64_t p_next;
static char p_toast[160];

static void p_abort(void) {
    jb_gen++; jb_cancel = 1;
    if (th_have && jb_done) jb_reap();
    else if (th_have) jb_kill();
}
void points_set_channel(const char *login) {
    p_abort();
    memset(&p_ctx, 0, sizeof(p_ctx)); p_ctx.balance = -1;
    p_have = p_claiming = p_want_claim = 0; p_toast[0] = 0;
    p_login[0] = 0;
    if (login_ok(login)) snprintf(p_login, sizeof(p_login), "%s", login);
    p_next = pts_millis() + PTS_FIRST_MS;
}
void points_stop(void) { points_set_channel(NULL); }
int  points_visible(void) { return p_login[0] && p_have && p_ctx.has_self && p_ctx.enabled; }
long points_balance(void) { return p_ctx.balance; }
int  points_claimable(void) { return points_visible() && p_ctx.claim_id[0] && !p_claiming; }
int  points_claiming(void) { return p_claiming; }
int  points_claim(void) {
    if (!points_claimable()) return 0;
    p_claiming = 1; p_want_claim = 1;
    return 1;
}
const char *points_take_toast(void) {
    static char out[160];
    if (!p_toast[0]) return NULL;
    snprintf(out, sizeof(out), "%s", p_toast); p_toast[0] = 0;
    return out;
}
static void apply_ctx(long http, const char *data, uint64_t now) {
    pts_ctx_t c;
    if (http == 200 && points_parse_context(data, &c)) {
        int was = p_have ? (p_ctx.claim_id[0] != 0) : -1;
        long old = p_have ? p_ctx.balance : -2;
        p_ctx = c; p_have = 1;
        if (old != c.balance || was != (c.claim_id[0] != 0))
            dlog("puntos: %s saldo=%ld cofre=%s activos=%d", p_login, c.balance, c.claim_id[0] ? "si" : "no", c.enabled);
        p_next = now + PTS_POLL_MS;
        return;
    }
    if (http == 401) { auth_playback_rejected(); p_have = 0; p_next = now + 2 * PTS_RETRY_MS; dlog("puntos: sesion rechazada (401)"); return; }
    dlog("puntos: consulta fallo (HTTP %ld)", http);
    p_next = now + PTS_RETRY_MS;   /* se deja el ultimo saldo a la vista */
}
static void apply_claim(long http, const char *data, uint64_t now) {
    long earned = -1, cur = -1; char code[96] = "";
    int rc = http == 200 ? points_parse_claim(data, &earned, &cur, code, sizeof(code)) : -1;
    p_claiming = 0;
    if (rc == 1) {
        if (cur >= 0) p_ctx.balance = cur; else if (earned > 0 && p_ctx.balance >= 0) p_ctx.balance += earned;
        p_ctx.claim_id[0] = 0;
        if (earned > 0) snprintf(p_toast, sizeof(p_toast), T("Cofre reclamado: +%ld puntos"), earned);
        else snprintf(p_toast, sizeof(p_toast), "%s", T("Cofre reclamado"));
        dlog("puntos: cofre reclamado (+%ld, saldo %ld)", earned, p_ctx.balance);
    } else if (rc == 0) {
        p_ctx.claim_id[0] = 0;   /* ya no vale (vencido / ya reclamado): la proxima consulta dice si hay otro */
        snprintf(p_toast, sizeof(p_toast), T("No se pudo reclamar el cofre (%s)"), code);
        dlog("puntos: cofre rechazado: %s", code);
    } else {
        if (http == 401) auth_playback_rejected();
        snprintf(p_toast, sizeof(p_toast), T("No se pudo reclamar el cofre (HTTP %ld)"), http);
        dlog("puntos: cofre sin respuesta (HTTP %ld)", http);
    }
    p_next = now + PTS_AFTER_CLAIM_MS;
}
void points_tick(int active) {
    uint64_t now = pts_millis();
    if (th_have && !jb_done && !jb_killed && now - jb_started >= PTS_STUCK_MS) { jb_cancel = 1; jb_kill(); }
    if (th_have && jb_done) {
        int live = job.gen == jb_gen, kind = job.kind; long http = job.http;
        jb_reap();
        if (live) { if (kind == PK_CLAIM) apply_claim(http, job.r.data, now); else apply_ctx(http, job.r.data, now); }
        memset(&job.r, 0, sizeof(job.r));
    }
    if (!active || !p_login[0] || th_have) return;
    char body[640];
    if (p_want_claim) {
        p_want_claim = 0;
        if (points_body_claim(p_ctx.channel_id, p_ctx.claim_id, body, sizeof(body)) && jb_launch(PK_CLAIM, body)) return;
        p_claiming = 0;
        snprintf(p_toast, sizeof(p_toast), "%s", T("No se pudo reclamar el cofre ahora; reintentá en unos segundos"));
        return;
    }
    if (now < p_next) return;
    if (points_body_context(p_login, body, sizeof(body)) && jb_launch(PK_CTX, body)) return;
    p_next = now + PTS_RETRY_MS;
}
