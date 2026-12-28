/* ================================================================ interfaz nueva
 * Interfaz estilo app de Twitch para TV: barra de pestanas arriba (TwitchWii, Inicio / Explorar /
 * Seguidos / Buscar, ajustes), destacado corto con miniatura fija desenfocada, filas de tarjetas
 * y portadas altas, Seguidos, Buscar con teclado grande a la izquierda y barra de ayuda abajo.
 * SOLO cambia el dibujo: los botones de cada accion son los mismos de la v1.3. */

/* ---------------------------------------------------------------- piezas comunes */
static void gear_icon(int cx, int cy, int r, u32 c, u32 bg) {
    static const signed char ox[8] = { 0, 7, 10, 7, 0, -7, -10, -7 };
    static const signed char oy[8] = { -10, -7, 0, 7, 10, 7, 0, -7 };
    int i;
    for (i = 0; i < 8; i++) gfx_circle(cx + ox[i] * r / 10, cy + oy[i] * r / 10, r / 4 + 1, c, 255);
    gfx_circle(cx, cy, r * 8 / 10, c, 255);
    gfx_circle(cx, cy, r * 4 / 10, bg, 255);
}
static void fs_icon(int cx, int cy, int s, u32 c) {   /* pantalla completa: 4 esquinas */
    int h = s / 2, l = s / 3;
    gfx_rect(cx - h, cy - h, l, 2, c); gfx_rect(cx - h, cy - h, 2, l, c);
    gfx_rect(cx + h - l, cy - h, l, 2, c); gfx_rect(cx + h - 2, cy - h, 2, l, c);
    gfx_rect(cx - h, cy + h - 2, l, 2, c); gfx_rect(cx - h, cy + h - l, 2, l, c);
    gfx_rect(cx + h - l, cy + h - 2, l, 2, c); gfx_rect(cx + h - 2, cy + h - l, 2, l, c);
}
/* resaltado de la tarjeta elegida: losa gris + borde violeta (como la app de TV) */
static void sel_tile(int x, int y, int w, int h) {
    gfx_rrect(x, y, w, h, 9, 0x2C2C31, 255);
    gfx_rframe(x, y, w, h, 9, 3, C_ACCENT, 255);
}
/* glifos de la barra de ayuda (mando de Wii) */
enum { HG_A = 1, HG_B, HG_1, HG_2, HG_PLUS, HG_MINUS, HG_DPAD, HG_LR, HG_HOME, HG_UP, HG_DOWN };
static int hint_glyph_w(int g) { return g == HG_LR ? 26 : 20; }
static void hint_glyph(int x, int cy, int g) {
    const char *t = g == HG_A ? "A" : g == HG_B ? "B" : g == HG_1 ? "1" : g == HG_2 ? "2" : NULL;
    if (t) { gfx_circle(x + 10, cy, 9, 0xEFEFF1, 255); gfx_text_c(&font_small, x + 10, cy - font_small.line_h / 2, t, 0x0E0E10); return; }
    if (g == HG_PLUS) { gfx_circle(x + 10, cy, 9, 0xEFEFF1, 255); gfx_rect(x + 5, cy - 1, 10, 3, 0x0E0E10); gfx_rect(x + 9, cy - 5, 3, 10, 0x0E0E10); return; }
    if (g == HG_MINUS) { gfx_circle(x + 10, cy, 9, 0xEFEFF1, 255); gfx_rect(x + 5, cy - 1, 10, 3, 0x0E0E10); return; }
    if (g == HG_DPAD) { gfx_rect(x + 7, cy - 9, 6, 18, 0xEFEFF1); gfx_rect(x + 1, cy - 3, 18, 6, 0xEFEFF1); gfx_rect(x + 9, cy - 1, 2, 2, 0x55555C); return; }
    if (g == HG_UP || g == HG_DOWN) {   /* cruceta con el brazo de arriba / abajo resaltado */
        gfx_rect(x + 7, cy - 9, 6, 18, 0x6A6A72); gfx_rect(x + 1, cy - 3, 18, 6, 0x6A6A72);
        if (g == HG_UP) gfx_rect(x + 7, cy - 9, 6, 8, 0xFFFFFF); else gfx_rect(x + 7, cy + 1, 6, 8, 0xFFFFFF);
        return;
    }
    if (g == HG_LR) { gfx_tri(x + 1, cy, x + 10, cy - 7, x + 10, cy + 7, 0xEFEFF1); gfx_tri(x + 25, cy, x + 16, cy - 7, x + 16, cy + 7, 0xEFEFF1); return; }
    if (g == HG_HOME) { gfx_circle(x + 10, cy, 9, 0xEFEFF1, 255); gfx_tri(x + 4, cy, x + 10, cy - 6, x + 16, cy, 0x0E0E10); gfx_rect(x + 6, cy, 8, 5, 0x0E0E10); }
}
static int hint_item_w(int g, const char *lab) { return hint_glyph_w(g) + 6 + gfx_text_w(&font_small, lab); }
/* barra de ayuda: n pares (glifo, texto). Si no entra en una linea, sigue en otra. Devuelve el alto usado. */
static int hint_gap = 18;   /* interfaz nueva: el reproductor lo achica para que la ayuda entre en una linea */
static int hint_row(int x, int y, int w, const int *g, const char *const *lab, int n, int lh) {
    int i, cx = x, cy = y + lh / 2, gap = hint_gap, rows = 1;
    for (i = 0; i < n; i++) {
        int iw = hint_item_w(g[i], lab[i]);
        if (cx > x && cx + iw > x + w) { cx = x; cy += lh; rows++; }
        hint_glyph(cx, cy, g[i]);
        gfx_text(&font_small, cx + hint_glyph_w(g[i]) + 6, cy - font_small.line_h / 2, lab[i], C_DIM);
        cx += iw + gap;
    }
    return rows * lh;
}
static void hint_bar(const int *g, const char *const *lab, int n) {
    int y = SCR_H - HINT_H;
    gfx_rect(0, y, SCR_W, HINT_H, C_BG);
    gfx_rect(MX, y, MW, 1, 0x232328);
    /* derecha: estado del servidor + version (antes en la barra lateral / superior) */
    u32 dc = !k_server[0] ? C_WARN : (k_server_ok ? (k_last_mock ? C_WARN : C_OKC) : C_LIVE);
    const char *dl = !k_server[0] ? T("Directo") : (k_server_ok ? (k_last_mock ? T("DEMO") : T("LAN")) : T("Sin servidor"));
    char vb[80];
    snprintf(vb, sizeof(vb), "%s", dl);   /* sin "No oficial" ni la version en ninguna pantalla (pedido de Tobias; queda en Ajustes > Acerca de) */
    int vw = gfx_text_w(&font_small, vb), vx = SCR_W - MX - vw;
    int need = 0, i; for (i = 0; i < n; i++) need += hint_item_w(g[i], lab[i]) + 18;
    if (MX + need < vx - 20) {
        gfx_circle(vx - 9, y + HINT_H / 2, 3, dc, 255);
        gfx_text(&font_small, vx, y + (HINT_H - font_small.line_h) / 2, vb, C_FAINT);
    }
    hint_row(MX, y + 1, SCR_W - 2 * MX, g, lab, n, HINT_H - 1);
}

/* destacado: la miniatura (224x126, ya bajada) se reduce a una grilla chica y se dibuja
   interpolada: imagen fija y desenfocada, sin video de fondo y sin memoria extra. */
#define HG_W 24
#define HG_H 14
static u32 hero_grid[HG_W * HG_H];
static const u32 *hero_src = NULL;
static void hero_prepare(const kimg_t *im) {
    int gx, gy;
    if (im->px == hero_src) return;
    hero_src = im->px;
    for (gy = 0; gy < HG_H; gy++) for (gx = 0; gx < HG_W; gx++) {
        int x0 = gx * im->w / HG_W, x1 = (gx + 1) * im->w / HG_W, y0 = gy * im->h / HG_H, y1 = (gy + 1) * im->h / HG_H, x, y;
        unsigned r = 0, g = 0, b = 0, n = 0;
        if (x1 <= x0) x1 = x0 + 1;
        if (y1 <= y0) y1 = y0 + 1;
        for (y = y0; y < y1 && y < im->h; y++) for (x = x0; x < x1 && x < im->w; x++) {
            u32 p = im->px[y * im->w + x]; r += (p >> 16) & 255; g += (p >> 8) & 255; b += p & 255; n++;
        }
        if (!n) n = 1;
        hero_grid[gy * HG_W + gx] = ((r / n) << 16) | ((g / n) << 8) | (b / n);
    }
}
static void hero_draw(int x, int y, int w, int h) {
    int cx0, cy0, cx1, cy1, i, j;
    static u32 row[SCR_MAX_W];
    gfx_get_clip(&cx0, &cy0, &cx1, &cy1);
    if (w < 2 || h < 2 || w > SCR_MAX_W) return;
    for (j = 0; j < h; j++) {
        int yy = y + j;
        if (yy < cy0 || yy >= cy1) continue;
        int fy = j * (HG_H - 1) * 256 / (h - 1), gy = fy >> 8, ty = fy & 255, gy1 = gy + 1 < HG_H ? gy + 1 : gy;
        int vfade = j < h - 40 ? 0 : (j - (h - 40)) * 255 / 40;           /* abajo se funde con el fondo */
        u32 g0[HG_W];
        for (i = 0; i < HG_W; i++) g0[i] = gfx_mix(hero_grid[gy * HG_W + i], hero_grid[gy1 * HG_W + i], ty);
        for (i = 0; i < w; i++) {
            int fx = i * (HG_W - 1) * 256 / (w - 1), gx = fx >> 8, tx = fx & 255, gx1 = gx + 1 < HG_W ? gx + 1 : gx;
            u32 c = gfx_mix(g0[gx], g0[gx1], tx);
            int dark = i < w * 2 / 5 ? 235 : 235 - (i - w * 2 / 5) * 150 / (w - w * 2 / 5);   /* izquierda casi negra (texto) */
            if (vfade > dark) dark = vfade;
            if (i > w - 70) { int rf = (i - (w - 70)) * 255 / 70; if (rf > dark) dark = rf; }   /* borde derecho suave */
            row[i] = gfx_mix(c, C_BG, dark);
        }
        for (i = 0; i < w; i++) { int xx = x + i; if (xx >= cx0 && xx < cx1) canvas[yy * SCR_W + xx] = row[i]; }
    }
}
/* avatar gris (desconectados) */
static void avatar_gray(const kstream_t *s, int x, int y, int d) {
    int cx0, cy0, cx1, cy1, i, j;
    avatar(s, s->avatar, x, y, d, 0);
    gfx_get_clip(&cx0, &cy0, &cx1, &cy1);
    for (j = y; j < y + d; j++) {
        if (j < cy0 || j >= cy1) continue;
        for (i = x; i < x + d; i++) {
            if (i < cx0 || i >= cx1) continue;
            int dx = 2 * (i - x) - d + 1, dy = 2 * (j - y) - d + 1;
            if (dx * dx + dy * dy > d * d) continue;
            u32 p = canvas[j * SCR_W + i];
            int l = (((p >> 16) & 255) * 77 + ((p >> 8) & 255) * 150 + (p & 255) * 29) >> 8;
            l = 40 + l * 55 / 100;
            canvas[j * SCR_W + i] = (l << 16) | (l << 8) | l;
        }
    }
}

