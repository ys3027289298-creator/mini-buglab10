/* dentcache_server.c —— 目录缓存的服务端参考实现。
 *
 * 把修复后的内存目录缓存（src/dentcache.c，dn_*）挂在服务端文件路径
 * 查询链路上，并通过 server/dentdb.c 把缓存表持久化到数据库的
 * directory_cache 表（schema 见 db/directory_cache.sql）；
 * 同时提供 HTTP 接口与 web/ 下的前端页面，按条展示命中次数。
 *
 * 接口：
 *   GET  /                      前端页面（web/index.html）
 *   GET  /app.js /styles.css    前端资源
 *   GET  /api/health            健康检查
 *   GET  /api/entries           全部目录项：name/ino/hit_count
 *   GET  /api/stats             缓存统计（条目数/查询/未命中/命中率）
 *   GET  /api/lookup?name=<n>  按名字查节点号，命中则数据库 hit_count+1
 *   POST /api/entries            加入目录项，表单 name=<名字>&ino=<节点号>
 *
 * 环境变量：DNCACHE_PORT（默认 18082）、DNCACHE_DB（默认 dentcache.db）、
 *           DNCACHE_WEB（默认 web，相对进程 cwd）。
 * 单线程迭代式服务器，足以支撑验收与演示；缓存组件本身无锁、为单线程设计。
 */
#define _POSIX_C_SOURCE 200809L

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <ctype.h>
#include <errno.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "dentcache.h"
#include "dentdb.h"

#define API_ROW_CAP 20000
#define MAX_BODY    (64 * 1024)
#define MAX_TARGET  4096

static dnt_t      g_cache;
static dentdb_t  *g_db = NULL;
static const char *g_webroot = "web";

/* ---------------- 动态字符串 ---------------- */

typedef struct {
    char  *d;
    size_t n, cap;
} sb_t;

static int sb_reserve(sb_t *b, size_t need) {
    if (b->n + need + 1 <= b->cap) return 0;
    size_t nc = b->cap ? b->cap : 256;
    while (nc < b->n + need + 1) nc <<= 1;
    char *nd = realloc(b->d, nc);
    if (nd == NULL) return -1;
    b->d = nd;
    b->cap = nc;
    return 0;
}

static int sb_append(sb_t *b, const char *s, size_t n) {
    if (sb_reserve(b, n) != 0) return -1;
    memcpy(b->d + b->n, s, n);
    b->n += n;
    b->d[b->n] = '\0';
    return 0;
}

static int sb_puts(sb_t *b, const char *s) { return sb_append(b, s, strlen(s)); }

static int sb_printf(sb_t *b, const char *fmt, ...) {
    va_list ap, ap2;
    va_start(ap, fmt);
    va_copy(ap2, ap);
    int m = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (m < 0 || sb_reserve(b, (size_t)m) != 0) { va_end(ap2); return -1; }
    vsnprintf(b->d + b->n, b->cap - b->n, fmt, ap2);
    va_end(ap2);
    b->n += (size_t)m;
    return 0;
}

/* 追加一个带引号、做了 JSON 转义的字符串。 */
static void sb_json_string(sb_t *b, const char *s) {
    sb_puts(b, "\"");
    for (const unsigned char *p = (const unsigned char *)s; *p; ++p) {
        switch (*p) {
            case '"':  sb_puts(b, "\\\""); break;
            case '\\': sb_puts(b, "\\\\"); break;
            case '\n': sb_puts(b, "\\n");  break;
            case '\r': sb_puts(b, "\\r");  break;
            case '\t': sb_puts(b, "\\t");  break;
            default:
                if (*p < 0x20) sb_printf(b, "\\u%04x", *p);
                else { char ch[2] = { (char)*p, '\0' }; sb_puts(b, ch); }
        }
    }
    sb_puts(b, "\"");
}

/* ---------------- 编码/表单工具 ---------------- */

