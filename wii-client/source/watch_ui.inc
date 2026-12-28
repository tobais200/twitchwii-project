/* ---------------------------------------------------------------- interfaz nueva: reproductor (chat a la derecha) */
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
/* v1.8: puntos del canal. Pastilla con el saldo (icono de anillo) y boton "Reclamar cofre" (puntero o A sin puntero). */
static void pts_icon(int cx, int cy, int r, u32 bg) {
    gfx_circle(cx, cy, r, C_ACCENT_HI, 255);
    gfx_circle(cx, cy, r - 2, bg, 255);
    gfx_circle(cx + r / 3, cy - r / 3, r / 3 > 1 ? r / 3 : 1, C_ACCENT_HI, 255);
}
static int pts_pill_w(void) {
    char v[24]; long b = points_balance(); fmt_count(b > 2000000000L ? 2000000000 : (int)(b < 0 ? 0 : b), v, sizeof(v));
    return gfx_text_w(&font_small, v) + 30;
}
/* saldo alineado a la derecha en xr; devuelve el ancho */
static int pts_pill(int xr, int y, int h, u32 bg) {
    char v[24]; long b = points_balance(); fmt_count(b > 2000000000L ? 2000000000 : (int)(b < 0 ? 0 : b), v, sizeof(v));
    int w = gfx_text_w(&font_small, v) + 30, x = xr - w;
    gfx_rrect(x, y, w, h, h / 2, gfx_mix(bg, 0xFFFFFF, 24), 255);
    pts_icon(x + 12, y + h / 2, 6, gfx_mix(bg, 0xFFFFFF, 24));
    gfx_text(&font_small, x + 23, y + (h - font_small.line_h) / 2 + 1, v, 0xFFFFFF);
    return w;
}
static const char *pts_claim_label(void) { return points_claiming() ? T("Reclamando...") : T("Reclamar cofre"); }
static int pts_claim_w(void) { return gfx_text_w(&font_small, pts_claim_label()) + 30 + (in_ptr.valid ? 0 : hint_glyph_w(HG_A) + 6); }
static void pts_claim_btn(int x, int y, int w, int h) {
    int busy = points_claiming(), hov = !busy && ui_hover(x, y, w, h);
    const char *l = pts_claim_label();
    int glyph = !in_ptr.valid && !busy, tw = gfx_text_w(&font_small, l), cw = tw + 18 + (glyph ? hint_glyph_w(HG_A) + 6 : 0);
    int cx = x + (w - cw) / 2; if (cx < x + 6) cx = x + 6;
    gfx_rrect(x, y, w, h, h / 2 > 8 ? 8 : h / 2, busy ? 0x3A3A40 : (hov ? C_ACCENT_HI : C_ACCENT), 255);
    if (glyph) { hint_glyph(cx, y + h / 2, HG_A); cx += hint_glyph_w(HG_A) + 6; }
    pts_icon(cx + 6, y + h / 2, 6, busy ? 0x3A3A40 : (hov ? C_ACCENT_HI : C_ACCENT));
    gfx_text_fit(&font_small, cx + 18, y + (h - font_small.line_h) / 2 + 1, l, 0xFFFFFF, x + w - cx - 22);
    if (ui_click(x, y, w, h) && !busy) points_claim();   /* ocupado: el clic igual se consume (si no, en pantalla completa alternaba la barra) */
}
static int pts_show_claim(void) { return points_visible() && (points_claimable() || points_claiming()); }
static void draw_chat_panel(void) {
    static tchat_t msgs[24] TW_MEM2_BSS("chat_draw");   /* ~54 KB: en MEM2 */
    int n = chat_get(msgs, 24), i, k;
    chat_anim_begin();   /* la lista de emotes animados se arma de nuevo */
    gfx_rect(CHAT_X, 0, CHAT_W, SCR_H, 0x18181B);
    gfx_rect(CHAT_X, 0, 1, SCR_H, 0x000000);
    const char *head = watching_vod ? T("Repetici\xc3\xb3n del chat") : T("Chat del stream");
    text_bold(&font_bold, CHAT_X + 14, 10, head, 0xFFFFFF);
    if (!watching_vod && points_visible() && CHAT_X + 14 + gfx_text_w(&font_bold, head) + 8 < SCR_W - 10 - pts_pill_w())
        pts_pill(SCR_W - 10, 8, 22, 0x18181B);   /* v1.8: saldo de puntos del canal */
    gfx_rect(CHAT_X + 10, 36, CHAT_W - 20, 1, 0x2C2C31);
    int top = watching_vod ? 40 : draw_poll_overlay();   /* encuesta activa: tapa solo la parte de arriba del chat */
    pts_bw = 0;
    if (!watching_vod && pts_show_claim()) {   /* v1.8: cofre */
        pts_bx = CHAT_X + 8; pts_by = top + 2; pts_bw = CHAT_W - 16; pts_bh = 26;
        pts_claim_btn(pts_bx, pts_by, pts_bw, pts_bh); top += 32;
    }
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
    const Font *cf = k_chat_size == 2 ? &font_bold : (k_chat_size == 1 ? &font_body : &font_small);
    int cstep = k_chat_size == 2 ? 19 : (k_chat_size == 1 ? 17 : 15);
    int y = watching_vod ? SCR_H - 12 : SCR_H - 84;   /* VOD: sin Seguir/Suscribirse ni campo para escribir */
    for (i = n - 1; i >= 0 && y > top; i--) {
        char buf[CHAT_TEXT_MAX + 40];
        int nl_name = strlen(msgs[i].name);
        int rich = !msgs[i].sys && msgs[i].ne;   /* emotes como imagenes */
        if (msgs[i].sys) snprintf(buf, sizeof(buf), "%s", msgs[i].text);
        else snprintf(buf, sizeof(buf), "%s: %s", msgs[i].name, msgs[i].text);
        char **ln = NULL; int nl = 0, hgt;
        if (rich) hgt = chat_rich(cf, CHAT_X + 12, 0, CHAT_W - 24, &msgs[i], msgs[i].color, C_TEXT, 0) + 5;
        else { nl = ui_wrap(cf, buf, CHAT_W - 24, &ln); hgt = nl * cstep + 5; }
        if (y - hgt < top) { for (k = 0; k < nl; k++) free(ln[k]); free(ln); break; }
        y -= hgt;
        if (rich) { chat_rich(cf, CHAT_X + 12, y, CHAT_W - 24, &msgs[i], msgs[i].color, C_TEXT, 1); continue; }
        for (k = 0; k < nl; k++) {
            int yy = y + k * cstep;
            if (msgs[i].sys) gfx_text(cf, CHAT_X + 12, yy, ln[k], C_FAINT);
            else if (k == 0 && nl_name && !strncmp(ln[k], msgs[i].name, nl_name)) {
                text_bold(cf, CHAT_X + 12, yy, msgs[i].name, msgs[i].color);
                gfx_text(cf, CHAT_X + 13 + gfx_text_w(cf, msgs[i].name), yy, ln[k] + nl_name, C_TEXT);
            } else gfx_text(cf, CHAT_X + 12, yy, ln[k], C_TEXT);
        }
        for (k = 0; k < nl; k++) free(ln[k]);
        free(ln);
    }
    /* pie: Seguir / Suscribirse (QR en el celu) y el campo para escribir (1) */
    if (watching_vod) return;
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
/* barra de control debajo del video. interfaz nueva: cada control se puede usar con el puntero + A
   (resalta al pasar): pausa, silencio, volumen (clic o arrastrar), volver al vivo, chat, pantalla
   completa y la pastilla de calidad; en VOD/clip la barra de progreso (clic o arrastrar y soltar).
   Los botones de siempre siguen igual (ver la barra de ayuda). */
static int ctrl_act = 0; static double ctrl_val = 0;
enum { CA_PAUSE = 1, CA_MUTE, CA_VOL, CA_LIVE, CA_CHAT, CA_FULL, CA_QUAL, CA_SEEK, CA_VOD };
static int seek_drag = 0; static double drag_frac = 0;
static int ctl_box(int cx, int cy, int bw, int bh, int act) {   /* zona de un icono: resalte y clic */
    int x = cx - bw / 2, y = cy - bh / 2, hov = ui_hover(x, y, bw, bh);
    if (hov) gfx_rrect(x, y, bw, bh, 6, (in_ptr.held & WPAD_BUTTON_A) ? 0x46464E : 0x34343B, 255);
    if (ui_click(x, y, bw, bh)) ctrl_act = act;
    return hov;
}
static void fmt_pos(double t, char *o, int sz) { fmt_dur(t < 0 ? 0 : (int)t, o, sz); }
static char seek_tip[24]; static int seek_tip_x, seek_tip_y, time_x0 = 0, time_x1 = 0;   /* r6: zona del texto de tiempo (la burbuja no lo tapa) */
static void draw_ctrl_bar(int x, int y, int w, int h, int fullscreen) {
    char up[24], q[64];
    seek_tip[0] = 0; time_x0 = time_x1 = 0;
    int cy = y + h / 2, st = tp_state(), paused = tp_paused();
    gfx_rect(x, y, w, h, 0x111114);
    if (watching_vod) {
        /* progreso del VOD/clip: clic o arrastrar y soltar para ir a ese punto */
        double dur = tp_duration() > 0 ? tp_duration() : (pvod.length > 0 ? pvod.length : 0), pos = tp_position();
        int bx = x + 10, bwid = w - 20, hov = dur > 0 && ui_hover_track(x, y - 5, w, 12);   /* v1.8.2: la hora del punto sigue al puntero */
        if (hov && (UI.down & WPAD_BUTTON_A) && !UI.consumed) { seek_drag = 1; UI.consumed = 1; }
        if (seek_drag) {
            if (in_ptr.valid) { drag_frac = (in_ptr.x - bx) / (double)bwid; if (drag_frac < 0) drag_frac = 0; if (drag_frac > 1) drag_frac = 1; }
            if (!(in_ptr.held & WPAD_BUTTON_A)) { seek_drag = 0; ctrl_act = CA_SEEK; ctrl_val = drag_frac * dur; }
        }
        double fr = seek_drag ? drag_frac : (dur > 0 ? pos / dur : 0);
        if (fr < 0) fr = 0; if (fr > 1) fr = 1;
        int th = hov || seek_drag ? 6 : 3, fx = bx + (int)(bwid * fr);
        gfx_rect(x, y, w, 3, 0x2C2C31);
        gfx_rrect(bx, y, bwid, th, th / 2, 0x3A3A40, 255);
        gfx_rrect(bx, y, fx - bx < th ? th : fx - bx, th, th / 2, C_ACCENT, 255);
        if (hov || seek_drag) {
            /* perilla y hora del punto (dentro de la fila de controles: arriba de la barra ya es video) */
            int px = seek_drag ? fx : in_ptr.x;
            double at = seek_drag ? drag_frac * dur : (px - bx) / (double)bwid * dur;
            if (at < 0) at = 0; if (at > dur) at = dur;
            gfx_circle(fx, y + th / 2, 6, 0xFFFFFF, 255);
            if (!seek_drag) gfx_rect(px, y, 2, th + 3, 0xFFFFFF);
            fmt_pos(at, seek_tip, sizeof(seek_tip)); seek_tip_x = px; seek_tip_y = y + th + 2;
        }
    } else {
        gfx_rect(x, y, w, 3, 0x2C2C31);
        gfx_rect(x, y, w / 14, 3, C_LIVE);
    }
    /* pausa / reanudar */
    ctl_box(x + 22, cy + 1, 30, h - 8, CA_PAUSE);
    gfx_icon(paused || (st != TP_PLAYING && st != TP_BUFFERING && st != TP_CONNECTING) ? IC_PLAY : IC_PAUSE, x + 22, cy + 1, 16, 0xFFFFFF);
    /* volumen: icono = silencio; barra = clic o arrastrar */
    ctl_box(x + 52, cy + 1, 26, h - 8, CA_MUTE);
    gfx_icon(tp_volume() ? IC_VOLUP : IC_VOLDN, x + 52, cy + 1, 16, tp_volume() ? 0xFFFFFF : C_FAINT);
    int vb = 54, vx = x + 68, vv = tp_volume() * vb / 255;
    {
        int hov = ui_hover(vx - 4, cy - 10, vb + 8, 20);
        if (hov && (in_ptr.held & WPAD_BUTTON_A)) {
            int nv = (in_ptr.x - vx) * 255 / vb; if (nv < 0) nv = 0; if (nv > 255) nv = 255;
            ctrl_act = CA_VOL; ctrl_val = nv; vv = nv * vb / 255;
            if (UI.down & WPAD_BUTTON_A) UI.consumed = 1;
        }
        gfx_rrect(vx, cy - (hov ? 3 : 2), vb, hov ? 6 : 4, 2, 0x3A3A40, 255);
        gfx_rrect(vx, cy - (hov ? 3 : 2), vv < 4 ? 4 : vv, hov ? 6 : 4, 2, C_ACCENT, 255);
        if (hov) gfx_circle(vx + vv, cy, 6, 0xFFFFFF, 255);
    }
    int tx = vx + vb + 16;
    if (!watching_vod) {
        double dl = tp_live_delay();
        if (dl >= 2 || paused) {
            /* detras del vivo: pastilla "Ir al vivo" (clic o Abajo) */
            char t[48], dd[24]; fmt_pos(dl, dd, sizeof(dd));
            snprintf(t, sizeof(t), "%s  -%s", T("Ir al vivo"), dd);
            int pw = gfx_text_w(&font_small, t) + 30, hov = ui_hover(tx - 4, cy - 11, pw, 22);
            gfx_rrect(tx - 4, cy - 11, pw, 22, 11, hov ? 0x3A3A40 : 0x26262C, 255);
            if (hov) gfx_rframe(tx - 4, cy - 11, pw, 22, 11, 1, C_LIVE, 255);
            gfx_circle(tx + 8, cy, 4, C_FAINT, 255);
            gfx_text(&font_small, tx + 18, cy - font_small.line_h / 2 + 1, t, 0xFFFFFF);
            if (ui_click(tx - 4, cy - 11, pw, 22)) ctrl_act = CA_LIVE;
        } else {
            fmt_uptime(pinfo.start, up, sizeof(up));
            gfx_circle(tx + 4, cy + 1, 4, C_LIVE, 255);
            gfx_text(&font_small, tx + 14, cy - font_small.line_h / 2 + 1, up[0] ? up : T("EN VIVO"), 0xFFFFFF);
        }
    } else {
        char a[24], b[24], t[64];
        double dur = tp_duration() > 0 ? tp_duration() : pvod.length;
        fmt_pos(seek_drag ? drag_frac * dur : tp_position(), a, sizeof(a)); fmt_pos(dur, b, sizeof(b));
        if (dur > 0) snprintf(t, sizeof(t), "%s / %s", a, b); else snprintf(t, sizeof(t), "%s", a);
        gfx_text(&font_small, tx, cy - font_small.line_h / 2 + 1, t, 0xFFFFFF);
        time_x0 = tx; time_x1 = tx + gfx_text_w(&font_small, t);
    }
    /* derecha: calidad (pastilla: elegir), pantalla completa, chat */
    snprintf(q, sizeof(q), "%s", watching_vod ? (watching_clip ? T("Clip") : (k_server[0] ? T("VOD transcodificado") : T("VOD directo"))) : (k_server[0] ? pm_name(k_play_mode) : tp_mode_text()));
    int qw = gfx_text_w(&font_small, q) + 18, qx = x + w - 10 - qw, qh = ui_hover(qx, cy - 11, qw, 22);
    gfx_rrect(qx, cy - 11, qw, 22, 6, qh ? 0x34343B : 0x18181B, 255);
    gfx_rframe(qx, cy - 11, qw, 22, 6, 2, qh ? C_ACCENT_HI : C_ACCENT, 255);
    gfx_text(&font_small, qx + 9, cy - font_small.line_h / 2 + 1, q, 0xFFFFFF);
    if (ui_click(qx, cy - 11, qw, 22)) ctrl_act = CA_QUAL;
    ctl_box(qx - 22, cy + 1, 26, h - 8, CA_FULL);
    fs_icon(qx - 22, cy + 1, 14, fullscreen ? C_ACCENT_HI : 0xFFFFFF);
    if (!watching_clip) {
        ctl_box(qx - 52, cy + 1, 28, h - 8, CA_CHAT);
        gfx_icon(IC_CHAT, qx - 52, cy + 1, 16, fullscreen ? 0xFFFFFF : C_ACCENT_HI);
    }
    if (seek_tip[0]) {   /* hora del punto de la barra (encima de los iconos) */
        int tw = gfx_text_w(&font_small, seek_tip) + 10, tx2 = seek_tip_x - tw / 2;
        if (tx2 < x + 2) tx2 = x + 2; if (tx2 + tw > x + w - 2) tx2 = x + w - 2 - tw;
        if (time_x1 > time_x0 && tx2 < time_x1 + 6 && tx2 + tw > time_x0 - 6) tx2 = time_x1 + 8;   /* r6: no tapar el tiempo/estado */
        gfx_rrect(tx2, seek_tip_y, tw, 18, 4, 0x000000, 240); gfx_rframe(tx2, seek_tip_y, tw, 18, 4, 1, C_ACCENT, 255);
        gfx_text(&font_small, tx2 + 5, seek_tip_y + 1, seek_tip, 0xFFFFFF);
    }
}
static void draw_info_panel(int vh) {
    const kstream_t *c = &pinfo;
    char s[240], v[24];
    int wide = gfx_widescreen();
    gfx_rect(0, vh, CHAT_X, SCR_H - vh, C_BG);
    draw_ctrl_bar(0, vh, CHAT_X, CTRL_H, 0);
    /* interfaz nueva: primero la barra de ayuda (una linea si entra, con textos cortos si hace falta) y despues
       el bloque del canal en el espacio que queda, con aire arriba y abajo: antes el avatar quedaba
       pegado a (o debajo de) la ayuda en 16:9. */
    int hy, hrows = 1;
    {
        /* interfaz nueva: + Arriba pausa y Abajo vuelve al vivo (8 atajos: si no entran, 2 filas de 4) */
        static const int g0[] = { HG_B, HG_LR, HG_UP, HG_DOWN, HG_PLUS, HG_1, HG_MINUS, HG_2 };
        static const int gv[] = { HG_B, HG_LR, HG_UP, HG_1, HG_2, HG_PLUS };
        const int *g = watching_vod ? gv : g0;
        const char *lf[] = { T("Volver"), T("Volumen"), tp_paused() ? T("Reanudar") : T("Pausa"), T("Ir al vivo"), T("Pantalla completa"), T("Escribir"), T("Seguir"), T("Suscribirse") };
        const char *ls[] = { T("Volver"), T("Volumen"), tp_paused() ? T("Reanudar") : T("Pausa"), T("Vivo"), T("Completa"), T("Escribir"), T("Seguir"), T("Suscribirse") };
        if (watching_vod) { lf[3] = ls[3] = T("-10 s"); lf[4] = ls[4] = T("+10 s"); lf[5] = T("Pantalla completa"); ls[5] = T("Completa"); }
        const char *const *l = lf; int gap = 18, need = 0, i, hw = CHAT_X - 24, NH = watching_vod ? 6 : 8;
        for (i = 0; i < NH; i++) need += hint_item_w(g[i], lf[i]) + gap;
        if (need - gap > hw) { gap = 12; need = 0; for (i = 0; i < NH; i++) need += hint_item_w(g[i], lf[i]) + gap; }
        if (need - gap > hw) { l = ls; need = 0; for (i = 0; i < NH; i++) need += hint_item_w(g[i], ls[i]) + gap; }
        if (need - gap > hw) { hrows = 2; l = ls; gap = 12; }
        hy = SCR_H - hrows * 26 - 4;
        gfx_rect(0, hy - 4, CHAT_X, SCR_H - hy + 4, C_BG);
        gfx_rect(12, hy - 5, CHAT_X - 24, 1, 0x232328);
        hint_gap = gap;
        if (hrows == 1) hint_row(12, hy, hw, g, l, NH, 26);
        else { hint_row(12, hy, hw, g, l, NH / 2, 26); hint_row(12, hy + 26, hw, g + NH / 2, l + NH / 2, NH - NH / 2, 26); }   /* 4 + 4 */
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
                if (ui_hover(x, sy, 98, sh)) { gfx_rframe(x - 2, sy - 2, 102, sh + 4, 6, 2, C_ACCENT, 255); gfx_icon(IC_PLAY, x + 49, sy + sh / 2, 14, 0xFFFFFF); }
                if (ui_click(x, sy, 98, sh)) { ctrl_act = CA_VOD; ctrl_val = k; }   /* interfaz nueva: abrir ese video */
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
    if (!watching_vod && !watching_clip && points_visible()) {
        /* v1.8: saldo y cofre a la izquierda del logo, en la fila del nombre (solo si entran sin pisar nada) */
        int row_end = tx + nw + 8;
        if (tp_state() == TP_PLAYING) row_end = tx + nw + 18 + gfx_text_w(&font_small, T("EN VIVO")) + 12 + gfx_text_w(&font_small, s) + 12;
        int xr = SCR_W - MX - 28 - 12 - (gfx_widescreen() ? gfx_text_w(&font_bold, "TwitchWii") + 8 : 0);
        int pw = pts_pill_w(), cw = pts_show_claim() ? pts_claim_w() : 0;
        if (cw && xr - cw - 8 - pw >= row_end) { pts_pill(xr, 8, 22, 0x000000); pts_claim_btn(xr - pw - 8 - cw, 8, cw, 22); }
        else if (cw && xr - cw >= row_end) pts_claim_btn(xr - cw, 8, cw, 22);
        else if (!cw && xr - pw >= row_end) pts_pill(xr, 8, 22, 0x000000);
    }
    draw_ctrl_bar(0, OSD_BOT, SCR_W, 26, 1);
    int hy = OSD_BOT + 26;
    if (!ui_toast_visible()) {
        if (!(watching_clip || watching_vod)) {
            static const int g[] = { HG_B, HG_LR, HG_UP, HG_DOWN, HG_PLUS, HG_1, HG_MINUS, HG_2 };
            const char *l[] = { T("Volver"), T("Volumen"), tp_paused() ? T("Reanudar") : T("Pausa"), T("Vivo"), T("Chat"), T("Escribir"), T("Seguir"), T("Suscribirse") };
            int sw = social_btns(MX, -1000, SCR_W - 2 * MX, 22, 1);   /* solo mide (fuera de pantalla) */
            int avail = SCR_W - 2 * MX - sw - 12, n = 0, used = 0;
            while (n < 8 && used + hint_item_w(g[n], l[n]) <= avail) { used += hint_item_w(g[n], l[n]) + 18; n++; }
            hint_row(MX, hy, avail, g, l, n, 26);
        } else {
            static const int g[] = { HG_B, HG_LR, HG_UP, HG_1, HG_2, HG_A, HG_PLUS };
            const char *l[] = { T("Volver"), T("Volumen"), tp_paused() ? T("Reanudar") : T("Pausa"), T("-10 s"), T("+10 s"), T("Mostrar/ocultar"), T("Chat") };
            int n = 0, used = 0, avail = SCR_W - 2 * MX, nmax = watching_clip ? 6 : 7;
            while (n < nmax && used + hint_item_w(g[n], l[n]) <= avail) { used += hint_item_w(g[n], l[n]) + 18; n++; }
            hint_row(MX, hy, avail, g, l, n, 26);
        }
    }
    if (!(watching_clip || watching_vod)) {
        social_btns(MX, hy + 2, SCR_W - 2 * MX, 22, 1);
    }
    ui_draw_toast(SCR_H);   /* en la barra inferior: el compositor solo muestra esas filas */
}
