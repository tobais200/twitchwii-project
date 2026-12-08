/*
 * stripload.c - TwitchWii: pedidos de las tiras del Inicio en un hilo aparte (v1.6).
 * Un solo pedido a la vez (tw_live_n a gql.twitch.tv); el hilo principal reparte el trabajo y
 * recoge el resultado sin esperar, asi la pantalla no se traba ni muestra una ventana de carga.
 */
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <gccore.h>
#include <ogc/lwp.h>
#include "tv.h"

extern lwp_t sh_bg_thread;          /* http.c: este hilo no lee los botones ni dibuja la ventana de carga */
static lwp_t th = LWP_THREAD_NULL;
static volatile int job = 0, done = 0;
static char jgame[64];
static int jfirst = 0, jtag = 0, jres = 0;
static klist_t jout;
static char jerr[220];

static void *body(void *a) {
    (void)a;
    sh_bg_thread = LWP_GetSelf();
    for (;;) {
        if (job && !done) {
            char after[200] = "";
            int more = 0;
            klist_clear(&jout);
            jerr[0] = 0;
            jres = tw_live_n(jgame, jfirst, after, sizeof(after), &jout, &more, jerr, sizeof(jerr));
            done = 1;
        } else usleep(20000);
    }
    return NULL;
}
int sl_start(const char *game, int first, int tag) {
    if (job) return 0;
    if (th == LWP_THREAD_NULL && LWP_CreateThread(&th, body, NULL, NULL, 96 * 1024, 40) < 0) { th = LWP_THREAD_NULL; return -1; }
    snprintf(jgame, sizeof(jgame), "%s", game);
    jfirst = first; jtag = tag; done = 0;
    job = 1;
    return 1;
}
int sl_busy(void) { return job; }
/* 1 si termino: *out queda valido hasta sl_release() */
int sl_result(int *tag, const klist_t **out, int *res, const char **err) {
    if (!job || !done) return 0;
    *tag = jtag; *out = &jout; *res = jres; *err = jerr;
    return 1;
}
void sl_release(void) { if (job && done) { klist_clear(&jout); done = 0; job = 0; } }