static int hex_val(int c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void url_decode(char *dst, const char *src, size_t dstsz) {
    size_t o = 0;
    for (const unsigned char *s = (const unsigned char *)src; *s != '\0' && o + 1 < dstsz; ) {
        if (*s == '+') { dst[o++] = ' '; ++s; }
        else if (*s == '%' && hex_val(s[1]) >= 0 && hex_val(s[2]) >= 0) {
            dst[o++] = (char)((hex_val(s[1]) << 4) | hex_val(s[2]));
            s += 3;
        } else {
            dst[o++] = (char)*s++;
        }
    }
    dst[o] = '\0';
}

/* 从 application/x-www-form-urlencoded / query 串里取 key，结果已 URL 解码。 */
static int form_get(const char *form, const char *key, char *out, size_t outsz) {
    size_t klen = strlen(key);
    const char *p = form;
    while (p != NULL && *p != '\0') {
        const char *amp = strchr(p, '&');
        size_t seg = amp ? (size_t)(amp - p) : strlen(p);
        if (seg > klen && strncmp(p, key, klen) == 0 && p[klen] == '=') {
            char enc[1024];
            size_t vlen = seg - klen - 1;
            if (vlen >= sizeof(enc)) vlen = sizeof(enc) - 1;
            memcpy(enc, p + klen + 1, vlen);
            enc[vlen] = '\0';
            url_decode(out, enc, outsz);
            return 0;
        }
        if (!amp) break;
        p = amp + 1;
    }
    if (outsz) out[0] = '\0';
    return -1;
}

static int header_content_length(const char *headers, long *out) {
    /* 头部均为 ASCII；做大小写不敏感匹配。 */
    const char *p = headers;
    while (p && *p) {
        if (strncasecmp(p, "content-length:", 15) == 0) {
            *out = strtol(p + 15, NULL, 10);
            return 0;
        }
        const char *nl = strchr(p, '\n');
        if (!nl) break;
        p = nl + 1;
    }
    *out = 0;
    return -1;
}

/* ---------------- HTTP 输出 ---------------- */

static ssize_t send_all(int fd, const char *buf, size_t len) {
    size_t off = 0;
    while (off < len) {
        ssize_t n = send(fd, buf + off, len - off, 0);
        if (n < 0) { if (errno == EINTR) continue; return -1; }
        off += (size_t)n;
    }
    return (ssize_t)off;
}

static const char *status_text(int code) {
    switch (code) {
        case 200: return "OK";
        case 400: return "Bad Request";
        case 404: return "Not Found";
        case 405: return "Method Not Allowed";
        case 500: return "Internal Server Error";
        default:  return "OK";
    }
}

static void send_bytes(int fd, int status, const char *ctype,
                       const char *body, size_t blen) {
    char hdr[512];
    int hn = snprintf(hdr, sizeof(hdr),
                      "HTTP/1.1 %d %s\r\n"
                      "Content-Type: %s\r\n"
                      "Content-Length: %zu\r\n"
                      "Connection: close\r\n"
                      "Cache-Control: no-store\r\n"
                      "Access-Control-Allow-Origin: *\r\n\r\n",
                      status, status_text(status), ctype, blen);
    if (hn > 0) send_all(fd, hdr, (size_t)hn);
    if (blen > 0) send_all(fd, body, blen);
}

static void send_json_sb(int fd, int status, const sb_t *b) {
    send_bytes(fd, status, "application/json; charset=utf-8", b->d, b->n);
}

static void send_json_error(int fd, int status, const char *msg) {
    sb_t b = {0};
    sb_printf(&b, "{\"ok\":false,\"error\":");
    sb_json_string(&b, msg);
    sb_puts(&b, "}");
    send_json_sb(fd, status, &b);
    free(b.d);
}

/* ---------------- 静态前端资源（白名单，避免路径穿越） ---------------- */

static const char *static_file_for(const char *path, const char **ctype) {
    if (strcmp(path, "/") == 0 || strcmp(path, "/index.html") == 0) {
        *ctype = "text/html; charset=utf-8";
        return "index.html";
    }
    if (strcmp(path, "/app.js") == 0) {
        *ctype = "application/javascript; charset=utf-8";
        return "app.js";
    }
    if (strcmp(path, "/styles.css") == 0) {
        *ctype = "text/css; charset=utf-8";
        return "styles.css";
    }
    return NULL;
}

static void serve_static(int fd, const char *path) {
    const char *ctype = NULL;
    const char *file = static_file_for(path, &ctype);
    if (file == NULL) { send_json_error(fd, 404, "unknown path"); return; }

    char full[1024];
    snprintf(full, sizeof(full), "%s/%s", g_webroot, file);
    FILE *f = fopen(full, "rb");
    if (f == NULL) {
        fprintf(stderr, "dentcache-server: static %s: %s\n", full, strerror(errno));
        send_json_error(fd, 404, "frontend asset missing");
        return;
    }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz < 0) { fclose(f); send_json_error(fd, 500, "read asset failed"); return; }
    char *buf = malloc((size_t)sz + 1);
    if (buf == NULL) { fclose(f); send_json_error(fd, 500, "oom"); return; }
    size_t rd = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    send_bytes(fd, 200, ctype, buf, rd);
    free(buf);
}

