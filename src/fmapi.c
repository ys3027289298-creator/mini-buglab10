#include "fmapi.h"
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

/* 动态 JSON 文本缓冲。 */
typedef struct {
    char  *p;
    size_t n, cap;
} jb_t;

static void jb_init(jb_t *b) { b->cap = 256; b->n = 0; b->p = (char *)malloc(b->cap); if (b->p) b->p[0] = '\0'; }
static int jb_reserve(jb_t *b, size_t extra) {
    if (b->n + extra + 1 <= b->cap) return 1;
    size_t nc = b->cap ? b->cap : 256;
    while (nc < b->n + extra + 1) nc *= 2;
    char *q = (char *)realloc(b->p, nc);
    if (!q) return 0;
    b->p = q; b->cap = nc;
    return 1;
}
static void jb_puts(jb_t *b, const char *s) {
    size_t l = strlen(s);
    if (!jb_reserve(b, l)) return;
    memcpy(b->p + b->n, s, l);
    b->n += l;
    b->p[b->n] = '\0';
}
static void jb_printf(jb_t *b, const char *fmt, ...) {
    va_list ap, ap2;
    va_start(ap, fmt);
    va_copy(ap2, ap);
    int need = vsnprintf(NULL, 0, fmt, ap2);
    va_end(ap2);
    if (need >= 0 && jb_reserve(b, (size_t)need)) {
        vsnprintf(b->p + b->n, b->cap - b->n, fmt, ap);
        b->n += (size_t)need;
    }
    va_end(ap);
}
static char *jb_take(jb_t *b) {
    char *r = b->p;
    b->p = NULL; b->n = b->cap = 0;
    return r;
}

void fmapi_init(fmapi_t *a) { memset(a, 0, sizeof(*a)); }

int fmapi_register(fmapi_t *a, long file_id, fmt_t *map, fmvolume_t *vol) {
    if (a == NULL || map == NULL) return -1;
    for (int i = 0; i < a->n; i++)
        if (a->f[i].file_id == file_id) return -1;
    if (a->n >= FMAPI_MAX_FILES) return -1;
    a->f[a->n].file_id = file_id;
    a->f[a->n].map = map;
    a->f[a->n].vol = vol;
    a->n++;
    return 0;
}

int fmapi_file_count(const fmapi_t *a) { return a ? a->n : 0; }

const fmfile_t *fmapi_find(const fmapi_t *a, long file_id) {
    if (!a) return NULL;
    for (int i = 0; i < a->n; i++)
        if (a->f[i].file_id == file_id) return &a->f[i];
    return NULL;
}

int fmapi_interval_count(const fmapi_t *a, long file_id) {
    const fmfile_t *f = fmapi_find(a, file_id);
    return f ? (int)fm_count(f->map) : -1;
}

char *fmapi_files_json(const fmapi_t *a) {
    jb_t b;
    jb_init(&b);
    jb_puts(&b, "{\"ok\":true,\"files\":[");
    for (int i = 0; i < a->n; i++) {
        if (i) jb_puts(&b, ",");
        jb_printf(&b, "{\"file_id\":%ld,\"interval_count\":%zu}",
                  a->f[i].file_id, fm_count(a->f[i].map));
    }
    jb_puts(&b, "]}");
    return jb_take(&b);
}

char *fmapi_intervals_json(const fmapi_t *a, long file_id) {
    const fmfile_t *f = fmapi_find(a, file_id);
    if (!f) return NULL;
    jb_t b;
    jb_init(&b);
    jb_printf(&b, "{\"ok\":true,\"file_id\":%ld,\"interval_count\":%zu,\"intervals\":[",
              file_id, fm_count(f->map));
    for (size_t i = 0; i < f->map->n; i++) {
        const fment_t *e = &f->map->e[i];
        if (i) jb_puts(&b, ",");
        jb_printf(&b, "{\"seq\":%zu,\"start\":%ld,\"len\":%ld,\"phys\":%ld}",
                  i, e->start, e->len, e->phys);
    }
    jb_puts(&b, "]}");
    return jb_take(&b);
}

#define FMAPI_READ_CHUNK 32