/* ---------------------------------------------------------------- barra de pestanas */
enum { TB_NONE = 0, TB_HOME, TB_BROWSE, TB_SEARCH, TB_SETTINGS, TB_ACCOUNT, TB_FOLLOW, TB_LIVE };
static int tab_pad = 28;   /* r6: se achica si las pestanas traducidas no entran (fr/it/nl/pt/de) */
static int tab_w(const char *t) { return gfx_text_w(&font_bold, t) + tab_pad; }
static int tab_pill(int x, const char *t, int on) {
    int w = tab_w(t), h = 32, y = (TOP_H - h) / 2;
    int hov = ui_hover(x, y, w, h);
    int ease = wii_fx_ease(wii_fx_rect_id(x, y, w, h), hov || on);
    if (on) { gfx_rrect(x, y, w, h, 9, 0x302744, 255); wii_fx_gloss(x, y, w, h, 9, 34); gfx_rframe(x, y, w, h, 9, 1, C_ACCENT, 190); }
    else if (ease > 0) { gfx_rrect(x, y, w, h, 9, 0x23232A, (ease * 235) / 255); wii_fx_gloss(x, y, w, h, 9, (ease * 26) / 255); }
    if (on) text_bold(&font_bold, x + tab_pad / 2, y + (h - font_bold.line_h) / 2 + 1, t, 0xFFFFFF);
    else gfx_text(&font_bold, x + tab_pad / 2, y + (h - font_bold.line_h) / 2 + 1, t, hov ? 0xFFFFFF : C_DIM);
    return ui_click(x, y, w, h);
}
static int topbar(void) {
    int act = TB_NONE, wide = gfx_widescreen(), i;
    gfx_vgrad(0, 0, SCR_W, TOP_H, 0x1A1824, C_BG);
    wii_fx_gloss(0, 0, SCR_W, TOP_H, 0, 20);
    gfx_rect_a(0, TOP_H - 1, SCR_W, 1, C_ACCENT, 70);
    ui_logo(MX, 11, 30);
    int lx = MX + 38;
    if (wide) { text_bold(&font_title, lx, 11, "TwitchWii", 0xFFFFFF); lx += gfx_text_w(&font_title, "TwitchWii") + 2; }
    if (ui_click(MX - 6, 4, lx - MX + 6, TOP_H - 8)) act = TB_HOME;
    /* derecha: ajustes (engranaje) y cuenta / iniciar sesion (QR), siempre con puntero + A */
    int gx = SCR_W - MX - 34, gy = (TOP_H - 34) / 2;
    int ghov = ui_hover(gx, gy, 34, 34);
    if (ghov) gfx_circle(gx + 17, gy + 17, 17, 0x2C2C31, 255);
    gear_icon(gx + 17, gy + 17, 11, ghov ? 0xFFFFFF : C_TEXT, ghov ? 0x2C2C31 : C_BG);
    if (ui_click(gx, gy, 34, 34)) act = TB_SETTINGS;
    const char *login_lab = auth_ready() ? auth_login() : (auth_has_session() ? (auth_login()[0] ? auth_login() : T("Cuenta")) : T("Iniciar sesi\xc3\xb3n"));
    int aw, ax, ah = 30, acc_icon = !wide;
    if (wide) { aw = gfx_text_w(&font_bold, login_lab) + ah * 9 / 20 + 8 + 20; if (aw < 96) aw = 96; if (aw > 170) aw = 170; }
    else aw = 34;
    /* pestanas centradas. r6: si no entran entre el logo y el boton de cuenta (antes se forzaba tx >= lx+12 y la
     * ultima quedaba debajo de "Connexion" en fr) se achica el relleno y la separacion, y como ultimo recurso
     * el boton de cuenta queda solo con el icono. */
    enum { NTAB = 5 };
    const char *tl[NTAB] = { T("Inicio"), T("Explorar"), T("En vivo"), T("Seguidos"), T("Buscar") };
    int on[NTAB] = { screen == SCR_HOME && !cur_game[0] && !live_tab, screen == SCR_BROWSE || (screen == SCR_HOME && cur_game[0]), screen == SCR_HOME && !cur_game[0] && live_tab, screen == SCR_FOLLOW, screen == SCR_SEARCH };
    static const int ta[NTAB] = { TB_HOME, TB_BROWSE, TB_LIVE, TB_FOLLOW, TB_SEARCH };
    static const int pads[10] = { 28, 22, 18, 14, 28, 22, 18, 14, 10, 6 }, gaps[10] = { 6, 4, 3, 2, 6, 4, 3, 2, 2, 1 };   /* 5 pestanas: pasos 8-9 solo para frances en 4:3 */
    int total = 0, gap = 6, tx, step, fit = 0;
    for (step = 0; step < 10 && !fit; step++) {
        if (step == 4) { if (acc_icon) { step = 7; continue; } acc_icon = 1; aw = 34; }   /* solo icono y se vuelve a probar con relleno normal */
        tab_pad = pads[step]; gap = gaps[step];
        ax = gx - 10 - aw;
        for (total = 0, i = 0; i < NTAB; i++) total += tab_w(tl[i]) + (i ? gap : 0);
        fit = total <= (ax - 12) - (lx + 12);
    }
    ax = gx - 10 - aw;
    if (ui_button(ax, (TOP_H - ah) / 2, aw, ah, acc_icon ? NULL : login_lab, IC_USER, auth_ready() ? BS_NORMAL : BS_ACCENT, 0)) act = TB_ACCOUNT;
    tx = SCR_W / 2 - total / 2;
    if (tx + total > ax - 12) tx = ax - 12 - total;
    if (tx < lx + 12) tx = lx + 12;
    for (i = 0; i < NTAB; i++) { if (tab_pill(tx, tl[i], on[i])) act = ta[i]; tx += tab_w(tl[i]) + gap; }
    return act;
}

/* ---------------------------------------------------------------- inicio */
static int cat_row_n(void) { int n = MW / 99; return n < 4 ? 4 : n; }
static int cat_cw(void) { return MW / cat_row_n() - 12; }
static int cats_h(void) { return 28 + cat_cw() * 4 / 3 + 48; }
/* tiras de directos por categoria (v1.6): medidas como en KickWii (tarjeta 16:9 de 150 px, titulo arriba, nombre abajo) */
#define HS_CW (gfx_widescreen() ? 150 : 136)
#define HS_CH (HS_CW * 9 / 16)
#define HS_GAP 12
#define HS_HDR_H 40
#define HS_PITCH 140
#define REC_H 64
static int recents_h(void) { return recent_count() > 0 ? REC_H : 0; }
static int rec_sel = 0, rec_sc = 0, rec_sc_t = 0;
static int strips_off(void) { return CAR_H + recents_h() + (nhome_cats ? cats_h() : 0) + HS_HDR_H; }
static int strip_top(int k) { return strips_off() + k * HS_PITCH; }
static int home_extra(void) {
    if (screen != SCR_HOME) return 0;
    if (cur_game[0]) return CAT_HDR_H + 34;
    if (live_tab) return LIVE_HDR_H + 4;
    return strips_off() + home_nstrips() * HS_PITCH;
    return CAR_H + (nhome_cats ? cats_h() : 0) + LIVE_HDR_H;
}
static int card_pos(int i, int *x, int *y) {
    if (i >= nflt) { *x = MX; *y = GRID_Y + ((nflt + COLS - 1) / COLS) * (CH + CGAP_Y) - scroll; return *y + MORE_H >= VIEW_Y && *y < CONTENT_B; }
    *x = MX + (i % COLS) * (CW + CGAP_X);
    *y = GRID_Y + (i / COLS) * (CH + CGAP_Y) - scroll;
    return *y + CH >= VIEW_Y - 8 && *y < CONTENT_B;
}
static void card_thumb(const kstream_t *s, int x, int y, int w, int h) {
    const kimg_t *im = thumb_get(s->thumb);
    if (im) gfx_blit_scaled_round(im->px, im->w, im->h, x, y, w, h, 6);
    else placeholder(s, x, y, w, h, w > 160 ? &font_big : &font_title);
}
static int draw_card(const kstream_t *s, int x, int y, int focus) {
    int hov = ui_hover(x - 5, y - 5, CW + 10, CH + 6);
    int on = hov || focus;
    int ease = wii_fx_ease(wii_fx_rect_id(x, y, CW, CH), on);
    int dy = (ease * 3 + 127) / 255;
    int cy = y - dy;
    char v[24], l[120];
    if (ease > 24) sel_tile(x - 6, cy - 6, CW + 12, CH + 8);
    card_thumb(s, x, cy, CW, TH);
    if (ease > 0) { wii_fx_gloss(x, cy, CW, TH, 6, (ease * 34) / 255); gfx_rframe(x - 2, cy - 2, CW + 4, TH + 4, 8, 2, C_ACCENT, ease); }
    live_badge(x + 7, cy + 7);
    viewers_pill(x + 7, cy + TH - 25, s->viewers, T(" espectadores"));
    if (s->mature) { gfx_rrect(x + CW - 38, cy + 7, 30, 18, 3, 0x000000, 190); text_bold(&font_small, x + CW - 33, cy + 8, "+18", 0xFFFFFF); }
    int my = y + TH + 8;
    avatar(s, s->avatar, x + 2, my + 2, 30, 0);
    gfx_text_fit(&font_bold, x + 40, my - 1, s->title[0] ? s->title : T("(sin t\xc3\xadtulo)"), on ? 0xFFFFFF : C_TEXT, CW - 44);
    fmt_count(s->viewers, v, sizeof(v)); (void)v;
    snprintf(l, sizeof(l), "%s%s%s", s->name, s->cat[0] ? "  \xc2\xb7  " : "", s->cat);
    gfx_text_fit(&font_small, x + 40, my + 18, l, C_DIM, CW - 44);
    return ui_click(x - 5, y - 5, CW + 10, CH + 6);
}
static int draw_more(int x, int y, int focus) {
    int w = MW, hov = ui_hover(x, y, w, MORE_H);
    const char *t = T("Mostrar m\xc3\xa1s");
    int tw = gfx_text_w(&font_bold, t) + 26;
    gfx_rect(x, y + MORE_H / 2, (w - tw) / 2 - 14, 1, C_LINE);
    gfx_rect(x + (w + tw) / 2 + 14, y + MORE_H / 2, (w - tw) / 2 - 14, 1, C_LINE);
    if (hov || focus) sel_tile(x + (w - tw) / 2 - 12, y + 2, tw + 24, MORE_H - 4);
    text_bold(&font_bold, x + (w - tw) / 2, y + 8, t, 0xFFFFFF);
    gfx_icon(IC_DOWN, x + (w + tw) / 2 - 8, y + MORE_H / 2, 10, 0xFFFFFF);
    return ui_click(x, y, w, MORE_H);
}

enum { HA_NONE = 0, HA_OPEN, HA_OPENCAR, HA_MORE, HA_LANG, HA_REFRESH, HA_CAT, HA_BACKCAT, HA_OPENCAT, HA_ALLCATS, HA_WATCHNOW, HA_STRIP, HA_STRIPALL, HA_RECENT };
static int h_act = HA_NONE, h_arg = 0;

static int grid_content(void) {
    if (strips_mode()) return home_extra() + 6;
    int rows = (nflt + COLS - 1) / COLS;
    return grid_y_extra + rows * (CH + CGAP_Y) + (grid_more() ? MORE_H + 6 : 0);
}
static void ensure_visible(void) {
    int top, bot;
    if (sel >= nflt) { top = grid_y_extra + ((nflt + COLS - 1) / COLS) * (CH + CGAP_Y); bot = top + MORE_H; }
    else {
        top = grid_y_extra + (sel / COLS) * (CH + CGAP_Y) - 34;
        bot = top + 34 + CH;
        if (sel < COLS) top = 0; /* primera fila: vuelve a mostrar el destacado y las categorias */
    }
    if (top - 8 < scroll_t) scroll_t = top - 8;
    if (bot > scroll_t + VIEW_H - 8) scroll_t = bot - VIEW_H + 8;
}

