/*
 * wad_save.h - v1.8.5: la pantalla de datos de guardado aparece solo en el canal WAD.
 *
 * La app corre como su canal WAD instalado (TTVW) solo si no hay stub de recarga del Homebrew Channel en 0x80001800
 * y ES_GetTitleID devuelve el Title ID propio. Desde el Homebrew Channel (hay stub) o con un .dol suelto (otro titulo,
 * o ES_GetTitleID falla) la pantalla no se muestra.
 */
#ifndef WAD_SAVE_H
#define WAD_SAVE_H

#include <gctypes.h>

/* 1 si la app la abrio el Homebrew Channel (stub de recarga en 0x80001800): "STUB" en 0x80001804 y "HAXX" en
 * 0x80001808, o corrido 4 bytes: "STUB" en 0x80001808 y "HAXX" en 0x8000180C. */
static inline int hbc_stub_words(u32 w1, u32 w2, u32 w3) {
    return (w1 == 0x53545542u && w2 == 0x48415858u) || (w2 == 0x53545542u && w3 == 0x48415858u);
}

/* stub: 1 si hay stub del Homebrew Channel; es_rc / tid: lo que devolvio ES_GetTitleID; wad_tid: TV_TITLE_ID */
static inline int save_screen_for_wad(int stub, s32 es_rc, u64 tid, u64 wad_tid) {
    return !stub && es_rc >= 0 && tid == wad_tid;
}

#endif
