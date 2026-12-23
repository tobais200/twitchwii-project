/*
 * nandfs.c - "nand:/" para guardar la configuracion en la memoria interna de la Wii (solo el canal WAD).
 *
 * Pensado para la Wii mini (sin SD; el unico USB lo ocupa el adaptador de red). Se activa solo si la app
 * corre como SU propio canal (ES_GetTitleID == TV_TITLE_ID): desde el Homebrew Channel el titulo es otro,
 * asi que la version zip sigue igual (SD y despues USB). Lee y escribe UNICAMENTE en la carpeta de datos
 * del propio titulo (/title/00010001/<id>/data, la que da ES_GetDataDir); no hay subcarpetas ni otra ruta.
 *
 * Los archivos son chicos (configuracion, favoritos, sesion): se leen enteros al abrir y se escriben enteros
 * al cerrar (borrar + crear + escribir + releer y comparar). El guardado seguro tmp -> rename lo hace el que
 * llama (http.c / auth.c / social.c), igual que en la SD; aca rename = copia verificada + borrar (IOS no
 * renombra dentro de la misma carpeta). Nombres de la NAND: maximo 12 caracteres; los mas largos
 * (idioma-interfaz.txt, *.tmp, *.bak) se guardan como "~XXXXXXX.dat" (hash del nombre).
 * Si ISFS falla en cualquier paso se devuelve error (errno) y la app sigue sin guardar: nunca se cuelga.
 */
#include <gccore.h>
#include <ogc/isfs.h>
#include <ogc/es.h>
#include <sys/iosupport.h>
#include <sys/stat.h>
#include <errno.h>
#include <fcntl.h>
#include <malloc.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "tv.h"
#include "dlog.h"

#define NF_MAX (64 * 1024)
static char nf_dir[64];       /* "/title/00010001/xxxxxxxx/data" */
static int nf_on = 0;
char nandfs_why[96] = "";   /* diagnostico para el log */

typedef struct { char path[96]; unsigned char *buf; int len, cap, pos, wr; } nf_file;

static int nf_path(const char *in, char *out, int sz) {
    const char *p = strchr(in, ':'); p = p ? p + 1 : in;
    while (*p == '/') p++;
    if (!*p || strchr(p, '/')) return 0;                      /* sin subcarpetas */
    for (const char *c = p; *c; c++) if ((unsigned char)*c < 33 || *c == '\\') return 0;
    if (strlen(p) <= 12 && p[0] != '~') snprintf(out, sz, "%s/%s", nf_dir, p);
    else {
        unsigned h = 2166136261u; for (const char *c = p; *c; c++) { h ^= (unsigned char)*c; h *= 16777619u; }
        snprintf(out, sz, "%s/~%07x.dat", nf_dir, h & 0xFFFFFFF);
    }
    return 1;
}
/* lee el archivo entero (buffer alineado a 32 para IOS); -1 si no existe */
static int nf_load(const char *path, unsigned char **out) {
    s32 fd = ISFS_Open(path, ISFS_OPEN_READ); if (fd < 0) return -1;
    static fstats st ATTRIBUTE_ALIGN(32);
    int n = -1;
    if (ISFS_GetFileStats(fd, &st) >= 0 && st.file_length <= NF_MAX) {
        unsigned char *b = memalign(32, (st.file_length + 63) & ~31);
        if (b) { n = st.file_length ? ISFS_Read(fd, b, st.file_length) : 0; if (n != (int)st.file_length) { free(b); n = -1; } else *out = b; }
    }
    ISFS_Close(fd);
    return n;
}
static int nf_save_perm(const char *path, const unsigned char *data, int len, int other) {
    unsigned char *b = memalign(32, (len + 63) & ~31); if (!b) return 0;
    memcpy(b, data, len);
    ISFS_Delete(path);
    s32 e = ISFS_CreateFile(path, 0, ISFS_OPEN_RW, ISFS_OPEN_RW, other), w = 0, fd = -1;
    int ok = e >= 0;
    if (ok) { fd = ISFS_Open(path, ISFS_OPEN_WRITE); ok = fd >= 0; if (ok) { w = len ? ISFS_Write(fd, b, len) : 0; ok = w == len; if (ISFS_Close(fd) < 0) ok = 0; } }
    if (!ok) dlog("nand: no se pudo escribir %s (crear %d, abrir %d, escribir %d/%d)", path, (int)e, (int)fd, (int)w, len);
    if (ok) {   /* releer y comparar */
        unsigned char *v = NULL; int n = nf_load(path, &v);
        ok = n == len && (!len || !memcmp(v, data, len));
        free(v);
    }
    if (!ok) ISFS_Delete(path);
#ifdef TEST_FORCE_NAND
    dlog("nand save %s %d bytes ok=%d", path, len, ok);
#endif
    free(b);
    return ok;
}
static int nf_save(const char *path, const unsigned char *data, int len) { return nf_save_perm(path, data, len, 0); }

