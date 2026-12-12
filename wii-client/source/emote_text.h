/* emote_text.h - logica pura (sin libogc ni graficos) de los emotes del chat de TwitchWii.
 * La usan chat.c (IRC y repeticion de VOD), auth_ui.c (teclado y eco propio), ui.c (insercion en el campo) y emote_ui.c
 * (dibujo). Esta separada para poder probarla en el host (hosttest/test-emotes.c).
 *
 * Garantia v1.9: el texto que se muestra de un mensaje es SIEMPRE el texto original con los nombres de los emotes
 * ("Kappa"); ningun id numerico ni sintaxis interna ("[emote:ID:NOMBRE]", "emotesv2_...", "25:0-4") llega a pantalla.
 * Si un mensaje tiene mas emotes de los que caben (CHAT_EMO_MAX spans / CHAT_EID_MAX ids distintos) los que sobran quedan
 * como texto con su nombre, nunca como codigo. */
#ifndef EMOTE_TEXT_H
#define EMOTE_TEXT_H
#include <stddef.h>
#include "chat_types.h"

/* tag IRC "emotes=25:0-4,12-16/1902:6-10" (indices en caracteres) -> rangos en bytes de m->text. Devuelve m->ne. */
int  emote_tag_parse(tchat_t *m, const char *tag);
/* Si irc_tag() lleno el buffer (tag cortado), descarta el ultimo rango incompleto: un "0-14" cortado en "0-1" seria un
 * emote falso de 2 letras. cap = tamano del buffer en el que se copio el tag. */
void emote_tag_trim(char *tag, size_t cap);
/* agrega un emote en text[bs..be) con ese id (valida, ordena por posicion, junta ids repetidos, rechaza solapados).
 * 1 = agregado; 0 = descartado (queda como texto con su nombre). */
int  emote_span_add(tchat_t *m, int bs, int be, const char *id);
/* copia el texto del mensaje cortando en un limite de caracter UTF-8 (nunca a mitad de una secuencia) */
void emote_copy_text(char *dst, size_t cap, const char *src);
/* quita a mano la sintaxis "[emote:ID:NOMBRE]" (formato interno de KickWii) -> "NOMBRE", en el lugar */
void emote_unwrap(char *text);
/* igual, sobre un mensaje: tambien con emotes reales de Twitch (tag) en el mismo mensaje. Los rangos se corrigen al texto nuevo;
 * un emote que toca un trozo sacado queda como texto con su nombre. Tokens anidados/mal formados: nunca queda "[emote:". */
void emote_unwrap_msg(tchat_t *m);

/* ---- troceado para el dibujo ---- */
enum { ESEG_WORD = 0, ESEG_SPACE = 1, ESEG_EMOTE = 2 };
typedef struct { unsigned short off, len; unsigned char kind, emo; } emo_seg_t;
/* parte m->text en palabras / espacios / emotes (los trozos juntos son EXACTAMENTE el texto). Devuelve la cantidad (<= max;
 * con max >= CHAT_TEXT_MAX nunca se queda corto). */
int  emote_split(const tchat_t *m, emo_seg_t *out, int max);

/* ---- teclado ---- */
/* busca una palabra entre los emotes conocidos: devuelve su id o NULL */
typedef const char *(*emote_find_fn)(const char *word, int n, void *ctx);
typedef struct { int bs, be, cs, ce; const char *id; } emo_found_t;
/* palabras del texto que son emotes conocidos (bytes y caracteres), en orden. Devuelve cuantas (<= max) */
int  emote_find_words(const char *text, emote_find_fn find, void *ctx, emo_found_t *out, int max);
/* arma el tag "emotes" (como el de IRC, ids agrupados) para el eco local del mensaje propio; solo rangos completos.
 * Devuelve cuantos emotes entraron en el tag. */
int  emote_tag_build(const char *text, char *tag, int cap, emote_find_fn find, void *ctx);
/* vista previa del campo: llena m con el texto y los emotes conocidos (los que no entran quedan como texto) */
void emote_preview_fill(tchat_t *m, const char *text, emote_find_fn find, void *ctx);
/* inserta un emote elegido en el campo (buf con capacidad max+1): separado por espacios y SIEMPRE entero. 1 = insertado,
 * 0 = no entra (el campo queda igual) */
int  emote_kb_insert(char *buf, int max, int *len, const char *name);

#endif