/* ---------------- API 处理 ---------------- */

static void api_health(int fd) {
    sb_t b = {0};
    sb_puts(&b, "{\"ok\":true,\"service\":\"dentcache\"}");
    send_json_sb(fd, 200, &b);
    free(b.d);
}

static void api_entries(int fd) {
    dentdb_row_t *rows = calloc(API_ROW_CAP, sizeof(*rows));
    if (rows == NULL) { send_json_error(fd, 500, "oom"); return; }

    int n = dentdb_list(g_db, rows, API_ROW_CAP);
    if (n < 0) { free(rows); send_json_error(fd, 500, "db list failed"); return; }
    int shown = n > API_ROW_CAP ? API_ROW_CAP : n;

    sb_t b = {0};
    sb_printf(&b, "{\"ok\":true,\"count\":%d,\"truncated\":%s,\"entries\":[",
              n, n > API_ROW_CAP ? "true" : "false");
    for (int i = 0; i < shown; ++i) {
        if (i) sb_puts(&b, ",");
        sb_puts(&b, "{\"name\":");
        sb_json_string(&b, rows[i].name);
        sb_printf(&b, ",\"ino\":%d,\"hit_count\":%llu,\"len\":%zu}",
                  rows[i].ino, (unsigned long long)rows[i].hit_count,
                  strlen(rows[i].name));
    }
    sb_puts(&b, "]}");
    free(rows);
    send_json_sb(fd, 200, &b);
    free(b.d);
}

static void api_stats(int fd) {
    uint32_t entries = 0;
    uint64_t lookups = 0, misses = 0;
    dn_stats(&g_cache, &entries, &lookups, &misses);
    int dbn = dentdb_count(g_db);
    double rate = lookups ? (double)(lookups - misses) / (double)lookups : 1.0;

    sb_t b = {0};
    sb_printf(&b,
              "{\"ok\":true,\"cache_entries\":%u,\"db_rows\":%d,"
              "\"lookups\":%llu,\"misses\":%llu,\"hit_rate\":%.4f}",
              entries, dbn,
              (unsigned long long)lookups, (unsigned long long)misses, rate);
    send_json_sb(fd, 200, &b);
    free(b.d);
}

