/* ---------------------------------------------------------------- Smart TV: reproductor (chat a la derecha) */
#define CTRL_H 34
/* Seguir / Suscribirse lado a lado, anchos segun el texto (sin icono si no entra). Devuelve el ancho usado. */
static int social_btns(int x, int y, int w, int h, int right_align) {
    const char *l1 = social_label(pinfo.slug), *l2 = T("Suscribirse");
    int isz = h * 9 / 20, t1 = gfx_text_w(&font_bold, l1), t2 = gfx_text_w(&font_bold, l2);
    int w1 = t1 + isz + 8 + 20, w2 = t2 + 20, icon = IC_HEART;
    if (w1 + w2 + 6 > w) { w1 = t1 + 16; w2 = t2 + 16; icon = 0; }
    if (w1 + w2 + 6 > w) { l1 = T("Seguir"); t1 = gfx_text_w(&font_bold, l1); w1 = t1 + 10; w2 = t2 + 10; }   /* 4:3: columna angosta */
    if (!right_align && w1 + w2 + 6 < w) { int extra = w - (w1 + w2 + 6); w1 += extra / 2; w2 += extra - extra / 2; }
    if (y < -500) return w1 + w2 + 6;   /* solo medir */
    if (right_align) x = x + w - (w1 + w2 + 6);
    if (ui_button(x, y, w1, h, l1, icon, BS_ACCENT, 0)) watch_social_pressed = 1;
    if (ui_button(x + w1 + 6, y, w2, h, l2, 0, BS_NORMAL, 0)) watch_social_pressed = 2;
    return w1 + w2 + 6;
}
static void draw_chat_panel(void) {
    static tchat_t msgs[24];
    int n = chat_get(msgs, 24), i, k;
    chat_anim_begin();   /* la lista de emotes animados se arma de nuevo */
    gfx_rect(CHAT_X, 0, CHAT_W, SCR_H, 0x18181B);
    gfx_rect(CHAT_X, 0, 1, SCR_H, 0x000000);
    text_bold(&font_bold, CHAT_X + 14, 10, T("Chat del stream"), 0xFFFFFF);
    gfx_rect(CHAT_X + 10, 36, CHAT_W - 20, 1, 0x2C2C31);
    int top = draw_poll_overlay();   /* encuesta activa: tapa solo la parte de arriba del chat */
    { int real = 0; for (i = 0; i < n; i++) if (!msgs[i].sys) real++;
      if (!real || !chat_connected()) {
        const char *st = chat_status()[0] ? chat_status() : T("Esperando mensajes...");
        char **ln; int nn = ui_wrap(&font_small, st, CHAT_W - 24, &ln);
        int sh = 6 + (nn > 0 ? nn : 1) * 16, i2;
        gfx_rrect(CHAT_X + 8, top, CHAT_W - 16, sh, 6, 0x26262C, 240);
        gfx_rect(CHAT_X + 8, top + 3, 3, sh - 6, C_WARN);
        for (i2 = 0; i2 < nn; i2++) { gfx_text(&font_small, CHAT_X + 16, top + 3 + i2 * 16, ln[i2], C_TEXT); free(ln[i2]); }
        free(ln);
        top += sh + 2;
      }
    }
    int y = SCR_H - 84;
    for (i = n - 1; i >= 0 && y > top; i--) {
        char buf[260];
        int nl_name = strlen(msgs[i].name);
        int rich = !msgs[i].sys && msgs[i].ne;   /* emotes como imagenes */
        if (msgs[i].sys) snprintf(buf, sizeof(buf), "%s", msgs[i].text);
        else snprintf(buf, sizeof(buf), "%s: %s", msgs[i].name, msgs[i].text);
        char **ln = NULL; int nl = 0, hgt;
        if (rich) hgt = chat_rich(&font_small, CHAT_X + 12, 0, CHAT_W - 24, &msgs[i], msgs[i].color, C_TEXT, 0) + 5;
        else { nl = ui_wrap(&font_small, buf, CHAT_W - 24, &ln); hgt = nl * 15 + 5; }
        if (y - hgt < top) { for (k = 0; k < nl; k++) free(ln[k]); free(ln); break; }
        y -= hgt;
        if (rich) { chat_rich(&font_small, CHAT_X + 12, y, CHAT_W - 24, &msgs[i], msgs[i].color, C_TEXT, 1); continue; }
        for (k = 0; k < nl; k++) {
            int yy = y + k * 15;
            if (msgs[i].sys) gfx_text(&font_small, CHAT_X + 12, yy, ln[k], C_FAINT);
            else if (k == 0 && nl_name && !strncmp(ln[k], msgs[i].name, nl_name)) {
                text_bold(&font_small, CHAT_X + 12, yy, msgs[i].name, msgs[i].color);
                gfx_text(&font_small, CHAT_X + 13 + gfx_text_w(&font_small, msgs[i].name), yy, ln[k] + nl_name, C_TEXT);
            } else gfx_text(&font_small, CHAT_X + 12, yy, ln[k], C_TEXT);
        }
        for (k = 0; k < nl; k++) free(ln[k]);
        free(ln);
    }
    /* pie: Seguir / Suscribirse (QR en el celu) y el campo para escribir (1) */
    social_btns(CHAT_X + 10, SCR_H - 76, CHAT_W - 20, 28, 0);
    {
        int fx = CHAT_X + 10, fy = SCR_H - 42, fw = CHAT_W - 20, fh = 32, hov = ui_hover(fx, fy, fw, fh);
        gfx_rrect(fx, fy, fw, fh, 8, hov ? 0x303037 : 0x26262C, 255);
        gfx_rframe(fx, fy, fw, fh, 8, 1, hov ? C_ACCENT : 0x3A3A40, 255);
        gfx_icon(IC_CHAT, fx + 16, fy + fh / 2, 14, C_DIM);
        gfx_text_fit(&font_small, fx + 30, fy + (fh - font_small.line_h) / 2, auth_ready() ? T("Escribir un mensaje...") : T("Solo lectura \xc2\xb7 Escribir (inicia sesi\xc3\xb3n)"), C_DIM, fw - 40);
        if (ui_click(fx, fy, fw, fh)) chat_write_pressed = 1;
    }
}
/* barra de control debajo del video (solo indica: los botones son los de siempre) */
static void draw_ctrl_bar(int x, int y, int w, int h, int fullscreen) {
    char up[24], q[64];
    int cy = y + h / 2, playing_now = tp_state() == TP_PLAYING;
    gfx_rect(x, y, w, h, 0x111114);
    gfx_rect(x, y, w, 3, 0x2C2C31);
    if (!watching_vod) gfx_rect(x, y, w / 14, 3, C_LIVE);
    gfx_icon(playing_now ? IC_PAUSE : IC_PLAY, x + 22, cy + 1, 16, 0xFFFFFF);
    gfx_icon(IC_VOLUP, x + 54, cy + 1, 16, 0xFFFFFF);
    int vb = 54, vv = tp_volume() * vb / 255;
    gfx_rrect(x + 68, cy - 2, vb, 4, 2, 0x3A3A40, 255);
    gfx_rrect(x + 68, cy - 2, vv < 4 ? 4 : vv, 4, 2, C_ACCENT, 255);
    int tx = x + 68 + vb + 16;
    if (!watching_vod) {
        fmt_uptime(pinfo.start, up, sizeof(up));
        gfx_circle(tx + 4, cy + 1, 4, C_LIVE, 255);
        gfx_text(&font_small, tx + 14, cy - font_small.line_h / 2 + 1, up[0] ? up : T("EN VIVO"), 0xFFFFFF);
    } else gfx_text(&font_small, tx, cy - font_small.line_h / 2 + 1, watching_clip ? T("Clip") : T("VOD"), 0xFFFFFF);
    /* derecha: calidad / modo (pastilla), pantalla completa (+), chat (+) */
    snprintf(q, sizeof(q), "%s", watching_vod ? (watching_clip ? T("Clip") : (k_server[0] ? T("VOD transcodificado") : T("VOD directo"))) : (k_server[0] ? pm_name(k_play_mode) : tp_mode_text()));
    int qw = gfx_text_w(&font_small, q) + 18, qx = x + w - 10 - qw;
    gfx_rrect(qx, cy - 11, qw, 22, 6, 0x18181B, 255);
    gfx_rframe(qx, cy - 11, qw, 22, 6, 2, C_ACCENT, 255);
    gfx_text(&font_small, qx + 9, cy - font_small.line_h / 2 + 1, q, 0xFFFFFF);
    fs_icon(qx - 22, cy + 1, 14, fullscreen ? C_ACCENT_HI : 0xFFFFFF);
    if (!watching_vod) gfx_icon(IC_CHAT, qx - 52, cy + 1, 16, fullscreen ? 0xFFFFFF : C_ACCENT_HI);
}
static void draw_info_panel(int vh) {
    const kstream_t *c = &pinfo;
    char s[240], v[24];
    int wide = gfx_widescreen();
    gfx_rect(0, vh, CHAT_X, SCR_H - vh, C_BG);
    draw_ctrl_bar(0, vh, CHAT_X, CTRL_H, 0);
    /* smart tv: primero la barra de ayuda (una linea si entra, con textos cortos si hace falta) y despues
       el bloque del canal en el espacio que queda, con aire arriba y abajo: antes el avatar quedaba
       pegado a (o debajo de) la ayuda en 16:9. */
    int hy, hrows = 1;
    {
        static const int g[] = { HG_B, HG_LR, HG_PLUS, HG_1, HG_MINUS, HG_2 };
        const char *lf[] = { T("Volver"), T("Volumen"), T("Pantalla completa"), T("Escribir"), T("Seguir"), T("Suscribirse") };
        const char *ls[] = { T("Volver"), T("Volumen"), T("Completa"), T("Escribir"), T("Seguir"), T("Suscribirse") };
        const char *const *l = lf; int gap = 18, need = 0, i, hw = CHAT_X - 24;
        for (i = 0; i < 6; i++) need += hint_item_w(g[i], lf[i]) + gap;
        if (need - gap > hw) { gap = 12; need = 0; for (i = 0; i < 6; i++) need += hint_item_w(g[i], lf[i]) + gap; }
        if (need - gap > hw) { l = ls; need = 0; for (i = 0; i < 6; i++) need += hint_item_w(g[i], ls[i]) + gap; }
        if (need - gap > hw) { hrows = 2; l = lf; gap = 18; }
        hy = SCR_H - hrows * 26 - 4;
        gfx_rect(0, hy - 4, CHAT_X, SCR_H - hy + 4, C_BG);
        gfx_rect(12, hy - 5, CHAT_X - 24, 1, 0x232328);
        hint_gap = gap;
        if (hrows == 1) hint_row(12, hy, hw, g, l, 6, 26);
        else { hint_row(12, hy, hw, g, l, 3, 26); hint_row(12, hy + 26, hw, g + 3, l + 3, 3, 26); }   /* 3 + 3 */
        hint_gap = 18;
    }
    int top = vh + CTRL_H, room = hy - 6 - top;       /* alto libre entre la barra de control y la ayuda */
    int full = room >= 52 + 12;                       /* avatar 40 + 3 lineas, con ~6 px de aire arriba y abajo */
    int ad = full ? 40 : 32, bh = full ? 52 : 38;
    int y = top + (wide ? (room - bh) / 2 : 8);       /* 16:9: centrado en el hueco; 4:3: arriba (abajo van los videos) */
    if (y < top + 4) y = top + 4;
    gfx_clip(0, top, CHAT_X, hy - 6 - top);
    avatar(c, c->avatar, 14, y + (bh - ad) / 2 - (full ? 4 : 0), ad, tp_state() == TP_PLAYING && !watching_vod);
    int tx = 14 + ad + 10;
    text_bold(&font_bold, tx, y, c->name, 0xFFFFFF);
    int nx = tx + gfx_text_w(&font_bold, c->name) + 1;
    if (c->verified) { partner_check(nx + 10, y + 9, 6); nx += 20; }
    if (!watching_vod) {
        int bw = live_badge(nx + 10, y);
        fmt_count(c->viewers, v, sizeof(v));
        snprintf(s, sizeof(s), T("%s espectadores"), v);
        gfx_text(&font_small, nx + 18 + bw, y + 1, s, C_TEXT);
    }
    gfx_text_fit(&font_small, tx, y + 19, c->title[0] ? c->title : T("(sin t\xc3\xadtulo)"), C_TEXT, CHAT_X - tx - 12);
    if (full) {
        char st[200], l[260];
        watch_status(st, sizeof(st));
        const char *cat = watching_vod ? pvod.cat : c->cat;
        int cw = cat[0] ? gfx_text_w(&font_small, cat) : 0; if (cw > 170) cw = 170;
        if (cat[0]) gfx_text_fit(&font_small, tx, y + 35, cat, C_LINK, 170);
        snprintf(l, sizeof(l), "%s%s", cat[0] ? "\xc2\xb7  " : "", st);
        gfx_text_fit(&font_small, tx + cw + (cat[0] ? 8 : 0), y + 35, l, C_FAINT, CHAT_X - tx - 12 - cw - 8);
    }
    gfx_noclip();
    (void)hrows;
    /* 4:3: sobra lugar debajo del video -> videos recientes del canal (como en la v1.3) */
    if (!wide && nvods && !watching_vod) {
        int k, sy = y + bh + 10, sh = hy - 32 - sy;
        if (sh > 64) sh = 64;
        if (sh >= 30) {
            gfx_text(&font_small, 14, sy - 2, T("Videos recientes"), C_DIM);
            sy += 16;
            for (k = 0; k < nvods && k < 4; k++) {
                int x = 14 + k * 106; const kimg_t *im = thumb_get(vods[k].thumb);
                if (x + 98 > CHAT_X - 8) break;
                if (im) gfx_blit_scaled_round(im->px, im->w, im->h, x, sy, 98, sh, 4);
                else gfx_rrect(x, sy, 98, sh, 4, C_PANEL, 255);
            }
        }
    }
    ui_draw_toast(SCR_H);
}
/* pantalla completa: OSD arriba (canal) y abajo (barra de control + ayuda) */
static void draw_osd(void) {
    const kstream_t *c = &pinfo;
    char v[24], s[64];
    gfx_vgrad(0, 0, SCR_W, OSD_TOP, 0x000000, gfx_mix(0x000000, C_BG, 160));
    gfx_rect(0, OSD_BOT, SCR_W, SCR_H - OSD_BOT, 0x111114);
    avatar(c, c->avatar, MX, 11, 38, tp_state() == TP_PLAYING && !watching_vod);
    int tx = MX + 50;
    text_bold(&font_bold, tx, 9, c->name, 0xFFFFFF);
    int nw = gfx_text_w(&font_bold, c->name) + 1;
    if (tp_state() == TP_PLAYING && !watching_vod) {
        int bw = live_badge(tx + nw + 10, 10);
        fmt_count(c->viewers, v, sizeof(v)); snprintf(s, sizeof(s), T("%s espectadores"), v);
        gfx_text(&font_small, tx + nw + 18 + bw, 11, s, C_TEXT);
    }
    gfx_text_fit(&font_small, tx, 31, c->title, C_DIM, SCR_W - tx - 170);
    ui_logo(SCR_W - MX - 28, 14, 28);
    if (gfx_widescreen()) text_bold(&font_bold, SCR_W - MX - 28 - 8 - gfx_text_w(&font_bold, "TwitchWii"), 18, "TwitchWii", C_ACCENT_HI);
    draw_ctrl_bar(0, OSD_BOT, SCR_W, 26, 1);
    int hy = OSD_BOT + 26;
    if (!ui_toast_visible()) {
        if (!(watching_clip || watching_vod)) {
            static const int g[] = { HG_B, HG_LR, HG_PLUS, HG_1, HG_MINUS, HG_2 };
            const char *l[] = { T("Volver"), T("Volumen"), T("Chat"), T("Escribir"), T("Seguir"), T("Suscribirse") };
            int sw = social_btns(MX, -1000, SCR_W - 2 * MX, 22, 1);   /* solo mide (fuera de pantalla) */
            int avail = SCR_W - 2 * MX - sw - 12, n = 0, used = 0;
            while (n < 6 && used + hint_item_w(g[n], l[n]) <= avail) { used += hint_item_w(g[n], l[n]) + 18; n++; }
            hint_row(MX, hy, avail, g, l, n, 26);
        } else {
            static const int g[] = { HG_B, HG_LR, HG_A };
            const char *l[] = { T("Volver"), T("Volumen"), T("Mostrar/ocultar") };
            hint_row(MX, hy, SCR_W - 2 * MX, g, l, 3, 26);
        }
    }
    if (!(watching_clip || watching_vod)) {
        social_btns(MX, hy + 2, SCR_W - 2 * MX, 22, 1);
    }
    ui_draw_toast(SCR_H);   /* en la barra inferior: el compositor solo muestra esas filas */
}
