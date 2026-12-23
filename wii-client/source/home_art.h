/* home_art.h - fuentes y dibujos del menu HOME y de los datos de guardado (generado por tools/gen_home_art.py) */
#ifndef HOME_ART_H
#define HOME_ART_H
#include <gctypes.h>
typedef struct { u16 cp; u8 w, h; s8 xo, yo; u8 adv; u32 off; } HomeGlyph;      /* yo: desde la linea de base */
typedef struct { const HomeGlyph *g; int n; const u8 *bits; } HomeFont;         /* alfa de 4 bits, ordenada por cp */
typedef struct { int w, h; const u32 *pal; const u8 *idx; } HomeSprite;         /* paleta ARGB */
extern const HomeFont home_font[4][4];      /* [0 latino y japones, 1 zh-Hans, 2 zh-Hant, 3 ko][36, 27, 20, 24 px] */
extern const HomeSprite home_remote, home_hand, home_house;
#endif
