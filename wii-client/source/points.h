/* points.c - v1.8: puntos del canal (saldo) y cofre de bonificacion con boton manual.
 * Los pedidos van en un hilo propio (prioridad 60, como el login de v1.7): la UI nunca espera a la red. */
#ifndef WII_POINTS_H
#define WII_POINTS_H
#include <stddef.h>

typedef struct {
    int  found;          /* 1: el canal existe */
    int  enabled;        /* el canal tiene puntos activados */
    int  has_self;       /* hay datos de la cuenta (sesion valida) */
    long balance;        /* saldo de la cuenta en este canal */
    char channel_id[32];
    char broadcast_id[32]; /* directo en curso ("" si no hay): para "minute-watched" */
    char user_id[32];      /* id de la cuenta (currentUser), por si auth no lo tiene */
    char claim_id[64];   /* cofre disponible ("" si no hay) */
} pts_ctx_t;

/* Partes puras (tests de host) */
int  points_body_context(const char *login, char *out, size_t cap);
int  points_body_claim(const char *channel_id, const char *claim_id, char *out, size_t cap);
/* v1.8: cuerpo "data=<base64 del JSON, escapado>" del evento minute-watched de Spade; 0 si falta o es raro algun dato */
int  points_body_spade(const char *channel_id, const char *broadcast_id, const char *user_id, const char *login, char *out, size_t cap);
int  points_parse_context(const char *json, pts_ctx_t *out);
/* 1 = reclamado (earned/current si vienen, -1 si no); 0 = error de Twitch (code); -1 = respuesta rara */
int  points_parse_claim(const char *json, long *earned, long *current, char *code, int codesz);

/* Uso desde el reproductor */
void points_set_channel(const char *login);   /* directo nuevo (NULL o "" = ninguno) */
void points_stop(void);                       /* salir del directo: corta el pedido en curso */
void points_tick(int active, int playing);    /* una vuelta del bucle; active = directo en pantalla con sesion de TV; playing = reproduciendo (no pausa/carga/error) */
int  points_visible(void);                    /* 1: mostrar el saldo */
long points_balance(void);
int  points_claimable(void);                  /* 1: hay cofre y no se esta reclamando */
int  points_claiming(void);
int  points_claim(void);                      /* boton "Reclamar cofre": 1 = pedido lanzado */
const char *points_take_toast(void);          /* mensaje para mostrar una vez (o NULL) */
#endif
