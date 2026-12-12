/* emote_text.c - ver emote_text.h */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "emote_text.h"

static int id_char_ok(char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_'; }
static int u8_len(unsigned char c) { return c < 0x80 ? 1 : (c & 0xE0) == 0xC0 ? 2 : (c & 0xF0) == 0xE0 ? 3 : (c & 0xF8) == 0xF0 ? 4 : 1; }

void emote_copy_text(char *dst, size_t cap, const char *src) {
    size_t n = strlen(src);
    if (n >= cap) { n = cap - 1; while (n > 0 && ((unsigned char)src[n] & 0xC0) == 0x80) n--; }   /* no cortar a mitad de caracter */
    memcpy(dst, src, n); dst[n] = 0;
}

int emote_span_add(tchat_t *m, int bs, int be, const char *id) {
    int tl = (int)strlen(m->text), i, ix = -1;
    if (m->sys || !id || !id[0] || strlen(id) >= EMO_ID_LEN) return 0;
    for (const char *q = id; *q; q++) if (!id_char_ok(*q)) return 0;
    if (bs < 0 || be <= bs || be > tl || be - bs >= 64) return 0;
    for (int q = bs; q < be; q++) if (m->text[q] == ' ') return 0;
    if (m->ne >= CHAT_EMO_MAX) return 0;
    int at = m->ne;
    while (at > 0 && m->eat[at - 1] > bs) at--;
    if (at > 0 && m->eat[at - 1] + m->elen[at - 1] > bs) return 0;          /* solapa con el anterior */
    if (at < m->ne && be > m->eat[at]) return 0;                              /* solapa con el siguiente */
    for (i = 0; i < CHAT_EID_MAX && m->eid[i][0]; i++) if (!strcmp(m->eid[i], id)) { ix = i; break; }
    if (ix < 0) { if (i >= CHAT_EID_MAX) return 0; ix = i; snprintf(m->eid[ix], sizeof m->eid[ix], "%s", id); }
    for (i = m->ne; i > at; i--) { m->eat[i] = m->eat[i - 1]; m->elen[i] = m->elen[i - 1]; m->eix[i] = m->eix[i - 1]; }
    m->eat[at] = (unsigned short)bs; m->elen[at] = (unsigned short)(be - bs); m->eix[at] = (unsigned char)ix; m->ne++;
    return 1;
}

void emote_tag_trim(char *tag, size_t cap) {
    size_t n = strlen(tag);
    if (!cap || n + 1 < cap) return;   /* cupo de sobra: no se corto */
    while (n > 0 && tag[n - 1] != ',' && tag[n - 1] != '/') n--;
    tag[n ? n - 1 : 0] = 0;            /* tambien saca el separador */
}

int emote_tag_parse(tchat_t *m, const char *tag) {
    m->ne = 0; memset(m->eid, 0, sizeof m->eid);
    if (!tag || !tag[0] || m->sys) return 0;
    int tl = (int)strlen(m->text), nc = 0, b = 0;
    unsigned short cpos[CHAT_TEXT_MAX + 1];
    while (b < tl && nc < CHAT_TEXT_MAX) { cpos[nc++] = (unsigned short)b; b += u8_len((unsigned char)m->text[b]); }
    cpos[nc] = (unsigned short)tl;
    const char *p = tag;
    while (*p) {
        char id[EMO_ID_LEN]; int k = 0, idok = 1;
        while (*p && *p != ':' && *p != '/') { if (k < EMO_ID_LEN - 1) id[k++] = *p; else idok = 0; p++; }
        id[k] = 0;
        if (*p != ':') { if (*p == '/') p++; continue; }   /* sin rangos: se ignora */
        p++;
        while (*p && *p != '/') {
            char *e1; long s0 = strtol(p, &e1, 10), e0 = -1; int good = e1 != p;
            p = e1;
            if (good && *p == '-') { p++; e0 = strtol(p, &e1, 10); good = e1 != p; p = e1; } else good = 0;
            if (good && *p != ',' && *p != '/' && *p) good = 0;                     /* rango mal terminado */
            if (good && idok && s0 >= 0 && e0 >= s0 && e0 < nc) emote_span_add(m, cpos[s0], cpos[e0 + 1], id);
            while (*p && *p != ',' && *p != '/') p++;
            if (*p == ',') p++;
        }
        if (*p == '/') p++;
    }
    return m->ne;
}

void emote_unwrap(char *text) {
    char *w = text, *r = text;
    while (*r) {
        if (!strncmp(r, "[emote:", 7)) {
            const char *a = r + 7, *c = a;
            while (*c && *c != ':' && *c != ']' && *c != ' ' && id_char_ok(*c)) c++;
            if (c > a && *c == ':') {
                const char *n = c + 1, *e = n;
                while (*e && *e != ']' && *e != ' ' && *e != '[') e++;
                if (*e == ']' && e > n) { memmove(w, n, e - n); w += e - n; r = (char *)e + 1; continue; }
            }
        }
        *w++ = *r++;
    }
    *w = 0;
}

int emote_split(const tchat_t *m, emo_seg_t *out, int max) {
    int pos = 0, e = 0, n = 0, len = (int)strlen(m->text);
    while (pos < len) {
        emo_seg_t s;
        while (e < m->ne && m->eat[e] < pos) e++;
        if (e < m->ne && m->eat[e] == pos && m->elen[e] > 0 && pos + m->elen[e] <= len) {
            s = (emo_seg_t){ (unsigned short)pos, m->elen[e], ESEG_EMOTE, (unsigned char)e };
            pos += m->elen[e]; e++;
        } else if (m->text[pos] == ' ') {
            s = (emo_seg_t){ (unsigned short)pos, 1, ESEG_SPACE, 0 }; pos++;
        } else {
            int stop = (e < m->ne && m->eat[e] > pos) ? m->eat[e] : len, k = pos;
            while (k < stop && m->text[k] != ' ') k++;
            if (k == pos) k = pos + 1;
            s = (emo_seg_t){ (unsigned short)pos, (unsigned short)(k - pos), ESEG_WORD, 0 }; pos = k;
        }
        if (n >= max) {   /* no deberia pasar (max >= CHAT_TEXT_MAX); si pasa, lo que queda va como un solo trozo de texto */
            out[n - 1].len = (unsigned short)(len - out[n - 1].off); out[n - 1].kind = ESEG_WORD;
            return n;
        }
        out[n++] = s;
    }
    return n;
}

int emote_find_words(const char *text, emote_find_fn find, void *ctx, emo_found_t *out, int max) {
    int len = (int)strlen(text), i = 0, ci = 0, n = 0;
    while (i < len && n < max) {
        while (i < len && text[i] == ' ') { i++; ci++; }
        int j = i, cs = ci;
        while (j < len && text[j] != ' ') { j += u8_len((unsigned char)text[j]); ci++; }
        if (j > len) j = len;
        if (j > i && j - i < 64) { const char *id = find(text + i, j - i, ctx); if (id && id[0]) out[n++] = (emo_found_t){ i, j, cs, ci - 1, id }; }
        i = j;
    }
    return n;
}

int emote_tag_build(const char *text, char *tag, int cap, emote_find_fn find, void *ctx) {
    emo_found_t f[CHAT_EMO_MAX]; char done[CHAT_EMO_MAX] = { 0 };
    int n = emote_find_words(text, find, ctx, f, CHAT_EMO_MAX), q = 0, got = 0;
    if (cap <= 0) return 0;
    tag[0] = 0;
    for (int i = 0; i < n; i++) {
        if (done[i]) continue;
        int base = q, w = snprintf(tag + q, cap - q, "%s%s:", q ? "/" : "", f[i].id), cnt = 0;
        if (w < 0 || w >= cap - q) { tag[base] = 0; break; }
        q += w;
        for (int j = i; j < n; j++) {
            if (done[j] || strcmp(f[j].id, f[i].id)) continue;
            w = snprintf(tag + q, cap - q, "%s%d-%d", cnt ? "," : "", f[j].cs, f[j].ce);
            if (w < 0 || w >= cap - q) { tag[q] = 0; break; }   /* el rango no entra: no se escribe a medias */
            q += w; cnt++; done[j] = 1; got++;
        }
        if (!cnt) { tag[base] = 0; q = base; break; }
    }
    return got;
}

void emote_preview_fill(tchat_t *m, const char *text, emote_find_fn find, void *ctx) {
    emo_found_t f[CHAT_EMO_MAX];
    memset(m, 0, sizeof *m);
    emote_copy_text(m->text, sizeof m->text, text);
    int n = emote_find_words(m->text, find, ctx, f, CHAT_EMO_MAX);
    for (int i = 0; i < n; i++) emote_span_add(m, f[i].bs, f[i].be, f[i].id);
}

int emote_kb_insert(char *buf, int max, int *len, const char *name) {
    int nl = (int)strlen(name), sp = (*len && buf[*len - 1] != ' ') ? 1 : 0;
    if (!nl || *len + sp + nl + 1 > max) return 0;   /* nombre + espacio final: o entra completo o no entra */
    if (sp) buf[(*len)++] = ' ';
    memcpy(buf + *len, name, nl); *len += nl;
    buf[(*len)++] = ' '; buf[*len] = 0;
    return 1;
}