static void api_lookup(int fd, const char *query) {
    char name[512];
    if (form_get(query, "name", name, sizeof(name)) != 0 || name[0] == '\0') {
        send_json_error(fd, 400, "missing name");
        return;
    }
    size_t nlen = strlen(name);
    if (nlen > DN_NAME_MAX) {
        sb_t b = {0};
        sb_puts(&b, "{\"ok\":false,\"error\":\"name too long (max 64)\",\"name\":");
        sb_json_string(&b, name);
        sb_puts(&b, "}");
        send_json_sb(fd, 400, &b);
        free(b.d);
        return;
    }

    int ino = dn_lookup_counted(&g_cache, name);
    if (ino >= 0) (void)dentdb_record_hit(g_db, name, 0);

    sb_t b = {0};
    sb_puts(&b, "{\"ok\":true,\"found\":");
    sb_puts(&b, ino >= 0 ? "true" : "false");
    sb_printf(&b, ",\"name\":");
    sb_json_string(&b, name);
    sb_printf(&b, ",\"ino\":%d}", ino);
    send_json_sb(fd, 200, &b);
    free(b.d);
}

static void api_add(int fd, const char *body) {
    char name[512], inos[64];
    if (form_get(body, "name", name, sizeof(name)) != 0 || name[0] == '\0') {
        send_json_error(fd, 400, "missing name");
        return;
    }
    if (form_get(body, "ino", inos, sizeof(inos)) != 0) {
        send_json_error(fd, 400, "missing ino");
        return;
    }
    size_t nlen = strlen(name);
    if (nlen < 1 || nlen > DN_NAME_MAX) {
        send_json_error(fd, 400, "name length must be 1..64");
        return;
    }
    char *endp = NULL;
    long ino = strtol(inos, &endp, 10);
    if (endp == inos || ino < 0 || ino > 0x7fffffff) {
        send_json_error(fd, 400, "bad ino");
        return;
    }

    if (dn_add(&g_cache, name, (int)ino) != 1) {
        send_json_error(fd, 500, "in-memory add failed");
        return;
    }
    int created = dentdb_upsert(g_db, name, (int)ino, 0);
    if (created < 0) {
        send_json_error(fd, 500, "database upsert failed");
        return;
    }

    sb_t b = {0};
    sb_puts(&b, "{\"ok\":true,\"created\":");
    sb_puts(&b, created == 1 ? "true" : "false");
    sb_printf(&b, ",\"name\":");
    sb_json_string(&b, name);
    sb_printf(&b, ",\"ino\":%ld}", ino);
    send_json_sb(fd, 200, &b);
    free(b.d);
}

/* ---------------- 连接处理 ---------------- */

static void handle_client(int cfd) {
    sb_t raw = {0};
    char chunk[4096];
    for (;;) {
        if (sb_reserve(&raw, sizeof(chunk)) != 0) break;
        ssize_t r = recv(cfd, raw.d + raw.n, sizeof(chunk), 0);
        if (r <= 0) break;
        raw.n += (size_t)r;
        raw.d[raw.n] = '\0';
        if (strstr(raw.d, "\r\n\r\n") != NULL) break;
        if (raw.n > MAX_BODY + 8192) break;
    }
    if (raw.d == NULL || raw.n == 0) { free(raw.d); return; }

    char *hend = strstr(raw.d, "\r\n\r\n");
    if (hend == NULL) { send_json_error(cfd, 400, "bad request"); free(raw.d); return; }
    size_t header_bytes = (size_t)(hend + 4 - raw.d);

    char method[16], target[MAX_TARGET], version[16];
    if (sscanf(raw.d, "%15s %4095s %15s", method, target, version) != 3) {
        send_json_error(cfd, 400, "bad request line");
        free(raw.d);
        return;
    }

    char path[MAX_TARGET], query[MAX_TARGET] = {0};
    char *q = strchr(target, '?');
    if (q != NULL) {
        size_t plen = (size_t)(q - target);
        if (plen >= sizeof(path)) plen = sizeof(path) - 1;
        memcpy(path, target, plen); path[plen] = '\0';
        strncpy(query, q + 1, sizeof(query) - 1);
    } else {
        strncpy(path, target, sizeof(path) - 1);
        path[sizeof(path) - 1] = '\0';
    }

    long clen = 0;
    header_content_length(raw.d, &clen);
    if (clen < 0 || clen > MAX_BODY) clen = 0;

    /* 取出头部缓冲区里可能已经捎带的请求体，再补齐剩余字节。 */
    char *body = calloc((size_t)clen + 1, 1);
    if (body == NULL) { send_json_error(cfd, 500, "oom"); free(raw.d); return; }
    size_t body_in_buf = raw.n - header_bytes;
    size_t want = (size_t)clen;
    size_t have = body_in_buf < want ? body_in_buf : want;
    if (have > 0) memcpy(body, hend + 4, have);
    size_t off = have;
    while (off < want) {
        ssize_t r = recv(cfd, body + off, want - off, 0);
        if (r <= 0) break;
        off += (size_t)r;
    }

    if (strcmp(method, "GET") == 0) {
        if (strcmp(path, "/api/health") == 0) api_health(cfd);
        else if (strcmp(path, "/api/entries") == 0) api_entries(cfd);
        else if (strcmp(path, "/api/stats") == 0) api_stats(cfd);
        else if (strcmp(path, "/api/lookup") == 0) api_lookup(cfd, query);
        else serve_static(cfd, path);
    } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/entries") == 0) {
        api_add(cfd, body);
    } else if (strcmp(method, "OPTIONS") == 0) {
        send_bytes(cfd, 204, "text/plain", "", 0);
    } else {
        send_json_error(cfd, 405, "method/path not allowed");
    }

    free(body);
    free(raw.d);
}

