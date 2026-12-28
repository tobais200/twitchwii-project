/*
 * updater.c - Comprobador de actualizaciones y actualizador HBC (v1.8.6).
 * Consulta el ultimo release de tobais200/twitchwii-project en GitHub.
 * - Desde el Homebrew Channel (SD/USB): descarga twitchwii.zip a un archivo temporal,
 *   verifica y extrae boot.dol (y meta.xml) con zlib y reemplaza de forma atomica.
 * - Desde el canal WAD (TTVW): solo muestra el aviso de version nueva (nunca toca la NAND).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <gccore.h>
#include <wiiuse/wpad.h>
#include <curl/curl.h>
#include <zlib.h>
#include "tv.h"
#include "wii_home.h"
#include "dlog.h"

#define UPD_API_URL "https://api.github.com/repos/tobais200/twitchwii-project/releases/latest"
#define UPD_MAX_ZIP (16u * 1024u * 1024u)
#define UPD_MIN_DOL (64u * 1024u)

static char upd_latest[24] = "";
static char upd_zip_url[512] = "";
static int  upd_has_new = 0;

static void parse_semver(const char *s, int v[3]) {
    v[0] = v[1] = v[2] = 0;
    if (!s) return;
    if (*s == 'v' || *s == 'V') s++;
    sscanf(s, "%d.%d.%d", &v[0], &v[1], &v[2]);
}

static int semver_newer(const char *remote, const char *local) {
    int a[3], b[3];
    parse_semver(remote, a);
    parse_semver(local, b);
    for (int i = 0; i < 3; i++) {
        if (a[i] != b[i]) return a[i] > b[i];
    }
    return 0;
}

static u16 rd16(const unsigned char *p) { return (u16)(p[0] | ((u16)p[1] << 8)); }
static u32 rd32(const unsigned char *p) { return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24); }
static u32 be32(const unsigned char *p) { return ((u32)p[0] << 24) | ((u32)p[1] << 16) | ((u32)p[2] << 8) | (u32)p[3]; }

const char *updater_latest(void) { return upd_latest; }
int updater_available(void) { return upd_has_new; }

/* Busca "browser_download_url" que termine en "twitchwii.zip" en el JSON del release */
static void find_zip_url(const char *json, char *out, int cap) {
    out[0] = 0;
    if (!json) return;
    const char *p = json;
    while ((p = strstr(p, "\"browser_download_url\"")) != NULL) {
        p += 22;
        while (*p && (*p == ' ' || *p == ':' || *p == '\t')) p++;
        if (*p != '"') continue;
        char u[512];
        if (!jstr(p, u, sizeof(u))) continue;
        size_t n = strlen(u);
        if (n >= 13 && !strcasecmp(u + n - 13, "twitchwii.zip")) {
            snprintf(out, cap, "%s", u);
            return;
        }
    }
}

int updater_check(char *ver_out, int vsz, char *err, int esz) {
    static const char *hdrs[] = { "Accept: application/vnd.github+json", NULL };
    sh_resp_t r;
    if (ver_out && vsz > 0) ver_out[0] = 0;
    if (err && esz > 0) err[0] = 0;
    sh_request("GET", UPD_API_URL, hdrs, NULL, TV_UA, &r);
    if (!sh_ok(&r)) {
        if (err && esz > 0) sh_error_text(&r, err, esz);
        sh_resp_free(&r);
        return -1;
    }
    char tag[32] = "";
    const char *d = r.data ? jws(r.data) : NULL;
    const char *tv = (d && *d == '{') ? jget(d, "tag_name") : NULL;
    if (!tv || *tv != '"' || !jstr(tv, tag, sizeof(tag)) || !tag[0]) {
        if (err && esz > 0) snprintf(err, esz, "%s", T("Respuesta inesperada (no es JSON)."));
        sh_resp_free(&r);
        return -1;
    }
    const char *clean = (tag[0] == 'v' || tag[0] == 'V') ? tag + 1 : tag;
    snprintf(upd_latest, sizeof(upd_latest), "%s", clean);
    find_zip_url(d, upd_zip_url, sizeof(upd_zip_url));
    sh_resp_free(&r);
    upd_has_new = semver_newer(upd_latest, TV_VERSION);
    if (ver_out && vsz > 0) snprintf(ver_out, vsz, "%s", upd_latest);
    dlog("updater: local=%s remote=%s newer=%d zip=%d", TV_VERSION, upd_latest, upd_has_new, upd_zip_url[0] != 0);
    return upd_has_new ? 1 : 0;
}