/* Two lines under a shelf cover. Ellipsis only if the name does not fit in 2 lines. */
static __attribute__((unused)) void shelf_name(int x, int y, int maxw, const char *name, u32 col) {
    const Font *f = &font_small;
    int lh = f->line_h;
    char buf[160];
    const char *p, *q, *cut, *last_sp;
    int len;
    if (maxw < 8) return;
    if (gfx_text_w(f, name) <= maxw) { gfx_text(f, x, y, name, col); return; }
    cut = name; last_sp = NULL; p = name;
    while (*p) {
        q = p; utf8_next(&q);
        len = (int)(q - name);
        if (len >= (int)sizeof(buf)) break;
        memcpy(buf, name, (size_t)len); buf[len] = 0;
        if (gfx_text_w(f, buf) > maxw) break;
        if (*p == ' ') last_sp = p;
        cut = q; p = q;
    }
    if (last_sp && last_sp > name) cut = last_sp;
    len = (int)(cut - name);
    if (len <= 0) return;
    memcpy(buf, name, (size_t)len); buf[len] = 0;
    while (len > 0 && buf[len - 1] == ' ') buf[--len] = 0;
    gfx_text(f, x, y, buf, col);
    p = cut; while (*p == ' ') p++;
    if (*p) gfx_text_fit(f, x, y + lh, p, col, maxw);
}
/* portada alta de categoria con nombre + espectadores; devuelve 1 si se hizo clic */
static int cover_card(const tcat_t *c, int x, int y, int cw, int focus, int two_lines) {
    int ch = cw * 4 / 3, lab = two_lines ? 34 : 36, hit_h = ch + lab + 6;
    int hov = ui_hover(x - 5, y - 5, cw + 10, hit_h);
    int ease = wii_fx_ease(wii_fx_rect_id(x, y, cw, ch), hov || focus);
    int dy = (ease * 3 + 127) / 255;
    int cy = y - dy;
    char v[24], l[48];
    if (ease > 24) sel_tile(x - 6, cy - 6, cw + 12, hit_h + 4);
    const kimg_t *im = thumb_get(c->boxart);
    if (im) gfx_blit_scaled_round(im->px, im->w, im->h, x, cy, cw, ch, 5);
    else {
        gfx_vgrad(x, cy, cw, ch, c->color, gfx_mix(c->color, 0, 160));
        char **ln; int n = ui_wrap(&font_bold, c->name, cw - 10, &ln), k;
        for (k = 0; k < n && k < 4; k++) gfx_text_c(&font_bold, x + cw / 2, cy + 16 + k * 18, ln[k], 0xFFFFFF);
        for (k = 0; k < n; k++) free(ln[k]);
        free(ln);
    }
    if (ease > 0) { wii_fx_gloss(x, cy, cw, ch, 5, (ease * 32) / 255); gfx_rframe(x - 2, cy - 2, cw + 4, ch + 4, 7, 2, C_ACCENT, ease); }
    gfx_text_fit(&font_small, x, y + ch + 4, c->name, (hov || focus) ? 0xFFFFFF : C_TEXT, cw + 6);
    if (c->viewers > 0) {   /* sin dato (o 0) no se muestra "0 espectadores" */
        fmt_count(c->viewers, v, sizeof(v)); snprintf(l, sizeof(l), T("%s espectadores"), v);
        gfx_text_fit(&font_small, x, y + ch + 19, l, C_FAINT, cw + 6);
    }
    return ui_click(x - 5, y - 5, cw + 10, hit_h);
}

static void draw_hero(int top) {
    const kstream_t *s = filtered_stream(0);
    int x = MX, cw = 80, chh = 106, tx;
    if (top + HERO_H < VIEW_Y - 8 || top >= CONTENT_B) return;
    if (!s) {
        gfx_text(&font_bold, MX, top + 50, live_loaded ? (live_err[0] ? T("No se pudo cargar la lista") : T("No hay directos para este filtro")) : T("Cargando..."), C_DIM);
        return;
    }
    const kimg_t *th = thumb_get(s->thumb);
    if (th) { hero_prepare(th); hero_draw(0, top - 4, SCR_W, HERO_H + 4); }
    /* portada de la categoria (si esta en la fila de categorias) o el avatar */
    const tcat_t *cat = NULL; int k;
    for (k = 0; k < nhome_cats; k++) if (s->cat[0] && !strcmp(home_cats[k].name, s->cat)) { cat = &home_cats[k]; break; }
    const kimg_t *bx = cat ? thumb_get(cat->boxart) : NULL;
    int y = top + 14;
    if (bx) gfx_blit_scaled_round(bx->px, bx->w, bx->h, x, y, cw, chh, 6);
    else avatar(s, s->avatar, x + 2, y + 13, 76, 1);
    if (ui_click(x, y, cw, chh)) { h_act = HA_OPEN; h_arg = 0; }
    tx = x + cw + 18;
    text_bold(&font_small, tx, y + 4, T("EN VIVO"), 0xFF4A4A);
    text_bold(&font_title, tx, y + 19, s->name, 0xFFFFFF);
    char v[24], l[160];
    fmt_count(s->viewers, v, sizeof(v));
    snprintf(l, sizeof(l), T("%s%s%s espectadores"), s->cat, s->cat[0] ? "  \xc2\xb7  " : "", v);
    gfx_text_fit(&font_body, tx, y + 49, l, C_TEXT, SCR_W / 2);
    gfx_text_fit(&font_small, tx, y + 68, s->title, C_DIM, SCR_W / 2 - 10);
    int bw = gfx_text_w(&font_bold, T("Ver ahora")) + 13 + 8 + 26;
    if (ui_button(tx, y + 87, bw, 28, T("Ver ahora"), IC_PLAY, BS_ACCENT, 0)) { h_act = HA_WATCHNOW; h_arg = 0; }
}
static void draw_cat_header(int top) {
    const kimg_t *bx = thumb_get(cur_game_box);
    int y = top + 12;
    if (bx) { hero_prepare(bx); hero_draw(0, top - 4, SCR_W, CAT_HDR_H + 4); gfx_blit_scaled_round(bx->px, bx->w, bx->h, MX, y, 76, 101, 6); }
    else { gfx_rrect(MX, y, 76, 101, 6, C_ACCENT2, 255); gfx_text_c(&font_title, MX + 38, y + 36, "?", 0xFFFFFF); }
    int tx = MX + 94;
    text_bold(&font_small, tx, y + 6, T("CATEGOR\xc3\x8d" "A"), C_LINK);
    text_bold(&font_title, tx, y + 22, cur_game_name, 0xFFFFFF);
    char v[24], l[80]; fmt_count(cur_game_viewers, v, sizeof(v));
    if (cur_game_viewers > 0) snprintf(l, sizeof(l), T("%s espectadores  \xc2\xb7  Idioma: %s"), v, k_lang_name(k_lang));
    else snprintf(l, sizeof(l), T("Idioma: %s"), k_lang_name(k_lang));
    gfx_text_fit(&font_body, tx, y + 54, l, C_TEXT, MW - 220);
    if (ui_click(tx, y + 52, MW - 220, 20)) h_act = HA_LANG;
    int bw = gfx_text_w(&font_bold, T("Explorar")) + 13 + 8 + 26;
    if (ui_button(tx, y + 78, bw, 28, T("Explorar"), IC_BACK, BS_NORMAL, 0)) h_act = HA_BACKCAT;
}
/* interfaz nueva: fila de categorias del Inicio tambien con la cruceta (Arriba desde la primera fila de directos) */
static int hcsel = 0;   /* hrow: main.c (tiras) */
/* v1.8.6: fila horizontal de canales vistos recientemente (Recientes) */
static void draw_recents(int top) {
    int n = recent_count();
    if (n <= 0) return;
    if (top + REC_H < VIEW_Y || top >= CONTENT_B) return;
    text_bold(&font_bold, MX, top + 2, T("Recientes"), C_TEXT);
    int pw = 128, ph = 32, gap = 8, step = pw + gap;
    int content = n * step - gap;
    int maxs = content > MW ? content - MW : 0;
    if (rec_sel >= n) rec_sel = n - 1;
    if (rec_sel < 0) rec_sel = 0;
    if (hrow == 3 && !in_ptr.valid) {
        int fx = rec_sel * step;
        if (fx < rec_sc_t) rec_sc_t = fx;
        if (fx + pw > rec_sc_t + MW) rec_sc_t = fx + pw - MW;
    }
    if (rec_sc_t > maxs) rec_sc_t = maxs;
    if (rec_sc_t < 0) rec_sc_t = 0;
    rec_sc += (rec_sc_t - rec_sc) / 3;
    if (abs(rec_sc_t - rec_sc) < 3) rec_sc = rec_sc_t;
    int ry = top + 24;
    if (maxs > 0 && in_ptr.valid && in_ptr.y >= ry - 4 && in_ptr.y < ry + ph + 4) {
        if (in_ptr.x >= MX && in_ptr.x < MX + 24 && rec_sc_t > 0) rec_sc_t -= 8;
        else if (in_ptr.x >= MX + MW - 24 && in_ptr.x < MX + MW && rec_sc_t < maxs) rec_sc_t += 8;
    }
    int cx0, cy0, cx1, cy1;
    gfx_get_clip(&cx0, &cy0, &cx1, &cy1);
    gfx_clip(MX - 2, ry - 4, MW + 4, ph + 8);
    for (int i = 0; i < n; i++) {
        const recent_t *rc = recent_get(i);
        if (!rc) continue;
        int x = MX + i * step - rec_sc;
        if (x + pw < MX - 4 || x > MX + MW + 4) continue;
        int hov = ui_hover(x, ry, pw, ph);
        int foc = hrow == 3 && rec_sel == i && !in_ptr.valid;
        if (hov) { hrow = 3; rec_sel = i; }
        gfx_rrect(x, ry, pw, ph, 8, (hov || foc) ? 0x2E2E36 : C_PANEL, 255);
        gfx_rframe(x, ry, pw, ph, 8, (hov || foc) ? 2 : 1, (hov || foc) ? C_ACCENT : C_LINE, 255);
        gfx_circle(x + 15, ry + ph / 2, 9, rc->color, 255);
        /* Inicial: ASCII imprimible del nombre en mayuscula; si empieza con UTF-8 multibyte, copiar el
         * codepoint completo; si esta vacio o es invalido, usar la inicial del slug (login ASCII). */
        char ini[5] = { 0 };
        {
            unsigned char c0 = (unsigned char)rc->name[0];
            int n = c0 < 0x80 ? 1 : (c0 & 0xE0) == 0xC0 ? 2 : (c0 & 0xF0) == 0xE0 ? 3 : (c0 & 0xF8) == 0xF0 ? 4 : 0;
            int ok = n > 0 && c0 >= 0x20;
            for (int k = 1; ok && k < n; k++)
                if (((unsigned char)rc->name[k] & 0xC0) != 0x80) ok = 0;
            if (ok && n == 1) ini[0] = (char)toupper(c0);
            else if (ok) { memcpy(ini, rc->name, (size_t)n); ini[n] = 0; }
            else {
                unsigned char s0 = (unsigned char)rc->slug[0];
                ini[0] = (s0 >= 0x20 && s0 < 0x80) ? (char)toupper(s0) : '?';
            }
        }
        gfx_text_c(&font_small, x + 15, ry + ph / 2 - font_small.line_h / 2, ini, 0xFFFFFF);
        gfx_text_fit(&font_small, x + 29, ry + (ph - font_small.line_h) / 2, rc->name, (hov || foc) ? 0xFFFFFF : C_TEXT, pw - 35);
        if (ui_click(x, ry, pw, ph)) { h_act = HA_RECENT; h_arg = i; }
    }
    gfx_clip(cx0, cy0, cx1 - cx0, cy1 - cy0);
}