static int nf_open(struct _reent *r, void *fs, const char *path, int flags, int mode) {
    (void)mode; nf_file *f = fs; memset(f, 0, sizeof *f);
    if (!nf_path(path, f->path, sizeof f->path)) { r->_errno = EINVAL; return -1; }
    int acc = flags & O_ACCMODE;
    f->wr = acc != O_RDONLY;
    if (!(flags & O_TRUNC) || !f->wr) {
        int n = nf_load(f->path, &f->buf);
        if (n < 0) { if (!f->wr || !(flags & O_CREAT)) { r->_errno = ENOENT; return -1; } n = 0; f->buf = NULL; }
        f->len = f->cap = n;
    }
    if (flags & O_APPEND) f->pos = f->len;
    return (int)f;
}
static int nf_close(struct _reent *r, void *fd) {
    nf_file *f = fd; int ok = 1;
    if (f->wr) ok = nf_save(f->path, f->buf ? f->buf : (unsigned char *)"", f->len);
    free(f->buf); f->buf = NULL;
    if (!ok) { r->_errno = EIO; return -1; }
    return 0;
}
static ssize_t nf_write(struct _reent *r, void *fd, const char *p, size_t n) {
    nf_file *f = fd;
    if (!f->wr) { r->_errno = EBADF; return -1; }
    if (f->pos + (int)n > NF_MAX) { r->_errno = ENOSPC; return -1; }
    if (f->pos + (int)n > f->cap) {
        int c = (f->pos + n + 511) & ~511; unsigned char *b = realloc(f->buf, c);
        if (!b) { r->_errno = ENOMEM; return -1; }
        f->buf = b; f->cap = c;
    }
    if (f->pos > f->len) memset(f->buf + f->len, 0, f->pos - f->len);
    memcpy(f->buf + f->pos, p, n); f->pos += n; if (f->pos > f->len) f->len = f->pos;
    return n;
}
static ssize_t nf_read(struct _reent *r, void *fd, char *p, size_t n) {
    (void)r; nf_file *f = fd; int left = f->len - f->pos; if (left <= 0) return 0;
    if ((int)n > left) n = left;
    memcpy(p, f->buf + f->pos, n); f->pos += n; return n;
}
static off_t nf_seek(struct _reent *r, void *fd, off_t pos, int dir) {
    nf_file *f = fd; off_t b = dir == SEEK_CUR ? f->pos : dir == SEEK_END ? f->len : 0;
    if (b + pos < 0 || b + pos > NF_MAX) { r->_errno = EINVAL; return -1; }
    f->pos = b + pos; return f->pos;
}
static int nf_fstat(struct _reent *r, void *fd, struct stat *st) { (void)r; nf_file *f = fd; memset(st, 0, sizeof *st); st->st_size = f->len; st->st_mode = S_IFREG | 0666; return 0; }
static int nf_stat(struct _reent *r, const char *file, struct stat *st) {
    char p[96]; unsigned char *b = NULL; int n;
    if (!nf_path(file, p, sizeof p)) {   /* "nand:/" (la carpeta) */
        const char *q = strchr(file, ':'); q = q ? q + 1 : file; while (*q == '/') q++;
        if (!*q) { memset(st, 0, sizeof *st); st->st_mode = S_IFDIR | 0777; return 0; }
        r->_errno = ENOENT; return -1;
    }
    if ((n = nf_load(p, &b)) < 0) { r->_errno = ENOENT; return -1; }
    free(b); memset(st, 0, sizeof *st); st->st_size = n; st->st_mode = S_IFREG | 0666; return 0;
}
static int nf_unlink(struct _reent *r, const char *name) {
    char p[96]; if (!nf_path(name, p, sizeof p)) { r->_errno = EINVAL; return -1; }
    if (ISFS_Delete(p) < 0) { r->_errno = ENOENT; return -1; } return 0;
}
/* ISFS_Rename de IOS solo cambia la carpeta, no el nombre (-101 si cambia el nombre), y fuera de la
 * carpeta del titulo no se escribe nada: rename = copiar (escritura verificada) + borrar el original.
 * El que llama hace .tmp -> nombre con la version anterior en .bak, asi que siempre queda una copia buena. */