char *fmapi_read_json(const fmapi_t *a, long file_id, long off, int *status) {
    const fmfile_t *f = fmapi_find(a, file_id);
    jb_t b;
    jb_init(&b);

    if (!f) {
        if (status) *status = 404;
        jb_printf(&b, "{\"ok\":false,\"error\":\"unknown_file\",\"file_id\":%ld}", file_id);
        return jb_take(&b);
    }
    if (off < 0) {
        if (status) *status = 400;
        jb_printf(&b, "{\"ok\":false,\"error\":\"bad_offset\",\"file_id\":%ld,\"offset\":%ld}",
                  file_id, off);
        return jb_take(&b);
    }

    fment_t ent;
    if (!fm_find(f->map, off, &ent)) {
        if (status) *status = 404; /* 区间之外：找不到 */
        jb_printf(&b,
                  "{\"ok\":false,\"error\":\"not_found\",\"file_id\":%ld,\"offset\":%ld}",
                  file_id, off);
        return jb_take(&b);
    }

    jb_printf(&b,
              "{\"ok\":true,\"file_id\":%ld,\"offset\":%ld,\"found\":true,"
              "\"at_interval_start\":%s,\"interval\":{\"start\":%ld,\"len\":%ld,\"phys\":%ld}",
              file_id, off, off == ent.start ? "true" : "false",
              ent.start, ent.len, ent.phys);

    if (f->vol != NULL) {
        unsigned char chunk[FMAPI_READ_CHUNK];
        long rn = fm_read_at(f->vol, f->map, off, chunk, sizeof(chunk));
        if (rn > 0) {
            unsigned char one;
            int have_one = (fm_read_byte(f->vol, f->map, off, &one) == 0);
            jb_puts(&b, ",\"content\":{\"chunk_len\":");
            jb_printf(&b, "%ld", rn);
            jb_puts(&b, ",\"byte\":");
            if (have_one) jb_printf(&b, "%d", (int)one); else jb_puts(&b, "null");
            jb_puts(&b, ",\"hex\":\"");
            for (long i = 0; i < rn; i++) jb_printf(&b, "%02x", chunk[i]);
            jb_puts(&b, "\"}");
        }
    }
    jb_puts(&b, "}}");
    if (status) *status = 200;
    return jb_take(&b);
}

/* 从 query 串里取 long 参数；找到返回 1。 */
static int query_long(const char *query, const char *key, long *out) {
    if (query == NULL) return 0;
    size_t klen = strlen(key);
    const char *p = query;
    while (*p) {
        if (strncmp(p, key, klen) == 0 && (p[klen] == '=')) {
            const char *v = p + klen + 1;
            char *end = NULL;
            long val = strtol(v, &end, 10);
            if (end == v) return 0;
            *out = val;
            return 1;
        }
        const char *amp = strchr(p, '&');
        if (!amp) break;
        p = amp + 1;
    }
    return 0;
}

static int parse_id(const char *s, long *out) {
    if (s == NULL || *s == '\0') return 0;
    char *end = NULL;
    long v = strtol(s, &end, 10);
    if (end == s || *end != '\0' || v < 0) return 0;
    *out = v;
    return 1;
}

static char *err_json(int status, const char *code, const char *msg) {
    jb_t b;
    jb_init(&b);
    jb_printf(&b, "{\"ok\":false,\"error\":\"%s\",\"message\":\"%s\",\"status\":%d}",
              code, msg, status);
    return jb_take(&b);
}

int fmapi_route(const fmapi_t *a, const char *method, const char *target, char **body) {
    if (body == NULL) return 500;
    *body = NULL;
    if (a == NULL || method == NULL || target == NULL) {
        *body = err_json(500, "internal", "null api");
        return 500;
    }
    if (strcmp(method, "GET") != 0) {
        *body = err_json(405, "method_not_allowed", "only GET is supported");
        return 405;
    }

    char path[1024];
    const char *query = NULL;
    const char *q = strchr(target, '?');
    size_t pl = q ? (size_t)(q - target) : strlen(target);
    if (pl >= sizeof(path)) pl = sizeof(path) - 1;
    memcpy(path, target, pl);
    path[pl] = '\0';
    if (q) query = q + 1;

    if (strcmp(path, "/api/files") == 0) {
        *body = fmapi_files_json(a);
        return 200;
    }

    const char prefix[] = "/api/files/";
    size_t plen = sizeof(prefix) - 1;
    if (strncmp(path, prefix, plen) == 0) {
        char rest[512];
        size_t rl = strlen(path + plen);
        if (rl >= sizeof(rest)) rl = sizeof(rest) - 1;
        memcpy(rest, path + plen, rl);
        rest[rl] = '\0';

        char idbuf[64];
        const char *slash = strchr(rest, '/');
        size_t idlen = slash ? (size_t)(slash - rest) : strlen(rest);
        if (idlen >= sizeof(idbuf)) idlen = sizeof(idbuf) - 1;
        memcpy(idbuf, rest, idlen);
        idbuf[idlen] = '\0';

        long file_id;
        if (!parse_id(idbuf, &file_id)) {
            *body = err_json(400, "bad_file_id", "file id must be a non-negative integer");
            return 400;
        }

        const char *sub = slash ? slash + 1 : "";
        if (strcmp(sub, "intervals") == 0 || strcmp(sub, "") == 0) {
            char *j = fmapi_intervals_json(a, file_id);
            if (!j) { *body = err_json(404, "unknown_file", "file is not registered"); return 404; }
            *body = j;
            return 200;
        }
        if (strcmp(sub, "read") == 0) {
            long off = 0;
            if (!query_long(query, "offset", &off)) {
                *body = err_json(400, "bad_offset", "missing or invalid offset parameter");
                return 400;
            }
            int status = 0;
            *body = fmapi_read_json(a, file_id, off, &status);
            return status == 0 ? 200 : status;
        }
        *body = err_json(404, "unknown_route", "use /intervals or /read");
        return 404;
    }

    *body = err_json(404, "not_found", "unknown api path");
    return 404;
}