static int home_cat_n(void) { int m = cat_row_n(); return (cur_game[0] || !nhome_cats) ? 0 : (m < nhome_cats ? m : nhome_cats); }
static void draw_home_cats(int top) {
    int i, maxn = cat_row_n(), cw = cat_cw(), step = MW / maxn, y = top;
    if (!nhome_cats || top + cats_h() < VIEW_Y - 8 || top >= CONTENT_B) return;
    text_bold(&font_bold, MX, y, T("Categor\xc3\xad" "as que te pueden gustar"), 0xFFFFFF);
    int isz = 22 * 9 / 20, tw = gfx_text_w(&font_bold, T("Ver todas")) + isz + 8 + 16;
    if (ui_button(MX + MW - tw, y - 2, tw, 22, T("Ver todas"), IC_NEXT, BS_NORMAL, 0)) h_act = HA_ALLCATS;
    y += 28;
    if (maxn > nhome_cats) maxn = nhome_cats;
    for (i = 0; i < maxn; i++) {
        int x = MX + i * step + 3, foc = hrow == 1 && hcsel == i && !in_ptr.valid;
        if (in_ptr.valid && ui_hover(x - 5, y - 5, cw + 10, cw * 4 / 3 + 42)) { hrow = 1; hcsel = i; }
        if (cover_card(&home_cats[i], x, y, cw, foc, 0)) { h_act = HA_OPENCAT; h_arg = i; }
    }
}
static void draw_live_header(int top) {
    int i, cx;
    if (top + LIVE_HDR_H < VIEW_Y - 8 || top >= CONTENT_B) return;
    text_bold(&font_bold, MX, top, (cur_game[0] || live_tab) ? T("Canales en vivo") : T("Canales en vivo recomendados"), 0xFFFFFF);
    if (cur_game[0]) return;
    int cy = top + 24;
    cx = MX;
    char lab[40]; snprintf(lab, sizeof(lab), T("Idioma: %s"), k_lang_name(k_lang));
    int lw = chip(cx, cy, lab, 0, 0);
    if (ui_click(cx, cy, lw, 22)) h_act = HA_LANG;
    cx += lw + 8;
    gfx_rect(cx - 4, cy + 3, 1, 16, C_LINE);
    for (i = 0; i <= ncats; i++) {
        const char *t = i ? cats[i - 1] : T("Todo");
        int w = gfx_text_w(&font_small, t) + 18;
        if (cx + w > MX + MW - 34) break;
        chip(cx, cy, t, cat_sel == i, 0);
        if (ui_click(cx, cy, w, 22)) { h_act = HA_CAT; h_arg = i; }
        cx += w + 6;
    }
    if (ui_button(MX + MW - 28, cy - 1, 28, 24, NULL, IC_NEXT, BS_NORMAL, 0)) h_act = HA_REFRESH;
}
/* ---------------------------------------------------------------- carrusel destacado (v1.5, como la portada de twitch.tv)
 * Tarjeta central grande = miniatura fija 16:9 + panel blanco (avatar, nombre violeta, juego, espectadores,
 * idioma); a los costados asoman, mas chicas y oscuras, la anterior y la siguiente; flechas izquierda/derecha.
 * Cruceta: Izq/Der cambian de destacado, Abajo baja a las categorias/directos, A abre el canal. */

static int car_cx, car_cy, car_cw, car_ch, car_iw;          /* tarjeta central (ultimo dibujo) */
static int car_sx[2], car_sy, car_sw, car_sh;               /* laterales: 0 = izquierda, 1 = derecha */
static int car_ax[2], car_ay;                              /* flechas */
static int car_hover_arrow = 0;                            /* -1 / +1 si el puntero esta sobre una flecha */
static int car_wrap(int i) { return car_n > 0 ? (i % car_n + car_n) % car_n : 0; }
static void car_move(int dir) { if (car_n > 1) car_sel = car_wrap(car_sel + dir); }
static const char *car_lang_name(const char *code) {
    int i;
    for (i = 0; i < k_nlangs; i++) if (!strcasecmp(k_langs[i], code)) return k_lang_name(i);
    return code;
}
/* chevron "<" o ">" */
static void car_chevron(int cx, int cy, int dir, int s, u32 c) {
    gfx_line(cx - dir * s / 2, cy - s, cx + dir * s / 2, cy, 3, c);
    gfx_line(cx + dir * s / 2, cy, cx - dir * s / 2, cy + s, 3, c);
}
static void car_side(const kstream_t *s, int x, int y, int w, int h) {
    const kimg_t *im = thumb_get(s->thumb);
    if (im) gfx_blit_scaled_round(im->px, im->w, im->h, x, y, w, h, 4);
    else { gfx_rrect(x, y, w, h, 4, gfx_mix(s->color, C_BG, 80), 255); }
    gfx_rect_a(x, y, w, h, 0x000000, 150);
}
static void draw_carousel(int top) {
    int ws = gfx_widescreen();
    int h = ws ? 172 : 150, iw = h * 16 / 9, pw = ws ? 176 : 150, cw = iw + pw;
    int cx = (SCR_W - cw) / 2, cy = top + 10;
    int sh = h * 78 / 100, sw = sh * 16 / 9, peek = ws ? 118 : 66;
    car_hover_arrow = 0;
    if (top + CAR_H < VIEW_Y - 8 || top >= CONTENT_B) return;
    if (!car_n) {
        gfx_text(&font_bold, MX, top + 60, live_loaded ? (live_err[0] ? T("No se pudo cargar la lista") : T("No hay directos para este filtro")) : T("Cargando..."), C_DIM);
        return;
    }
    if (car_sel >= car_n) car_sel = 0;
    const kstream_t *s = &car_items[car_sel];
    car_cx = cx; car_cy = cy; car_cw = cw; car_ch = h; car_iw = iw;
    car_sy = cy + (h - sh) / 2; car_sw = sw; car_sh = sh;
    car_sx[0] = cx - peek; car_sx[1] = cx + cw + peek - sw;
    /* laterales (atras) */
    if (car_n > 1) {
        int l = car_wrap(car_sel - 1), r = car_wrap(car_sel + 1);
        car_side(&car_items[l], car_sx[0], car_sy, sw, sh);
        if (r != l) car_side(&car_items[r], car_sx[1], car_sy, sw, sh);
        if (ui_click(car_sx[0], car_sy, peek, sh)) car_move(-1);
        if (ui_click(cx + cw, car_sy, peek, sh)) car_move(1);
    }
    /* tarjeta central: sombra, miniatura, panel blanco */
    const kimg_t *th = thumb_get(s->thumb);
    gfx_rect(cx + iw, cy, pw, h, 0xFFFFFF);          /* panel blanco */
    if (th) gfx_blit_scaled(th->px, th->w, th->h, cx, cy, iw, h);
    else placeholder(s, cx, cy, iw, h, &font_big);
    {   /* EN DIRECTO rojo, arriba a la izquierda de la miniatura */
        int bw = gfx_text_w(&font_small, T("EN DIRECTO")) + 14;
        gfx_rrect(cx + 10, cy + 8, bw, 20, 3, 0xEB0400, 255);
        text_bold(&font_small, cx + 17, cy + 10, T("EN DIRECTO"), 0xFFFFFF);
    }
    /* panel blanco */
    int px = cx + iw, pad = 12, av = ws ? 44 : 38;
    avatar(s, s->avatar, px + pad, cy + 18, av, 0);
    int tx = px + pad + av + 10, tw = px + pw - pad - tx;
    gfx_text_fit(&font_bold, tx, cy + 20, s->name, 0x772CE8, tw);
    gfx_text_fit(&font_bold, tx + 1, cy + 20, s->name, 0x772CE8, tw - 1);
    gfx_text_fit(&font_small, tx, cy + 40, s->cat, 0x53535F, tw);
    char v[24], l[48];
    fmt_count(s->viewers, v, sizeof(v));
    snprintf(l, sizeof(l), T("%s espectadores"), v);
    gfx_text_fit(&font_small, px + pad, cy + 18 + av + 10, l, 0x0E0E10, pw - 2 * pad);   /* ancho completo: no se corta */
    if (s->lang[0]) {
        const char *ln = car_lang_name(s->lang);
        int lw = gfx_text_w(&font_small, ln) + 16;
        gfx_rrect(px + pad, cy + 18 + av + 32, lw, 22, 11, 0xE6E6EA, 255);
        gfx_text(&font_small, px + pad + 8, cy + 18 + av + 35, ln, 0x0E0E10);
    }
    /* foco / hover: borde violeta */
    int foc = hrow == 2 && !in_ptr.valid;
    int hov = ui_hover(cx, cy, cw, h);
    if (foc || hov) gfx_rframe(cx - 3, cy - 3, cw + 6, h + 6, 8, 3, C_ACCENT, 255);
    if (ui_click(cx, cy, cw, h)) { h_act = HA_OPENCAR; h_arg = car_sel; }
    /* flechas */
    if (car_n > 1) {
        int k;
        car_ay = cy + h / 2;
        car_ax[0] = ws ? 16 : 12; car_ax[1] = SCR_W - car_ax[0];
        for (k = 0; k < 2; k++) {
            int dir = k ? 1 : -1, on = ui_hover(car_ax[k] - 16, car_ay - 22, 32, 44);
            if (on) { car_hover_arrow = dir; gfx_circle(car_ax[k], car_ay, 15, 0x2C2C31, 255); }
            car_chevron(car_ax[k], car_ay, dir, 9, on ? 0xFFFFFF : 0xADADB8);
            if (ui_click(car_ax[k] - 16, car_ay - 22, 32, 44)) car_move(dir);
        }
    }
    /* pedir las miniaturas de los vecinos para que el cambio sea inmediato (carga diferida) */
    if (car_n > 1) { thumb_get(car_items[car_wrap(car_sel - 1)].thumb); thumb_get(car_items[car_wrap(car_sel + 1)].thumb); }
}

