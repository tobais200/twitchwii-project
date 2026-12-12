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

/* ---- "[emote:ID:NOMBRE]" (formato interno de KickWii) -> "NOMBRE" ----
 * Un token mal formado se consume ENTERO (id de cualquier largo, espacios antes de ':' o ']', ':' de mas, espacios alrededor del
 * nombre, tokens anidados "[emote:25:[emote:1:LUL]]"): nunca queda "[emote:", ni el id, ni un trozo ":NOMBRE]" como texto.
 * Con nombre -> se muestra el nombre; sin nombre -> se descarta. Un tope de profundidad/pasadas acota el trabajo; lo que
 * sobreviva (anidado muy hondo) pierde el prefijo "[emote:" en una pasada final. Nunca crece: la salida es <= la entrada. */
#define TOK "[emote:"
#define TOKL 7
#define UW_BAD 0xFFFF
static int is_digit_c(char c) { return c >= '0' && c <= '9'; }
static int is_sp(char c) { return c == ' ' || c == '\t'; }
static int name_ch(unsigned char c) { return c > 32 && c != 127 && c != '[' && c != ']'; }

/* p apunta justo despues de "[emote:". Devuelve 1 si hay nombre (*nb y *nl lo ubican dentro de p), 0 si no hay nada usable.
 * *used = bytes consumidos despues de "[emote:". */
static int parse_after(const char *p, int depth, const char **nb, int *nl, int *used) {
    int i = 0, nondig = 0, k;
    *nb = p; *nl = 0;
    for (;;) {   /* id: cualquier cantidad de caracteres de id; hasta 24 raros; espacios solo si sigue ':', ']' o un digito */
        char c = p[i];
        if (!c || c == ':' || c == ']' || c == '[') break;
        if (is_sp(c)) {
            k = i; while (is_sp(p[k])) k++;
            if (p[k] == ':' || p[k] == ']' || is_digit_c(p[k])) { i = k; continue; }
            break;
        }
        if ((unsigned char)c < 33) break;
        if (!id_char_ok(c) && ++nondig > 24) break;
        i++;
    }
    if (p[i] != ':') { if (p[i] == ']') i++; *used = i; return 0; }   /* sin nombre: se va el id y el ']' */
    i++;
    k = i; while (is_sp(p[k])) k++;   /* "[emote:12: KEKW]" */
    if (k > i) {
        int m = k; while (name_ch((unsigned char)p[m])) m++;
        if (!strncmp(p + k, TOK, TOKL) || (m > k && p[m] == ']')) i = k;
    }
    if (depth < 4 && !strncmp(p + i, TOK, TOKL)) {   /* anidado: "[emote:25:[emote:1:LUL]]" -> el nombre es el del interior */
        const char *inb; int inl, u, r;
        r = parse_after(p + i + TOKL, depth + 1, &inb, &inl, &u);
        i += TOKL + u;
        k = i; while (is_sp(p[k])) k++;
        if (p[k] == ']') i = k + 1;
        *used = i;
        if (r) { *nb = inb; *nl = inl; }
        return r;
    }
    *nb = p + i;
    while (name_ch((unsigned char)p[i])) i++;
    *nl = (int)((p + i) - *nb);
    k = i; while (is_sp(p[k])) k++;   /* "KEKW  ]" */
    if (p[k] == ']') i = k;
    if (p[i] == ']') i++;
    *used = i;
    return *nl > 0;
}

/* una pasada en el lugar. del[i] (si no es NULL) = bytes sacados antes del byte original i (UW_BAD: i cae dentro de un token).
 * force: solo borra el prefijo "[emote:" (ultimo recurso). Devuelve 1 si cambio algo. */
static int unwrap_pass(char *text, unsigned short *del, int force) {
    char *w = text, *r = text;
    int changed = 0;
    while (*r) {
        if (del) del[r - text] = (unsigned short)(r - w);
        if (!strncmp(r, TOK, TOKL)) {
            const char *nb; int nl, used, adv;
            if (force) { nb = r; nl = 0; used = 0; adv = TOKL; }
            else { parse_after(r + TOKL, 0, &nb, &nl, &used); adv = TOKL + used; }
            if (del) for (int j = 1; j < adv; j++) del[(r - text) + j] = UW_BAD;
            if (nl) memmove(w, nb, nl);
            w += nl; r += adv; changed = 1;
            continue;
        }
        if (*r == '[') {   /* mensaje cortado dentro del propio prefijo "[emot": se saca ese resto */
            size_t rest = strlen(r);
            if (rest >= 3 && rest < TOKL && !strncmp(r, TOK, rest)) {
                if (del) for (size_t j = 1; j < rest; j++) del[(r - text) + j] = UW_BAD;
                r += rest; changed = 1; break;
            }
        }
        *w++ = *r++;
    }
    if (del) del[r - text] = (unsigned short)(r - w);
    *w = 0;
    return changed;
}

/* ajusta los emotes de Twitch a un texto que cambio: los que tocan un trozo sacado dejan de ser imagen (quedan como texto) */
static void remap_spans(tchat_t *m, const unsigned short *del, int oldlen) {
    int k = 0, i;
    for (i = 0; i < m->ne; i++) {
        int bs = m->eat[i], be = bs + m->elen[i];
        if (be > oldlen || del[bs] == UW_BAD || del[be] == UW_BAD || del[bs] != del[be]) continue;
        m->eat[k] = (unsigned short)(bs - del[bs]); m->elen[k] = m->elen[i]; m->eix[k] = m->eix[i]; k++;
    }
    m->ne = (unsigned short)k;
}

static void unwrap_core(char *text, tchat_t *m) {
    unsigned short del[CHAT_TEXT_MAX + 1];
    int it;
    for (it = 0; it < 80 && strchr(text, '['); it++) {   /* tambien saca el resto "[emot" de un mensaje cortado */
        int len = (int)strlen(text), use = m && m->ne && len <= CHAT_TEXT_MAX;
        if (!unwrap_pass(text, use ? del : NULL, it >= 8)) break;   /* 8 pasadas normales; despues solo se saca el prefijo */
        if (use) remap_spans(m, del, len);
        else if (m && m->ne) m->ne = 0;                              /* no deberia pasar (texto mas largo que el tope) */
    }
}

void emote_unwrap(char *text) { unwrap_core(text, NULL); }
void emote_unwrap_msg(tchat_t *m) { if (!m->sys) unwrap_core(m->text, m); }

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