typedef struct {
    FILE *f;
    u32   written;
    int   overflow;
} dl_ctx_t;

static size_t dl_write_cb(char *ptr, size_t size, size_t nmemb, void *ud) {
    dl_ctx_t *c = (dl_ctx_t *)ud;
    size_t n = size * nmemb;
    if (c->written + n > UPD_MAX_ZIP) { c->overflow = 1; return 0; }
    if (fwrite(ptr, 1, n, c->f) != n) return 0;
    c->written += (u32)n;
    return n;
}

static int dl_prog_cb(void *ud, curl_off_t dlt, curl_off_t dln, curl_off_t ult, curl_off_t uln) {
    (void)ud; (void)dlt; (void)dln; (void)ult; (void)uln;
    ui_busy_tick();
    return (in_poll() & (WPAD_BUTTON_HOME | WPAD_BUTTON_B)) ? 1 : 0;
}

static int download_to_file(const char *url, const char *dst, char *err, int esz) {
    if (!sh_net_ready()) { snprintf(err, esz, "%s", T("La red no est\xc3\xa1 disponible.")); return 0; }
    FILE *f = fopen(dst, "wb");
    if (!f) { snprintf(err, esz, "%s", T("No se pudo escribir en SD/USB.")); return 0; }
    CURL *curl = curl_easy_init();
    if (!curl) { fclose(f); remove(dst); snprintf(err, esz, "%s", T("No se pudo iniciar libcurl.")); return 0; }
    char errbuf[CURL_ERROR_SIZE]; errbuf[0] = 0;
    dl_ctx_t ctx = { f, 0, 0 };
    sh_curl_common(curl, errbuf);
    curl_easy_setopt(curl, CURLOPT_URL, url);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 180L);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, dl_write_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &ctx);
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, dl_prog_cb);
    CURLcode res = curl_easy_perform(curl);
    long code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
    curl_easy_cleanup(curl);
    int cferr = fclose(f);
    if (res != CURLE_OK || code < 200 || code >= 300 || cferr || ctx.overflow || ctx.written < 1024) {
        remove(dst);
        if (res == CURLE_ABORTED_BY_CALLBACK)
            snprintf(err, esz, "%s", home_txt_cancelled());   /* "Cancelado." (B o HOME) */
        else if (res != CURLE_OK)
            snprintf(err, esz, "curl %d: %s", res, curl_easy_strerror(res));
        else if (code < 200 || code >= 300)
            snprintf(err, esz, T("El servidor respondio HTTP %ld"), code);
        else if (cferr)
            snprintf(err, esz, "%s", T("No se pudo escribir en SD/USB."));
        else   /* HTTP 2xx pero archivo demasiado chico o demasiado grande */
            snprintf(err, esz, "%s", T("El archivo descargado estÃ¡ incompleto o daÃ±" "ado."));
        return 0;
    }
    return 1;
}