/* ---------------------------------------------------------------- tiras por categoria (Inicio, v1.6) */
/* el scroll vertical deja entera la tira k */
static void strip_ensure_visible(int k) {
    int top = strip_top(k) - 6, bot = strip_top(k) + HS_PITCH - 2;
    if (top < scroll_t) scroll_t = top;
    if (bot > scroll_t + VIEW_H) scroll_t = bot - VIEW_H;
    /* sin una franja del carrusel bajo la barra de arriba: o se ve entero o nada (si la tira entra igual) */
    if (scroll_t > 0 && scroll_t < CAR_H && bot <= CAR_H + VIEW_H) scroll_t = CAR_H;
    if (scroll_t < 0) scroll_t = 0;
}
/* flechitas de borde de una fila + el puntero en el borde la desplaza */
static void strip_edge(int *t, int y, int h, int content, int view) {
    int max = content - view, ptr = in_ptr.valid;
    if (max < 0) max = 0;
    if (*t > max) *t = max;
    if (max > 0 && *t < max) { gfx_rrect(SCR_W - 30, y + h / 2 - 15, 24, 30, 6, C_PANEL2, 235); gfx_icon(IC_PLAY, SCR_W - 17, y + h / 2, 12, C_ACCENT); }
    if (*t > 0) { gfx_rrect(6, y + h / 2 - 15, 24, 30, 6, C_PANEL2, 235); gfx_icon(IC_BACK, 18, y + h / 2, 12, C_ACCENT); }
    if (!ptr) return;
    if (ui_hover(SCR_W - 28, y, 28, h) && *t < max) { *t += 10; if (*t > max) *t = max; }
    if (ui_hover(0, y, 26, h) && *t > 0) { *t -= 10; if (*t < 0) *t = 0; }
}
/* tarjeta 16:9 de un directo: miniatura, espectadores abajo a la izquierda, nombre del canal debajo */
static int strip_card(const kstream_t *s, int x, int y, int w, int h, int foc) {
    int hov = in_ptr.valid && ui_hover(x, y, w, h + 20);
    const kimg_t *im = thumb_get(s->thumb);
    if (im) gfx_blit_scaled_round(im->px, im->w, im->h, x, y, w, h, 8);
    else {   /* sin miniatura todavia: degradado con las iniciales */
        gfx_vgrad(x, y, w, h, gfx_mix(s->color, C_BG, 60), gfx_mix(s->color, C_BG, 210));
        gfx_text_c(&font_bold, x + w / 2, y + h / 2 - font_bold.line_h / 2 - 6, s->shortn, 0xFFFFFF);
    }
    {   /* punto rojo + espectadores */
        char v[24]; fmt_count(s->viewers, v, sizeof(v));
        int tw = gfx_text_w(&font_small, v), pw = tw + 22;
        gfx_rrect(x + 6, y + h - 24, pw, 18, 3, 0x000000, 175);
        gfx_circle(x + 15, y + h - 15, 3, C_LIVE, 255);
        gfx_text(&font_small, x + 23, y + h - 23, v, 0xFFFFFF);
    }
    if (s->mature) { gfx_rrect(x + w - 34, y + 6, 28, 17, 4, 0x000000, 190); gfx_text(&font_small, x + w - 29, y + 7, "+18", 0xFFFFFF); }
    if (foc || hov) gfx_rframe(x - 3, y - 3, w + 6, h + 6, 10, 3, C_ACCENT, 255);
    gfx_text_fit(&font_small, x, y + h + 4, s->name, (foc || hov) ? 0xFFFFFF : C_DIM, w);
    return hov;
}
/* cabecera sobre las tiras: titulo + SOLO el filtro de idioma (el filtro vale para todas las tiras; sin chips de categoria ni boton de actualizar) */
static void draw_strips_header(int top) {
    if (top + HS_HDR_H < VIEW_Y - 8 || top >= CONTENT_B) return;
    text_bold(&font_bold, MX, top + 4, T("Canales en vivo"), 0xFFFFFF);
    char lab[40]; snprintf(lab, sizeof(lab), T("Idioma: %s"), k_lang_name(k_lang));
    int lw = gfx_text_w(&font_small, lab) + 18, cx = MX + MW - lw;
    chip(cx, top + 2, lab, 0, 0);
    if (ui_click(cx, top + 2, lw, 22)) h_act = HA_LANG;
}
static void draw_strips(int top) {
    int k, ns = home_nstrips(), cw = HS_CW, ch = HS_CH, view = SCR_W - MX;
    int pin = !in_ptr.valid || (in_ptr.y >= VIEW_Y && in_ptr.y < CONTENT_B);
    int lastvis = -1;
    if (!nhome_cats) return;
    draw_strips_header(top - HS_HDR_H);
    for (k = 0; k < ns; k++) {
        int y = top + k * HS_PITCH, r = HS_ROW0 + k;
        if (y > CONTENT_B) break;
        lastvis = k;
        if (y + HS_PITCH < VIEW_Y - 8) continue;
        int st = hstrip_state[k];
        const klist_t *L = &hstrip[k];
        int n = st > 0 ? L->n : 0, items = n + 1;
        if ((st == 1 || st == -1) && hstrip_cat[k] >= 0 && hstrip_cat[k] < nhome_cats) {   /* titulo (tambien en una tira que fallo) */
            const char *cn = home_cats[hstrip_cat[k]].name;
            int tw = gfx_text_w(&font_bold, cn) + 1, hv = pin && ui_hover(MX, y - 2, tw + 90, 22);
            text_bold(&font_bold, MX, y, cn, hv ? C_ACCENT_HI : 0xFFFFFF);
            gfx_text(&font_small, MX + tw + 10, y + 3, T("Ver todas"), hv ? C_ACCENT_HI : C_DIM);
            if (pin && ui_click(MX, y - 2, tw + 90, 22)) { h_act = HA_STRIPALL; h_arg = k; }
        } else gfx_rrect(MX, y + 2, 150, 14, 5, C_PANEL, 255);
        y += 28;
        if (st == -1 && y + 28 >= VIEW_Y && y < CONTENT_B && gettime() >= hstrip_retry[k]) strip_retry(k);   /* fallo: reintentar sola al estar a la vista */
        if (st != 1) {
            int i;
            for (i = 0; i < 6; i++) gfx_rrect(MX + i * (cw + HS_GAP) - hs_sc[k], y, cw, ch, 8, C_PANEL, 255);
            if (st < 0) {   /* fallo: se puede enfocar; A o un clic la reintentan */
                int rw = SCR_W - 2 * MX, hov = pin && in_ptr.valid && ui_hover(MX, y, rw, ch);
                if (hov) hrow = r;
                if ((hrow == r && !in_ptr.valid) || hov) gfx_rframe(MX - 3, y - 3, rw + 6, ch + 6, 10, 3, C_ACCENT, 255);
                gfx_text_c(&font_small, SCR_W / 2, y + ch / 2 - 6, T("Error al cargar \xc2\xb7 A para reintentar"), (hrow == r || hov) ? 0xFFFFFF : C_DIM);
                if (pin && ui_click(MX, y, rw, ch)) strip_retry(k);
            } else gfx_text_c(&font_small, SCR_W / 2, y + ch / 2 - 6, T("Cargando..."), C_DIM);
            continue;
        }
        {   /* la tarjeta elegida siempre entera a la vista */
            int fx = hstrip_sel[k] * (cw + HS_GAP);
            if (hstrip_sel[k] >= items) hstrip_sel[k] = items - 1;
            if (fx < hs_sc_t[k]) hs_sc_t[k] = fx;
            if (fx + cw > hs_sc_t[k] + view - 16) hs_sc_t[k] = fx + cw - view + 16;
            if (hs_sc_t[k] < 0) hs_sc_t[k] = 0;
            hs_sc[k] += (hs_sc_t[k] - hs_sc[k]) / 3; if (abs(hs_sc_t[k] - hs_sc[k]) < 3) hs_sc[k] = hs_sc_t[k];
            if (hs_sc[k] != hs_sc_t[k]) home_anim = 1;
        }
        {
            int i;
            for (i = 0; i < items; i++) {
                int x = MX + i * (cw + HS_GAP) - hs_sc[k];
                if (x + cw < 0 || x > SCR_W) continue;
                int foc = hrow == r && i == hstrip_sel[k] && !in_ptr.valid;
                if (i < n) {
                    int hov = strip_card(&L->v[i], x, y, cw, ch, foc);
                    if (hov && pin) { hstrip_sel[k] = i; hrow = r; }
                    if (pin && ui_click(x, y, cw, ch + 20)) { h_act = HA_STRIP; h_arg = k * 100 + i; }
                } else {   /* ultima: abrir la categoria */
                    int hov = pin && in_ptr.valid && ui_hover(x, y, cw, ch);
                    gfx_rrect(x, y, cw, ch, 8, (hov || foc) ? C_PANEL2 : C_PANEL, 255);
                    gfx_icon(IC_PLAY, x + cw / 2, y + ch / 2 - 12, 16, C_ACCENT);
                    gfx_text_c(&font_small, x + cw / 2, y + ch / 2 + 4, T("Ver todas"), C_TEXT);
                    if (foc || hov) gfx_rframe(x - 3, y - 3, cw + 6, ch + 6, 10, 3, C_ACCENT, 255);
                    if (hov) { hstrip_sel[k] = i; hrow = r; }
                    if (pin && ui_click(x, y, cw, ch)) { h_act = HA_STRIPALL; h_arg = k; }
                }
            }
        }
        strip_edge(&hs_sc_t[k], y, ch, items * (cw + HS_GAP) + 16, view);
    }
    /* pedir la siguiente tira sin pedir: la primera pendiente que quede por encima de la ultima a la vista */
    if (strip_want < 0 && ns > 0 && nhome_cats) {
        int lim = lastvis + 1 < ns ? lastvis + 1 : ns - 1;   /* tambien la de abajo de la vista, asi Abajo encuentra la tira lista */
        for (k = 0; k <= lim; k++) if (hstrip_state[k] == 0) { strip_want = k; break; }
    }
}

static void draw_home(void) {
    int i;
    home_anim = 0;
    gfx_clear(C_BG);
    grid_y_extra = home_extra();
    int sm = strips_mode();
    int ncards = sm ? 0 : nflt + (grid_more() ? 1 : 0);
    int content = grid_content();
    int maxs = content > VIEW_H - 8 ? content - VIEW_H + 8 : 0;
    if (scroll_t > maxs) scroll_t = maxs;
    if (scroll_t < 0) scroll_t = 0;
    scroll += (scroll_t - scroll) / 3;
    if (abs(scroll_t - scroll) < 3) scroll = scroll_t;
    u32 save = UI.down;
    if (in_ptr.valid && (in_ptr.y < VIEW_Y || in_ptr.y >= CONTENT_B)) UI.down &= ~WPAD_BUTTON_A;   /* sin clics a traves de las barras */
    gfx_clip(0, VIEW_Y, SCR_W, VIEW_H);
    int top = VIEW_Y - scroll;
    if (cur_game[0]) { draw_cat_header(top); draw_live_header(top + CAT_HDR_H + 4); }
    else if (live_tab) draw_live_header(top + 6);
    else {
        draw_carousel(top);
        if (recent_count() > 0) draw_recents(top + CAR_H);
        if (nhome_cats) draw_home_cats(top + CAR_H + recents_h());
        draw_strips(top + strips_off());
    }
    for (i = 0; i < ncards; i++) {
        int x, y;
        if (!card_pos(i, &x, &y)) continue;
        int foc = i == sel && !in_ptr.valid && hrow == 0;
        if (in_ptr.valid && ui_hover(x - 5, y - 5, CW + 10, CH + 6)) hrow = 0;
        if (i < nflt) { const kstream_t *card = filtered_stream(i); if (card && draw_card(card, x, y, foc)) { h_act = HA_OPEN; h_arg = i; } }
        else if (draw_more(x, y, foc)) h_act = HA_MORE;
    }
    if (!sm && !nflt && live_loaded) {
        int yy = GRID_Y - scroll + 20;
        if (live_err[0]) {
            char **ln; int n = ui_wrap(&font_small, live_err, MW - 40, &ln), k;
            for (k = 0; k < n && k < 4; k++) gfx_text_c(&font_small, MX + MW / 2, yy + k * 16, ln[k], C_FAINT);
            for (k = 0; k < n; k++) free(ln[k]);
            free(ln);
        } else gfx_text_c(&font_bold, MX + MW / 2, yy, T("No hay directos para este filtro"), C_DIM);
        if (nhidden) gfx_text_c(&font_small, MX + MW / 2, yy + 70, T("(hay canales ocultos por el filtro +18/apuestas)"), C_FAINT);
    }
    gfx_noclip();
    UI.down = save;
    if (sm) {   /* memoria: al asentarse el scroll vertical se sueltan las miniaturas de las filas que quedaron fuera de vista */
        static int settle = 0, last_key = -1;
        int key = scroll_t, hk, moving = scroll != scroll_t;
        for (hk = 0; hk < NSTRIP; hk++) { key = key * 31 + hs_sc_t[hk]; if (hs_sc[hk] != hs_sc_t[hk]) moving = 1; }   /* tambien al desplazar una tira de 10 */
        if (moving) {   /* desplazandose rapido por las tiras: tope de ~3 MB de miniaturas fuera de vista, sin esperar a que se asiente */
            static int tc = 0;
            settle = 0;
            if (++tc >= 15) { tc = 0; thumbs_trim(3072 * 1024); }
        }
        else if (++settle == 12 && last_key != key) {
            last_key = key;
#ifdef HOME_DEMO
            { char m0[300]; thumbs_mem(m0, sizeof m0); dlog("inicio: antes de soltar miniaturas: %s", m0); }
#endif
            thumbs_trim(0);
#ifdef HOME_DEMO
            { char m1[300]; thumbs_mem(m1, sizeof m1); dlog("inicio: miniaturas fuera de vista liberadas: %s", m1); }
#endif
        }
    } else if (nflt > COLS * 3) {
        /* r15: grilla (En vivo / categoria, hasta 120): ventana de miniaturas = filas visibles + GRID_WIN filas arriba y abajo.
         * Las de la ventana se tocan en cada cuadro (las de al lado se precargan y no parpadean al volver); al desplazarse
         * se recorta a ~2,5 MB cada 15 cuadros y, al asentarse, se suelta todo lo que quedo fuera de la ventana. */
#define GRID_WIN 1
#define GRID_KEEP (2304 * 1024)   /* r16: al asentarse, las miniaturas recien vistas (vuelta rapida) hasta 2,25 MB; por debajo del tope en movimiento (2,5 MB) */
        static int gsettle = 0, glast = -1, gtc = 0;
        int rh = CH + CGAP_Y, dir = scroll_t > scroll ? 1 : scroll_t < scroll ? -1 : 0, j, k, w0[2], w1[2], nw;
        int r0 = (scroll - grid_y_extra) / rh, r1 = (scroll + VIEW_H - grid_y_extra) / rh;
        /* r16: al desplazarse, la ventana se corre hacia donde va la grilla: las filas visibles + 1 hacia adelante
         * (atras se sueltan) y, si el destino (scroll_t) ya esta lejos, tambien sus filas, para que al llegar (vuelta
         * rapida) las miniaturas ya esten pedidas y no se vea la inicial de color. Quieta: visibles +-GRID_WIN, y lo de
         * fuera se recorta a GRID_KEEP (no a 0): las filas recien pasadas siguen cargadas para volver sin la inicial. */
        if (!dir) { w0[0] = r0 - GRID_WIN; w1[0] = r1 + GRID_WIN; nw = 1; }
        else {
            int t0 = (scroll_t - grid_y_extra) / rh, t1 = (scroll_t + VIEW_H - grid_y_extra) / rh;
            if (dir > 0) { r1++; t1++; } else { r0--; t0--; }
            if (t0 <= r1 + 1 && t1 >= r0 - 1) { w0[0] = r0 < t0 ? r0 : t0; w1[0] = r1 > t1 ? r1 : t1; nw = 1; }
            else { w0[0] = r0; w1[0] = r1; w0[1] = t0; w1[1] = t1; nw = 2; }
        }
        for (k = 0; k < nw; k++) {
            if (w0[k] < 0) w0[k] = 0;
            for (j = w0[k] * COLS; j < nflt && j < (w1[k] + 1) * COLS; j++) {
                const kstream_t *c = filtered_stream(j);
                if (c) { thumb_get(c->thumb); thumb_get(c->avatar); }
            }
        }
        r0 = w0[0]; r1 = w1[nw - 1];
        if (scroll != scroll_t) { gsettle = 0; if (++gtc >= 15) { gtc = 0; thumbs_trim(2560 * 1024); } }
        else if (++gsettle == 12 && glast != scroll_t) {
            glast = scroll_t;
            thumbs_trim(GRID_KEEP);   /* r16: fuera de la ventana se sueltan las mas viejas primero; quedan las recien vistas */
#ifdef HOME_DEMO
            { char m1[300]; thumbs_mem(m1, sizeof m1); dlog("grilla: filas %d-%d de %d, fuera de la ventana liberadas: %s", r0, r1, (nflt + COLS - 1) / COLS, m1); }
#endif
        }
    }
    if (maxs > 0) {
        if (ui_hover(MX, CONTENT_B - 18, MW, 18) && scroll_t < maxs) scroll_t += 6;
        if (ui_hover(MX, VIEW_Y, MW, 12) && scroll_t > 0) scroll_t -= 6;
    }
    int tb = topbar();
    if (tb) h_act = 100 + tb;
    { static const int g[] = { HG_A, HG_B, HG_DPAD, HG_1, HG_2, HG_MINUS };
      const char *l[] = { T("Seleccionar"), cur_game[0] ? T("Explorar") : (live_tab ? T("Inicio") : T("Ajustes")), T("Moverse"), T("Buscar"), T("Actualizar"), T("Idioma") };
      hint_bar(g, l, gfx_widescreen() ? 6 : 5); }
    if (k_last_mock && k_server_ok) {
        gfx_rrect(MX + 20, CONTENT_B - 30, MW - 40, 24, 6, C_WARN, 240);
        gfx_text_fit(&font_small, MX + 30, CONTENT_B - 26, k_notice[0] ? k_notice : T("DATOS DEMO (Twitch no respondi\xc3\xb3)"), C_DARK, MW - 60);
    }
    ui_draw_toast(CONTENT_B - 6);
}