static int nf_rename(struct _reent *r, const char *a, const char *b) {
    char pa[96], pb[96]; if (!nf_path(a, pa, sizeof pa) || !nf_path(b, pb, sizeof pb)) { r->_errno = EINVAL; return -1; }
    unsigned char *t = NULL; int n = nf_load(pa, &t);
    if (n < 0) { r->_errno = ENOENT; return -1; }
    int ok = nf_save(pb, t ? t : (unsigned char *)"", n);
    free(t);
    if (!ok) { r->_errno = EIO; return -1; }
    ISFS_Delete(pa);
    return 0;
}
static int nf_mkdir(struct _reent *r, const char *path, int mode) { (void)r; (void)path; (void)mode; return 0; }   /* plana: la carpeta ya existe */

static const devoptab_t nf_dev = {
    .name = "nand", .structSize = sizeof(nf_file),
    .open_r = nf_open, .close_r = nf_close, .write_r = nf_write, .read_r = nf_read, .seek_r = nf_seek,
    .fstat_r = nf_fstat, .stat_r = nf_stat, .unlink_r = nf_unlink, .rename_r = nf_rename, .mkdir_r = nf_mkdir,
};

/* 1 si quedo montada "nand:/" (solo corriendo como el canal TV_TITLE_ID) */
int nandfs_init(void) {
#ifdef TV_TITLE_ID
    u64 tid = 0; static char dd[64] ATTRIBUTE_ALIGN(32);
    if (nf_on) return 1;
    s32 e = ES_GetTitleID(&tid);
    snprintf(nandfs_why, sizeof nandfs_why, "titulo %08x-%08x (es %d)", (unsigned)(tid >> 32), (unsigned)tid, (int)e);
    if (e < 0 || tid != TV_TITLE_ID) return 0;
    e = ES_GetDataDir(tid, dd);
    if (e < 0 || strncmp(dd, "/title/00010001/", 16) || strlen(dd) >= sizeof nf_dir) { snprintf(nandfs_why, sizeof nandfs_why, "datadir %d", (int)e); return 0; }
    e = ISFS_Initialize();
    if (e < 0) { snprintf(nandfs_why, sizeof nandfs_why, "isfs %d", (int)e); return 0; }
    snprintf(nf_dir, sizeof nf_dir, "%s", dd);
    if (AddDevice(&nf_dev) < 0) { snprintf(nandfs_why, sizeof nandfs_why, "adddevice"); return 0; }
    snprintf(nandfs_why, sizeof nandfs_why, "%s", nf_dir);
    nf_on = 1;
#endif
    return nf_on;
}
const char *nandfs_dir(void) { return nf_on ? nf_dir : ""; }

/* v1.8.3: datos de guardado como los de los canales oficiales: banner.bin (WIBN) en la carpeta del titulo, legible para el Menu de Wii */
int nandfs_banner_ok(int size) {
    char p[96]; unsigned char *b = NULL;
    if (!nf_on) return 0;
    snprintf(p, sizeof p, "%s/banner.bin", nf_dir);
    int n = nf_load(p, &b), ok = n == size && !memcmp(b, "WIBN", 4);
    free(b);
    return ok;
}
int nandfs_banner_save(const unsigned char *b, int size) {
    char p[96];
    if (!nf_on) return 0;
    snprintf(p, sizeof p, "%s/banner.bin", nf_dir);
    return nf_save_perm(p, b, size, ISFS_OPEN_READ);
}