int main(int argc, char **argv) {
    int port = 18082;
    const char *env_port = getenv("DNCACHE_PORT");
    if (env_port != NULL && env_port[0] != '\0') port = atoi(env_port);
    if (argc > 1) port = atoi(argv[1]);

    const char *dbpath = getenv("DNCACHE_DB");
    if (dbpath == NULL || dbpath[0] == '\0') dbpath = "dentcache.db";
    g_webroot = getenv("DNCACHE_WEB");
    if (g_webroot == NULL || g_webroot[0] == '\0') g_webroot = "web";

    signal(SIGPIPE, SIG_IGN);

    if (dentdb_open(&g_db, dbpath) != 0) return 1;
    dn_init(&g_cache);

    dentdb_row_t *rows = calloc(API_ROW_CAP, sizeof(*rows));
    if (rows == NULL) { dentdb_close(g_db); return 1; }
    int n = dentdb_list(g_db, rows, API_ROW_CAP);
    int loaded = 0;
    if (n > 0) {
        int shown = n > API_ROW_CAP ? API_ROW_CAP : n;
        for (int i = 0; i < shown; ++i)
            if (dn_add(&g_cache, rows[i].name, rows[i].ino) == 1) ++loaded;
    }
    free(rows);
    fprintf(stderr, "dentcache-server: loaded %d rows from %s into dn cache\n",
            loaded, dbpath);

    int lfd = socket(AF_INET, SOCK_STREAM, 0);
    if (lfd < 0) { perror("socket"); dentdb_close(g_db); return 1; }
    int one = 1;
    setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons((uint16_t)port);
    if (bind(lfd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        fprintf(stderr, "dentcache-server: bind 127.0.0.1:%d: %s\n",
                port, strerror(errno));
        close(lfd);
        dentdb_close(g_db);
        return 1;
    }
    if (listen(lfd, 16) != 0) {
        perror("listen");
        close(lfd);
        dentdb_close(g_db);
        return 1;
    }

    fprintf(stderr, "dentcache-server: listening on http://127.0.0.1:%d "
                    "(web=%s db=%s)\n", port, g_webroot, dbpath);
    for (;;) {
        struct sockaddr_in peer;
        socklen_t plen = sizeof(peer);
        int cfd = accept(lfd, (struct sockaddr *)&peer, &plen);
        if (cfd < 0) {
            if (errno == EINTR) continue;
            perror("accept");
            continue;
        }
        handle_client(cfd);
        close(cfd);
    }
    /* 不可达；SIGTERM 由默认处置结束进程，SQLite 每条语句均已提交。 */
    close(lfd);
    dentdb_close(g_db);
    return 0;
}