/* ---------------------------------------------------------------- explorar (categorias) */
static int b_act = 0, b_arg = 0;
#define BGRID_Y (TOP_H + 44)
#define BGRID_H (CONTENT_B - BGRID_Y)
static void draw_browse(void) {
    int i;
    gfx_clear(C_BG);
    int ty = TOP_H + 8;
    int w1 = gfx_text_w(&font_bold, T("Categor\xc3\xad" "as")) + 24;
    gfx_rrect(MX - 2, ty - 4, w1, 28, 9, 0x2C2C31, 255);
    text_bold(&font_bold, MX + 10, ty + 1, T("Categor\xc3\xad" "as"), 0xFFFFFF);
    int tx2 = MX + w1 + 14, w2 = gfx_text_w(&font_bold, T("Canales en vivo")) + 24;
    int hov = ui_hover(tx2 - 2, ty - 4, w2, 28);
    if (hov) gfx_rrect(tx2 - 2, ty - 4, w2, 28, 9, 0x1F1F24, 255);
    gfx_text(&font_bold, tx2 + 10, ty + 1, T("Canales en vivo"), hov ? 0xFFFFFF : C_DIM);
    if (ui_click(tx2 - 2, ty - 4, w2, 28)) b_act = 2;
    int sbw = gfx_text_w(&font_bold, cat_search_q[0] ? T("Todas") : T("Buscar")) + 13 + 8 + 22;
    if (ui_button(MX + MW - sbw, ty - 3, sbw, 26, cat_search_q[0] ? T("Todas") : T("Buscar"), IC_SEARCH, BS_NORMAL, 0))
        b_act = cat_search_q[0] ? 4 : 5;
    {
        char qlab[80];
        if (cat_search_q[0]) snprintf(qlab, sizeof(qlab), T("Búsqueda: %s (%d)"), cat_search_q, bcats.n);
        else snprintf(qlab, sizeof(qlab), T("%d categor\xc3\xad" "as%s"), bcats.n, bcats_more ? T("  \xc2\xb7  m\xc3\xa1s") : "");
        int qx = tx2 + w2 + 14, qw = MX + MW - sbw - 12 - qx;
        if (qw > 40) gfx_text_fit(&font_small, qx, ty + 3, qlab, C_FAINT, qw);
    }
    int extra = (bcats_more && !cat_search_q[0]) ? 1 : 0;
    int nshow = bcats.n + extra;
    int rows = (nshow + BCOLS - 1) / BCOLS, content = rows * (BCH + 12);
    int maxs = content > BGRID_H - 8 ? content - BGRID_H + 8 : 0;
    if (!in_ptr.valid) {
        int top = (bsel / BCOLS) * (BCH + 12), bot = top + BCH;
        if (top < bscroll_t) bscroll_t = top;
        if (bot > bscroll_t + BGRID_H - 8) bscroll_t = bot - BGRID_H + 8;
    }
    if (bscroll_t > maxs) bscroll_t = maxs;
    if (bscroll_t < 0) bscroll_t = 0;
    bscroll += (bscroll_t - bscroll) / 3;
    if (abs(bscroll_t - bscroll) < 3) bscroll = bscroll_t;
    gfx_clip(0, BGRID_Y - 8, SCR_W, BGRID_H + 8);
    u32 save = UI.down;
    if (in_ptr.valid && (in_ptr.y < BGRID_Y - 8 || in_ptr.y >= CONTENT_B)) UI.down &= ~WPAD_BUTTON_A;
    for (i = 0; i < nshow; i++) {
        int x = MX + 3 + (i % BCOLS) * (BW + BGAP), y = BGRID_Y + (i / BCOLS) * (BCH + 12) - bscroll;
        if (y + BCH < BGRID_Y - 8 || y > CONTENT_B) continue;   /* solo las filas visibles piden su portada */
        int h = ui_hover(x - 5, y - 5, BW + 10, BCH), foc = (i == bsel && !in_ptr.valid);
        if (i >= bcats.n) {
            const char *t = bcats_loading ? T("Cargando...") : T("Mostrar m\xc3\xa1s");
            if (h || foc) sel_tile(x - 6, y - 6, BW + 12, BH + 12);
            gfx_rrect(x, y, BW, BH, 6, C_PANEL2, 255);
            gfx_text_fit(&font_bold, x + 6, y + BH / 2 - 8, t, 0xFFFFFF, BW - 12);
            if (ui_click(x - 5, y - 5, BW + 10, BCH)) b_act = 3;
            if (h) bsel = i;
            continue;
        }
        if (cover_card(&bcats.v[i], x, y, BW, foc, 0)) { b_act = 1; b_arg = i; }
        if (h) bsel = i;
    }
    UI.down = save;
    gfx_noclip();
    if (!bcats.n) gfx_text_c(&font_bold, MX + MW / 2, BGRID_Y + 100, bloaded ? (berr[0] ? berr : T("Sin categor\xc3\xad" "as")) : T("Cargando..."), C_DIM);
    if (maxs > 0) {
        if (ui_hover(MX, CONTENT_B - 18, MW, 18) && bscroll_t < maxs) bscroll_t += 6;
        if (ui_hover(MX, BGRID_Y - 4, MW, 12) && bscroll_t > 0) bscroll_t -= 6;
    }
    /* Auto-load the next page when the last rows come into view. */
    if (bcats_more && !bcats_loading && !cat_search_q[0] && bcats.n) {
        int lasty = BGRID_Y + ((bcats.n - 1) / BCOLS) * (BCH + 12) - bscroll;
        if (lasty < CONTENT_B - 20 || bsel >= bcats.n - 2 * BCOLS) b_act = 3;
    }
    int tb = topbar();
    if (tb) b_act = 100 + tb;
    { static const int g[] = { HG_A, HG_B, HG_DPAD, HG_1, HG_2 };
      const char *l[] = { T("Abrir"), T("Volver"), T("Moverse"), T("Buscar"), T("Actualizar") };
      hint_bar(g, l, 5); }
    ui_draw_toast(CONTENT_B - 6);
}

/* ---------------------------------------------------------------- busqueda */
static int s_act = 0, s_arg = 0;
/* interfaz nueva: fila de abajo = transmisiones en vivo del resultado o, sin busqueda, directos destacados del
   inicio. rsel recorre canales -> categorias -> esa fila (cruceta); s_ncat / s_nlive = lo que se dibujo. */
static const kstream_t *s_live[8]; static int s_nlive = 0, s_ncat = 0;
/* scroll vertical del panel de resultados (la fila de directos quedaba debajo de la barra de ayuda):
   sigue al foco de la cruceta y, con el puntero, se mueve al acercarse al borde de abajo / arriba */
