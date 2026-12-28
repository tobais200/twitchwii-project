/*
 * recent.c - Historial persistente de canales vistos recientemente (v1.8.6).
 * Guarda hasta RECENT_MAX canales (login\tDisplayName) en recientes.txt usando
 * fs_cfg_dirs (SD -> USB -> NAND en el canal WAD), con escritura segura .tmp/.bak.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "tv.h"

static recent_t items[RECENT_MAX];
static int nitems = 0;
static int loaded = 0;

static void clean_slug(const char *in, char *out, int cap) {
    int n = 0;
    if (!in || cap < 2) { if (cap > 0) out[0] = 0; return; }
    for (; *in && n < cap - 1; in++) {
        unsigned char c = (unsigned char)*in;
        if (isalnum(c) || c == '_') out[n++] = (char)tolower(c);
    }
    out[n] = 0;
}

static void clean_name(const char *in, char *out, int cap) {
    int n = 0;
    if (!in || cap < 2) { if (cap > 0) out[0] = 0; return; }
    for (; *in && n < cap - 1; in++) {
        unsigned char c = (unsigned char)*in;
        if (c == '\t' || c == '\r' || c == '\n') continue;
        out[n++] = (char)c;
    }
    out[n] = 0;
}

static u32 slug_color(const char *s) {
    static const u32 pal[] = { 0x9146FF, 0x00B5AD, 0xE91916, 0xFF7A00, 0x1E69FF, 0x00C853, 0xD81B60, 0x7E57C2 };
    unsigned h = 5381;
    for (; *s; s++) h = h * 33 + (unsigned char)*s;
    return pal[h % (sizeof(pal) / sizeof(pal[0]))];
}

void recent_load(void) {
    char d[3][96], path[192], line[160];
    int i, k, nd;
    if (loaded) return;
    loaded = 1;
    nitems = 0;
    nd = fs_cfg_dirs(TV_APP_NAME, d, 0);
    for (i = 0; i < nd; i++) for (k = 0; k < 2; k++) {
        snprintf(path, sizeof(path), "%srecientes.txt%s", d[i], k ? ".bak" : "");
        FILE *f = fopen(path, "rb");
        if (!f) continue;
        while (fgets(line, sizeof(line), f) && nitems < RECENT_MAX) {
            if (!strchr(line, '\n') && !feof(f)) {
                int c;
                while ((c = fgetc(f)) != EOF && c != '\n') {}
                continue;
            }
            line[strcspn(line, "\r\n")] = 0;
            char *tab = strchr(line, '\t');
            char slug[48], name[48];
            if (tab) { *tab = 0; clean_slug(line, slug, sizeof(slug)); clean_name(tab + 1, name, sizeof(name)); }
            else { clean_slug(line, slug, sizeof(slug)); clean_name(slug, name, sizeof(name)); }
            if (!slug[0]) continue;
            int dup = 0;
            for (int j = 0; j < nitems; j++) if (!strcmp(items[j].slug, slug)) { dup = 1; break; }
            if (dup) continue;
            snprintf(items[nitems].slug, sizeof(items[nitems].slug), "%s", slug);
            snprintf(items[nitems].name, sizeof(items[nitems].name), "%s", name[0] ? name : slug);
            items[nitems].color = slug_color(slug);
            nitems++;
        }
        fclose(f);
        return;
    }
}

static void recent_save(void) {
    char d[3][96], path[192], tmp[200], bak[200];
    if (fs_cfg_dirs(TV_APP_NAME, d, 1) < 1) return;
    snprintf(path, sizeof(path), "%srecientes.txt", d[0]);
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    snprintf(bak, sizeof(bak), "%s.bak", path);
    FILE *f = fopen(tmp, "wb");
    if (!f) return;
    int ok = 1;
    for (int i = 0; i < nitems && ok; i++)
        if (fprintf(f, "%s\t%s\n", items[i].slug, items[i].name) < 0) ok = 0;
    if (fclose(f)) ok = 0;
    if (!ok) { remove(tmp); return; }
    remove(bak);
    int had = rename(path, bak) == 0;
    if (rename(tmp, path) != 0) {
        remove(tmp);
        if (had) rename(bak, path);
    } else {
        remove(bak);
    }
}

void recent_add(const char *slug_in, const char *name_in) {
    char slug[48], name[48];
    if (!loaded) recent_load();
    clean_slug(slug_in, slug, sizeof(slug));
    if (!slug[0]) return;
    clean_name(name_in && name_in[0] ? name_in : slug, name, sizeof(name));
    if (!name[0]) snprintf(name, sizeof(name), "%s", slug);

    int pos = -1;
    for (int i = 0; i < nitems; i++) if (!strcmp(items[i].slug, slug)) { pos = i; break; }
    if (pos == 0 && !strcmp(items[0].name, name)) return;   /* ya esta primero sin cambios */

    if (pos >= 0) {
        for (int i = pos; i > 0; i--) items[i] = items[i - 1];
    } else {
        if (nitems < RECENT_MAX) nitems++;
        for (int i = nitems - 1; i > 0; i--) items[i] = items[i - 1];
    }
    snprintf(items[0].slug, sizeof(items[0].slug), "%s", slug);
    snprintf(items[0].name, sizeof(items[0].name), "%s", name);
    items[0].color = slug_color(slug);
    recent_save();
}

int recent_count(void) {
    if (!loaded) recent_load();
    return nitems;
}

const recent_t *recent_get(int i) {
    if (!loaded) recent_load();
    return (i >= 0 && i < nitems) ? &items[i] : NULL;
}