/* Extrae un archivo puntual de un ZIP usando zlib (streaming, poca RAM) y valida CRC-32 y tamano. */
static int zip_extract_entry(const char *zip_path, const char *want, const char *dst_path, u32 *out_size) {
    FILE *zf = fopen(zip_path, "rb");
    if (!zf) return 0;
    if (fseek(zf, 0, SEEK_END) != 0) { fclose(zf); return 0; }
    long fsz = ftell(zf);
    /* long puede ser de 32 bits (PowerPC): exigir un tamano que entre en un long positivo */
    if (fsz < 22 || (unsigned long)fsz > 0x7fffffffUL) { fclose(zf); return 0; }
    u32 ufsz = (u32)fsz;
    long scan = fsz > 65557 ? 65557 : fsz;
    unsigned char *tail = malloc((size_t)scan);
    if (!tail) { fclose(zf); return 0; }
    fseek(zf, fsz - scan, SEEK_SET);
    if (fread(tail, 1, (size_t)scan, zf) != (size_t)scan) { free(tail); fclose(zf); return 0; }
    long eocd = -1;
    for (long i = scan - 22; i >= 0; i--) {
        if (rd32(tail + i) == 0x06054b50u) { eocd = i; break; }
    }
    if (eocd < 0) { free(tail); fclose(zf); return 0; }
    u16 nent = rd16(tail + eocd + 10);
    u32 cd_size = rd32(tail + eocd + 12);
    u32 cd_off  = rd32(tail + eocd + 16);
    free(tail);
    if (cd_size == 0 || cd_size > 256 * 1024 || cd_off > ufsz || cd_size > ufsz - cd_off) { fclose(zf); return 0; }

    unsigned char *cd = malloc(cd_size);
    if (!cd) { fclose(zf); return 0; }
    fseek(zf, (long)cd_off, SEEK_SET);
    if (fread(cd, 1, cd_size, zf) != cd_size) { free(cd); fclose(zf); return 0; }

    u16 method = 0; u32 crc_exp = 0, csz = 0, usz = 0, loff = 0;
    int found = 0;
    u32 pos = 0;
    for (u16 e = 0; e < nent && pos + 46 <= cd_size; e++) {
        if (rd32(cd + pos) != 0x02014b50u) break;
        u16 fnl = rd16(cd + pos + 28), exl = rd16(cd + pos + 30), cml = rd16(cd + pos + 32);
        if (pos + 46 + fnl + exl + cml > cd_size) break;
        if (fnl == strlen(want) && !memcmp(cd + pos + 46, want, fnl)) {
            method = rd16(cd + pos + 10);
            crc_exp = rd32(cd + pos + 16);
            csz = rd32(cd + pos + 20);
            usz = rd32(cd + pos + 24);
            loff = rd32(cd + pos + 42);
            found = 1;
            break;
        }
        pos += 46 + fnl + exl + cml;
    }
    free(cd);
    if (!found || (method != 0 && method != 8) || usz > UPD_MAX_ZIP || loff > ufsz || 30 > ufsz - loff) { fclose(zf); return 0; }

    unsigned char lhdr[30];
    fseek(zf, (long)loff, SEEK_SET);
    if (fread(lhdr, 1, 30, zf) != 30 || rd32(lhdr) != 0x04034b50u) { fclose(zf); return 0; }
    u32 lhdr_len = 30u + rd16(lhdr + 26) + rd16(lhdr + 28);   /* <= 30 + 65535 + 65535 */
    if (lhdr_len > ufsz - loff) { fclose(zf); return 0; }
    u32 data_off = loff + lhdr_len;
    if (csz > ufsz - data_off) { fclose(zf); return 0; }
    fseek(zf, (long)data_off, SEEK_SET);

    FILE *of = fopen(dst_path, "wb");
    if (!of) { fclose(zf); return 0; }
    unsigned char *inb = malloc(16384), *outb = malloc(16384);
    if (!inb || !outb) { free(inb); free(outb); fclose(of); remove(dst_path); fclose(zf); return 0; }

    uLong crc = crc32(0L, Z_NULL, 0);
    u32 total = 0;
    int ok = 1;
    if (method == 0) {
        u32 rem = csz;
        while (rem > 0 && ok) {
            size_t chunk = rem > 16384 ? 16384 : rem;
            if (fread(inb, 1, chunk, zf) != chunk) { ok = 0; break; }
            if (fwrite(inb, 1, chunk, of) != chunk) { ok = 0; break; }
            crc = crc32(crc, inb, (uInt)chunk);
            total += (u32)chunk; rem -= (u32)chunk;
            ui_busy_tick();
        }
    } else {
        z_stream zs;
        memset(&zs, 0, sizeof(zs));
        if (inflateInit2(&zs, -MAX_WBITS) != Z_OK) ok = 0;
        else {
            u32 rem = csz;
            int zret = Z_OK;
            while (ok && zret != Z_STREAM_END) {
                if (zs.avail_in == 0 && rem > 0) {
                    size_t chunk = rem > 16384 ? 16384 : rem;
                    if (fread(inb, 1, chunk, zf) != chunk) { ok = 0; break; }
                    zs.next_in = inb; zs.avail_in = (uInt)chunk; rem -= (u32)chunk;
                }
                zs.next_out = outb; zs.avail_out = 16384;
                zret = inflate(&zs, Z_NO_FLUSH);
                if (zret != Z_OK && zret != Z_STREAM_END) { ok = 0; break; }
                size_t got = 16384 - zs.avail_out;
                if (got > 0) {
                    if (fwrite(outb, 1, got, of) != got) { ok = 0; break; }
                    crc = crc32(crc, outb, (uInt)got);
                    total += (u32)got;
                    if (total > usz) { ok = 0; break; }
                }
                ui_busy_tick();
            }
            inflateEnd(&zs);
        }
    }
    free(inb); free(outb);
    if (fclose(of)) ok = 0;
    fclose(zf);
    if (!ok || total != usz || (u32)crc != crc_exp) { remove(dst_path); return 0; }
    if (out_size) *out_size = total;
    return 1;
}