static int s_vy = 0, s_vy_t = 0; static char s_vq[64] = "";
static void draw_search(void) {
    int i, wide = gfx_widescreen();
    gfx_clear(C_BG);
    if (strcmp(s_vq, search_q)) { snprintf(s_vq, sizeof(s_vq), "%s", search_q); s_vy = s_vy_t = 0; }
    int rx = KBD_X + KBD_W + 22, rw = SCR_W - MX - rx, y = TOP_H + 6 - s_vy;
    int r_top[3] = { 0, 0, 0 }, r_bot[3] = { 0, 0, 0 };   /* filas en coordenadas sin scroll */
    u32 save = UI.down;
    if (in_ptr.valid && (in_ptr.y < TOP_H || in_ptr.y >= CONTENT_B)) UI.down &= ~WPAD_BUTTON_A;
    sui_kb_dock_draw(KBD_X, KBD_Y, KBD_W, KBD_H, search_q, T("Canal o categor\xc3\xad" "a"), 0);
    if (!sui_kb_dock_active) {
        if (ui_hover(KBD_X, KBD_Y, KBD_W, KBD_H)) gfx_rframe(KBD_X, KBD_Y, KBD_W, KBD_H, 12, 2, C_ACCENT, 255);
        if (ui_click(KBD_X, KBD_Y, KBD_W, KBD_H)) s_act = 4;
    }
    int extra = valid_login(search_q) ? 1 : 0, n = results.n + extra;
    int kbd_on = sui_kb_dock_active;
    int pin = !in_ptr.valid || (in_ptr.y >= TOP_H && in_ptr.y < CONTENT_B);   /* puntero dentro del area visible */
    s_ncat = 0; s_nlive = 0;
    gfx_clip(rx - 10, TOP_H, SCR_W - rx + 10, CONTENT_B - TOP_H);
    if (!search_q[0]) {
        gfx_icon(IC_SEARCH, rx + rw / 2, TOP_H + 70, 40, C_PANEL2);
        gfx_text_c(&font_title, rx + rw / 2, TOP_H + 104, T("Busc\xc3\xa1 canales y categor\xc3\xad" "as"), C_TEXT);
        gfx_text_c(&font_small, rx + rw / 2, TOP_H + 136, T("Escrib\xc3\xad con el teclado de la izquierda (o un teclado USB)."), C_DIM);
        y = TOP_H + 190;
    } else {
        /* canales: fila de avatares redondos */
        char t[96];
        r_top[0] = y + s_vy;
        text_bold(&font_bold, rx, y, T("Canales"), 0xFFFFFF);
        snprintf(t, sizeof(t), T("Resultados para \"%s\""), search_q);
        gfx_text_fit(&font_small, rx + gfx_text_w(&font_bold, T("Canales")) + 16, y + 2, t, C_FAINT, rw - 100);
        y += 26;
        int d = wide ? 66 : 54, step = d + (wide ? 34 : 26), vis = rw / step;
        if (vis < 1) vis = 1;
        if (rsel < n) {
            if (rsel < rscroll) rscroll = rsel;
            if (rsel >= rscroll + vis) rscroll = rsel - vis + 1;
        }
        if (rscroll > (n > vis ? n - vis : 0)) rscroll = n > vis ? n - vis : 0;
        if (rscroll < 0) rscroll = 0;
        int ox = rx + (rw - vis * step) / 2 * 0;
        for (i = 0; i < vis && rscroll + i < n; i++) {
            int k = rscroll + i, x = ox + i * step, ax = x + (step - d) / 2;
            int foc = k == rsel && !in_ptr.valid && !kbd_on, hov = ui_hover(x, y - 4, step - 4, d + 50);
            if (foc || hov) sel_tile(x - 2, y - 6, step, d + 54);
            if (extra && k == 0) {
                gfx_circle(ax + d / 2, y + d / 2, d / 2, C_ACCENT, 255);
                gfx_icon(IC_PLAY, ax + d / 2 + 2, y + d / 2, d / 3, 0xFFFFFF);
                gfx_text_fit(&font_bold, x + 4, y + d + 8, search_q, 0xFFFFFF, step - 10);
                gfx_text_fit(&font_small, x + 4, y + d + 26, T("Ir al canal"), C_DIM, step - 10);
            } else {
                const kstream_t *s = &results.v[k - extra];
                if (s->live > 0) gfx_circle(ax + d / 2, y + d / 2, d / 2 + 3, C_ACCENT, 255);
                avatar(s, s->avatar, ax, y, d, 0);
                if (s->live > 0) { int bw = gfx_text_w(&font_small, T("EN VIVO")) + 12; live_badge(ax + (d - bw) / 2, y + d - 12); }
                int nw = gfx_text_w(&font_bold, s->name);
                gfx_text_fit(&font_bold, x + 4 + (nw < step - 10 ? (step - 10 - nw) / 2 : 0), y + d + 8, s->name, 0xFFFFFF, step - 10);
                char f[64], v[24];
                fmt_count(s->live > 0 ? s->viewers : s->followers, v, sizeof(v));
                snprintf(f, sizeof(f), s->live > 0 ? T("%s espectadores") : T("%s seguidores"), v);
                int fw = gfx_text_w(&font_small, f);
                gfx_text_fit(&font_small, x + 4 + (fw < step - 10 ? (step - 10 - fw) / 2 : 0), y + d + 26, f, C_FAINT, step - 10);
            }
            if (ui_click(x, y - 4, step - 4, d + 50)) { s_act = 1; s_arg = k; }
            if (hov && pin) rsel = k;
        }
        if (!n) gfx_text(&font_bold, rx, y + 20, search_err[0] ? search_err : T("Sin resultados"), C_DIM);
        y += d + 62;
        r_bot[0] = y - 6 + s_vy;
        /* categorias */
        if (search_cats.n) {
            int cw = wide ? 74 : 62, cstep = cw + 22, maxn = rw / cstep, k;
            r_top[1] = y + s_vy;
            text_bold(&font_bold, rx, y, T("Categor\xc3\xad" "as"), 0xFFFFFF);
            y += 28;
            if (maxn > search_cats.n) maxn = search_cats.n;
            for (k = 0; k < maxn; k++) {
                int cx = rx + 4 + k * cstep, foc = rsel == n + k && !in_ptr.valid && !kbd_on;
                if (pin && ui_hover(cx - 5, y - 5, cw + 10, cw * 4 / 3 + 40)) rsel = n + k;
                if (cover_card(&search_cats.v[k], cx, y, cw, foc, 1)) { s_act = 3; s_arg = k; }
            }
            s_ncat = maxn;
            y += cw * 4 / 3 + 50;
            r_bot[1] = y - 8 + s_vy;
        }
    }
    {
        /* transmisiones en vivo (canales del resultado que estan en vivo) o directos destacados */
        if (search_q[0] || y < CONTENT_B - 40) {
            int cw = wide ? 150 : 124, chh = cw * 9 / 16, cstep = cw + 14, maxn = rw / cstep, k, feat = !search_q[0];
            if (maxn > 8) maxn = 8;
            if (feat) { for (k = 0; k < nflt && s_nlive < maxn; k++) { const kstream_t *fs = filtered_stream(k); if (fs) s_live[s_nlive++] = fs; } }
            else for (k = 0; k < results.n && s_nlive < maxn; k++) if (results.v[k].live > 0) s_live[s_nlive++] = &results.v[k];
            if (s_nlive) {
                r_top[2] = y + s_vy;
                text_bold(&font_bold, rx, y, feat ? T("Directos destacados") : T("Transmisiones en vivo"), 0xFFFFFF);
                y += 26;
                for (k = 0; k < s_nlive; k++) {
                    const kstream_t *ls = s_live[k];
                    int x = rx + 4 + k * cstep, hov = ui_hover(x - 4, y - 4, cw + 8, chh + 30);
                    int foc = rsel == n + s_ncat + k && !in_ptr.valid && !kbd_on;
                    if (hov && pin) rsel = n + s_ncat + k;
                    if (hov || foc) sel_tile(x - 6, y - 6, cw + 12, chh + 34);
                    card_thumb(ls, x, y, cw, chh);
                    live_badge(x + 5, y + 5);
                    gfx_text_fit(&font_small, x, y + chh + 4, feat ? ls->name : (ls->title[0] ? ls->title : ls->name), (hov || foc) ? 0xFFFFFF : C_TEXT, cw);
                    if (feat) gfx_text_fit(&font_small, x, y + chh + 19, ls->title, C_FAINT, cw);
                    if (ui_click(x - 4, y - 4, cw + 8, chh + 30)) { s_act = 5; s_arg = k; }
                }
                y += chh + (feat ? 36 : 22);
                r_bot[2] = y + s_vy;
            }
        }
    }
    {   /* scroll vertical: limite, foco de la cruceta y bordes con el puntero */
        int vt = TOP_H + 6, vb = CONTENT_B - 6, maxs = y + s_vy - vb, fr;
        if (maxs < 0) maxs = 0;
        if (!in_ptr.valid && !kbd_on && (n + s_ncat + s_nlive)) {
            fr = rsel < n ? 0 : (rsel < n + s_ncat ? 1 : 2);
            if (r_bot[fr] > r_top[fr]) {
                if (r_bot[fr] - s_vy_t > vb) s_vy_t = r_bot[fr] - vb;
                if (r_top[fr] - s_vy_t < vt) s_vy_t = r_top[fr] - vt;
                if (fr == 0) s_vy_t = 0;
            }
        } else if (in_ptr.valid && in_ptr.x >= rx - 10) {
            if (in_ptr.y >= CONTENT_B - 26 && in_ptr.y < CONTENT_B) s_vy_t += 6;
            else if (in_ptr.y >= TOP_H && in_ptr.y < TOP_H + 16) s_vy_t -= 6;
        }
        if (s_vy_t > maxs) s_vy_t = maxs;
        if (s_vy_t < 0) s_vy_t = 0;
        if (s_vy != s_vy_t) { int dv = (s_vy_t - s_vy) / 3; s_vy += dv ? dv : (s_vy_t > s_vy ? 1 : -1); }
        if (s_vy > 0) gfx_icon(IC_UP, rx + rw / 2, TOP_H + 8, 10, C_FAINT);
        if (s_vy < maxs) gfx_icon(IC_DOWN, rx + rw / 2, CONTENT_B - 8, 10, C_FAINT);
    }
    gfx_noclip();
    UI.down = save;
    int tb = topbar();
    if (tb) s_act = 100 + tb;
    if (sui_kb_dock_active) {
        static const int g[] = { HG_A, HG_B, HG_PLUS, HG_MINUS, HG_DPAD };
        const char *l[] = { T("Escribir"), T("Borrar"), T("Buscar"), T("Cancelar"), T("Moverse") };
        hint_bar(g, l, 5);
    } else {
        static const int g[] = { HG_A, HG_B, HG_DPAD, HG_1 };
        const char *l[] = { T("Abrir canal"), T("Volver"), T("Moverse"), T("Nueva b\xc3\xbasqueda") };
        hint_bar(g, l, 4);
    }
    ui_draw_toast(CONTENT_B - 6);
}

