/* chat_types.h - mensaje de chat (tchat_t) y sus topes. Sin dependencias de libogc. */
#ifndef CHAT_TYPES_H
#define CHAT_TYPES_H
/* ne emotes de Twitch en text[eat[i]..+elen[i]] (bytes); su id es eid[eix[i]] (tabla de ids DISTINTOS: un mensaje que repite
 * un emote 30 veces gasta un solo id). v1.9: antes eran 8 emotes y 200 bytes por mensaje; lo que no entra queda como texto con
 * su nombre (ver emote_text.h). */
#define CHAT_TEXT_MAX 512   /* Twitch permite 500 caracteres por mensaje */
#define CHAT_EMO_MAX 64
#define CHAT_EID_MAX 32
#define EMO_ID_LEN 44
typedef struct { char name[28]; char text[CHAT_TEXT_MAX]; unsigned int color; int sys; unsigned short ne, eat[CHAT_EMO_MAX], elen[CHAT_EMO_MAX]; unsigned char eix[CHAT_EMO_MAX]; char eid[CHAT_EID_MAX][EMO_ID_LEN]; } tchat_t;
#define CHAT_EID(m, i) ((m)->eid[(m)->eix[i]])
#endif