static int valid_dol_file(const char *path, u32 sz) {
    if (sz < UPD_MIN_DOL) return 0;
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    unsigned char hdr[256];
    int ok = fread(hdr, 1, 256, f) == 256;
    fclose(f);
    if (!ok) return 0;
    u32 off0 = be32(hdr + 0);
    u32 entry = be32(hdr + 0xE0);
    return off0 >= 0x100 && off0 < sz && entry >= 0x80000000u && entry < 0x81800000u;
}

static int atomic_replace(const char *tmp, const char *dst) {
    char bak[220];
    snprintf(bak, sizeof(bak), "%s.bak", dst);
    remove(bak);
    int had = rename(dst, bak) == 0;
    if (rename(tmp, dst) != 0) {
        remove(tmp);
        if (had) rename(bak, dst);
        return 0;
    }
    remove(bak);
    return 1;
}

int updater_install_hbc(char *err, int esz) {
    if (home_menu_enabled()) {
        snprintf(err, esz, "%s", T("La actualizaci\xc3\xb3n autom\xc3\xa1tica solo funciona desde el Homebrew Channel."));
        return 0;
    }
    if (!upd_zip_url[0]) {
        snprintf(err, esz, "%s", T("No se encontr\xc3\xb3 el archivo de actualizaci\xc3\xb3n en GitHub."));
        return 0;
    }
    char d[2][96];
    if (fs_data_dirs(TV_APP_NAME, d, 1) < 1) {
        snprintf(err, esz, "%s", T("No se pudo escribir en SD/USB."));
        return 0;
    }
    char ztmp[200], dtmp[200], ddst[200], mtmp[200], mdst[200];
    snprintf(ztmp, sizeof(ztmp), "%supdate.zip.tmp", d[0]);
    snprintf(dtmp, sizeof(dtmp), "%sboot.dol.tmp", d[0]);
    snprintf(ddst, sizeof(ddst), "%sboot.dol", d[0]);
    snprintf(mtmp, sizeof(mtmp), "%smeta.xml.tmp", d[0]);
    snprintf(mdst, sizeof(mdst), "%smeta.xml", d[0]);

    if (!download_to_file(upd_zip_url, ztmp, err, esz)) return 0;

    u32 dsz = 0;
    if (!zip_extract_entry(ztmp, "apps/TwitchWii/boot.dol", dtmp, &dsz) || !valid_dol_file(dtmp, dsz)) {
        remove(ztmp); remove(dtmp);
        snprintf(err, esz, "%s", T("El archivo descargado est\xc3\xa1 incompleto o da\xc3\xb1" "ado."));
        return 0;
    }
    int have_meta = zip_extract_entry(ztmp, "apps/TwitchWii/meta.xml", mtmp, NULL);
    remove(ztmp);

    if (!atomic_replace(dtmp, ddst)) {
        if (have_meta) remove(mtmp);
        snprintf(err, esz, "%s", T("No se pudo reemplazar boot.dol en SD/USB."));
        return 0;
    }
    if (have_meta) atomic_replace(mtmp, mdst);
    dlog("updater: instalado boot.dol (%u bytes) en %s", dsz, ddst);
    return 1;
}