/* ---------------------------------------------------------------- seguidos */
typedef struct { char slug[48], name[48], avatar[768]; } foff_t;
static klist_t fol_live;
static foff_t fol_off[24];
static int nfol_off = 0, fol_loaded = 0, fol_state = 0, fsel = 0, fscroll = 0, fscroll_t = 0;   /* fol_state: 0 ok, 1 sin sesion, 2 falta permiso, 3 error */
static char fol_err[220] = "";
static int f_act = 0, f_arg = 0;
#define FCOLS (gfx_widescreen() ? 4 : 3)
#define OCOLS (gfx_widescreen() ? 8 : 6)
#define FCW   ((MW - (FCOLS - 1) * 16) / FCOLS)
#define FTH   (FCW * 9 / 16)
#define FCH   (FTH + 52)
#define OSTEP (MW / OCOLS)
#define OD    (gfx_widescreen() ? 72 : 64)
static void load_follows(void) {
    klist_clear(&fol_live); nfol_off = 0; fol_err[0] = 0; fsel = 0; fscroll = fscroll_t = 0;
    fol_loaded = 1; fol_state = 0;
#ifdef HOME_DEMO
    /* SOLO capturas de prueba en Dolphin (sin sesion): canales del feed como si fueran seguidos */
    if (!auth_follows_allowed()) {
        int i;
        for (i = 0; i < live.n && i < 12; i++) {
            if (i < 4) { kstream_t *s = klist_add(&fol_live); if (s) *s = live.v[i]; }
            else if (nfol_off < 24) { foff_t *o = &fol_off[nfol_off++]; snprintf(o->slug, sizeof(o->slug), "%s", live.v[i].slug); snprintf(o->name, sizeof(o->name), "%s", live.v[i].name); snprintf(o->avatar, sizeof(o->avatar), "%s", live.v[i].avatar); }
        }
        return;
    }
#endif
    if (!auth_ready() && !auth_has_session()) { fol_state = 1; return; }
    if (!auth_follows_allowed()) { fol_state = auth_ready() ? 2 : 1; return; }
    char *json = malloc(65536), q[2300];
    if (!json) { fol_state = 3; snprintf(fol_err, sizeof(fol_err), "%s", T("Sin memoria")); return; }
    sui_busy(T("Seguidos"), T("Cargando tus canales seguidos..."));
    long code;
    snprintf(q, sizeof(q), "user_id=%s&first=24", auth_user_id());
    BUSY(code = auth_follow_read(2, q, json, 65536));
    const char *data = code == 200 ? jget(json, "data") : NULL, *e, *v;
    if (code != 200 || !data) { fol_state = 3; snprintf(fol_err, sizeof(fol_err), T("No se pudo consultar Seguidos (HTTP %ld)."), code); }
    else for (e = jarr_first(data); e; e = jarr_next(e)) {
        char type[20] = "";
        if ((v = jget(e, "type"))) jstr(v, type, sizeof(type));
        if (strcmp(type, "live")) continue;
        kstream_t *s = klist_add(&fol_live);
        if (!s) break;
        memset(s, 0, sizeof(*s));
        if ((v = jget(e, "user_login"))) jstr(v, s->slug, sizeof(s->slug));
        if ((v = jget(e, "user_name"))) jstr(v, s->name, sizeof(s->name));
        if ((v = jget(e, "game_name"))) jstr(v, s->cat, sizeof(s->cat));
        if ((v = jget(e, "title"))) jstr(v, s->title, sizeof(s->title));
        if ((v = jget(e, "started_at"))) jstr(v, s->start, sizeof(s->start));
        if ((v = jget(e, "language"))) jstr(v, s->lang, sizeof(s->lang));
        if ((v = jget(e, "viewer_count"))) s->viewers = (int)jnum(v);
        if ((v = jget(e, "is_mature"))) s->mature = *jws(v) == 't';
        s->live = 1; s->src = SRC_TWITCH;
        snprintf(s->thumb, sizeof(s->thumb), "https://static-cdn.jtvnw.net/previews-ttv/live_user_%s-224x126.jpg", s->slug);
        kstream_style(s);
    }
    if (fol_state == 0) {
        snprintf(q, sizeof(q), "user_id=%s&first=48", auth_user_id());
        BUSY(code = auth_follow_read(1, q, json, 65536));
        data = code == 200 ? jget(json, "data") : NULL;
        if (data) for (e = jarr_first(data); e && nfol_off < 24; e = jarr_next(e)) {
            char lg[48] = "", nm[48] = ""; int i, islive = 0;
            if ((v = jget(e, "broadcaster_login"))) jstr(v, lg, sizeof(lg));
            if ((v = jget(e, "broadcaster_name"))) jstr(v, nm, sizeof(nm));
            if (!valid_login(lg)) continue;
            for (i = 0; i < fol_live.n; i++) if (!strcmp(fol_live.v[i].slug, lg)) islive = 1;
            if (islive) continue;
            foff_t *o = &fol_off[nfol_off++];
            snprintf(o->slug, sizeof(o->slug), "%s", lg); snprintf(o->name, sizeof(o->name), "%s", nm[0] ? nm : lg); o->avatar[0] = 0;
        }
        /* avatares: una sola consulta users?login=... (Helix, solo lectura) */
        int nq = 0, i, L = 0;
        q[0] = 0;
        for (i = 0; i < fol_live.n && nq < 48; i++, nq++) L += snprintf(q + L, sizeof(q) - L, "%slogin=%s", L ? "&" : "", fol_live.v[i].slug);
        for (i = 0; i < nfol_off && nq < 48; i++, nq++) L += snprintf(q + L, sizeof(q) - L, "%slogin=%s", L ? "&" : "", fol_off[i].slug);
        if (nq && L < (int)sizeof(q) - 1) {
            BUSY(code = auth_follow_read(0, q, json, 65536));
            data = code == 200 ? jget(json, "data") : NULL;
            if (data) for (e = jarr_first(data); e; e = jarr_next(e)) {
                char lg[48] = "", img[700] = "";
                if ((v = jget(e, "login"))) jstr(v, lg, sizeof(lg));
                if ((v = jget(e, "profile_image_url"))) jstr(v, img, sizeof(img));
                for (i = 0; i < fol_live.n; i++) if (!strcmp(fol_live.v[i].slug, lg)) snprintf(fol_live.v[i].avatar, sizeof(fol_live.v[i].avatar), "%s", img);
                for (i = 0; i < nfol_off; i++) if (!strcmp(fol_off[i].slug, lg)) snprintf(fol_off[i].avatar, sizeof(fol_off[i].avatar), "%s", img);
            }
        }
    }
    free(json);
    sui_busy_end();
    LOG("follows: state=%d live=%d off=%d err=%s", fol_state, fol_live.n, nfol_off, fol_err);
}
static int fol_off_y(void) {   /* y (contenido) de la fila de desconectados */
    int rows = (fol_live.n + FCOLS - 1) / FCOLS; if (!rows) rows = 1;
    return 30 + rows * (FCH + 16) + 8;
}
static void fol_ensure_visible(void) {
    int top, bot, viewh = CONTENT_B - TOP_H;
    if (fsel < fol_live.n) { top = (fsel / FCOLS) * (FCH + 16); bot = top + 30 + FCH; if (fsel < FCOLS) top = 0; }
    else { int o = fsel - fol_live.n; top = fol_off_y() + (o / OCOLS) * (OD + 50); bot = top + 30 + OD + 46; }
    if (top < fscroll_t) fscroll_t = top;
    if (bot > fscroll_t + viewh - 8) fscroll_t = bot - viewh + 8;
}
static void draw_follow(void) {
    int i;
    gfx_clear(C_BG);
    if (fol_state) {
        int cx = SCR_W / 2, y = TOP_H + 80;
        gfx_circle(cx, y + 30, 34, 0x2C2C31, 255);
        gfx_icon(IC_HEART, cx, y + 30, 30, C_ACCENT);
        const char *m = fol_state == 1 ? T("Inici\xc3\xa1 sesi\xc3\xb3n para ver tus canales seguidos") :
                        fol_state == 2 ? T("Falta el permiso user:read:follows: volv\xc3\xa9 a iniciar sesi\xc3\xb3n (nuevo c\xc3\xb3" "digo QR).") :
                        (fol_err[0] ? fol_err : T("No se pudo consultar Seguidos."));
        char **ln; int n = ui_wrap(&font_title, m, MW - 80, &ln), k;
        for (k = 0; k < n && k < 3; k++) gfx_text_c(&font_title, cx, y + 84 + k * 28, ln[k], C_TEXT);
        for (k = 0; k < n; k++) free(ln[k]);
        free(ln);
        gfx_text_c(&font_small, cx, y + 92 + n * 28, T("Solo lectura (Helix oficial). La Wii nunca sigue ni deja de seguir por vos."), C_DIM);
        if (fol_state != 3) {
            int bw = 220;
            if (ui_button(cx - bw / 2, y + 124 + n * 28, bw, 34, T("Iniciar sesi\xc3\xb3n"), IC_USER, BS_ACCENT, !in_ptr.valid)) f_act = 2;
        }
    } else {
        int viewh = CONTENT_B - TOP_H, ntot = fol_live.n + nfol_off;
        int content = fol_off_y() + 30 + ((nfol_off + OCOLS - 1) / OCOLS) * (OD + 50);
        int maxs = content > viewh - 8 ? content - viewh + 8 : 0;
        if (fsel >= ntot) fsel = ntot ? ntot - 1 : 0;
        if (fscroll_t > maxs) fscroll_t = maxs;
        if (fscroll_t < 0) fscroll_t = 0;
        fscroll += (fscroll_t - fscroll) / 3;
        if (abs(fscroll_t - fscroll) < 3) fscroll = fscroll_t;
        u32 save = UI.down;
        if (in_ptr.valid && (in_ptr.y < TOP_H || in_ptr.y >= CONTENT_B)) UI.down &= ~WPAD_BUTTON_A;
        gfx_clip(0, TOP_H, SCR_W, viewh);
        int top = TOP_H + 6 - fscroll;
        text_bold(&font_bold, MX, top, T("En vivo ahora"), 0xFFFFFF);
        if (!fol_live.n) gfx_text(&font_body, MX, top + 40, T("Ninguno de tus canales est\xc3\xa1 en vivo ahora."), C_DIM);
        for (i = 0; i < fol_live.n; i++) {
            const kstream_t *s = &fol_live.v[i];
            int x = MX + (i % FCOLS) * (FCW + 16), y = top + 30 + (i / FCOLS) * (FCH + 16);
            if (y + FCH < TOP_H || y > CONTENT_B) continue;
            int foc = i == fsel && !in_ptr.valid, hov = ui_hover(x - 5, y - 5, FCW + 10, FCH + 6);
            char l[200];
            if (foc || hov) sel_tile(x - 6, y - 6, FCW + 12, FCH + 8);
            card_thumb(s, x, y, FCW, FTH);
            live_badge(x + 7, y + 7);
            viewers_pill(x + 7, y + FTH - 25, s->viewers, T(" espectadores"));
            avatar(s, s->avatar, x + 2, y + FTH + 9, 32, 0);
            text_bold(&font_bold, x + 42, y + FTH + 6, s->name, 0xFFFFFF);
            snprintf(l, sizeof(l), "%s%s%s", s->title, s->cat[0] ? "  \xc2\xb7  " : "", s->cat);
            gfx_text_fit(&font_small, x + 42, y + FTH + 26, l, C_DIM, FCW - 46);
            if (ui_click(x - 5, y - 5, FCW + 10, FCH + 6)) { f_act = 1; f_arg = i; }
            if (hov) fsel = i;
        }
        int oy = top + fol_off_y();
        if (nfol_off) text_bold(&font_bold, MX, oy, T("Desconectados"), 0xFFFFFF);
        for (i = 0; i < nfol_off; i++) {
            const foff_t *o = &fol_off[i];
            int x = MX + (i % OCOLS) * OSTEP, y = oy + 30 + (i / OCOLS) * (OD + 50), ax = x + (OSTEP - OD) / 2;
            if (y + OD + 40 < TOP_H || y > CONTENT_B) continue;
            int k = fol_live.n + i, foc = k == fsel && !in_ptr.valid, hov = ui_hover(x + 2, y - 5, OSTEP - 4, OD + 44);
            if (foc || hov) sel_tile(x + 2, y - 6, OSTEP - 4, OD + 46);
            kstream_t tmp; memset(&tmp, 0, sizeof(tmp));
            snprintf(tmp.slug, sizeof(tmp.slug), "%s", o->slug); snprintf(tmp.name, sizeof(tmp.name), "%s", o->name); snprintf(tmp.avatar, sizeof(tmp.avatar), "%s", o->avatar);
            kstream_style(&tmp);
            avatar_gray(&tmp, ax, y, OD);
            int nw = gfx_text_w(&font_small, o->name);
            gfx_text_fit(&font_small, x + 6 + (nw < OSTEP - 12 ? (OSTEP - 12 - nw) / 2 : 0), y + OD + 8, o->name, (foc || hov) ? 0xFFFFFF : C_DIM, OSTEP - 12);
            if (ui_click(x + 2, y - 5, OSTEP - 4, OD + 44)) { f_act = 3; f_arg = i; }
            if (hov) fsel = k;
        }
        gfx_noclip();
        UI.down = save;
        if (maxs > 0) {
            if (ui_hover(MX, CONTENT_B - 18, MW, 18) && fscroll_t < maxs) fscroll_t += 6;
            if (ui_hover(MX, TOP_H, MW, 12) && fscroll_t > 0) fscroll_t -= 6;
        }
    }
    int tb = topbar();
    if (tb) f_act = 100 + tb;
    { static const int g[] = { HG_A, HG_B, HG_DPAD, HG_1, HG_2 };
      const char *l[] = { T("Abrir canal"), T("Volver"), T("Moverse"), T("Buscar"), T("Actualizar") };
      hint_bar(g, l, 5); }
    ui_draw_toast(CONTENT_B - 6);
}
