/* wq_serve：写盘队列的服务端写入路径 + 队列深度 HTTP 接口。
 *
 *   wq_serve <db_path> <obj_root> <index.html> [port]
 *
 * 路由：
 *   GET  /                前端监控页（server/index.html）
 *   GET  /api/health      健康检查
 *   GET  /api/queues      每个队列的实时深度与累计计数（JSON）
 *   POST /api/write       {"queue":"q0","sec":100,"len":8}  接收一条写
 *   POST /api/flush       {"queue":"q0"} 或 {"queue":"*"} 合并并落盘
 *
 * 所有写入都经过 pipeline/wq_pipe.c -> wqueue.c 的合并逻辑，
 * 队列记录进 SQLite 队列表，落盘组进对象存储。单线程、阻塞 IO、
 * 只监听 127.0.0.1，面向本地验收与演示，无第三方依赖（除 sqlite3）。
 */
#include "pipeline/wq_pipe.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <signal.h>
#include <errno.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <netinet/in.h>

#define MAX_QUEUES 32
#define REQ_CAP (1u << 16)

typedef struct {
    char name[64];
    wq_pipe_t pipe;
    int used;
} qslot_t;

static volatile sig_atomic_t g_stop = 0;
static void on_signal(int sig) { (void)sig; g_stop = 1; }

static qslot_t g_qs[MAX_QUEUES];

static qslot_t *queue_get(const char *name, int create,
                          const char *db_path, const char *obj_root) {
    for (int i = 0; i < MAX_QUEUES; i++)
        if (g_qs[i].used && strcmp(g_qs[i].name, name) == 0) return &g_qs[i];
    if (!create) return NULL;
    for (int i = 0; i < MAX_QUEUES; i++) {
        if (!g_qs[i].used) {
            if (wqp_open(&g_qs[i].pipe, name, db_path, obj_root) != 0) return NULL;
            snprintf(g_qs[i].name, sizeof(g_qs[i].name), "%s", name);
            g_qs[i].used = 1;
            return &g_qs[i];
        }
    }
    return NULL;
}

static int queue_name_ok(const char *s) {
    if (!s || !*s || strlen(s) >= sizeof(g_qs[0].name)) return 0;
    for (const char *p = s; *p; p++) {
        unsigned char c = (unsigned char)*p;
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
              (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.'))
            return 0;
    }
    return 1;
}

/* ---- 极简 JSON 字段提取（只覆盖本服务自己收发的扁平 JSON） ---- */
static const char *json_find_key(const char *body, const char *key) {
    char pat[80];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(body, pat);
    if (!p) return NULL;
    p += strlen(pat);
    while (*p && *p != ':') p++;
    if (*p != ':') return NULL;
    p++;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
    return p;
}

static long long j_long(const char *body, const char *key, long long def) {
    const char *p = json_find_key(body, key);
    if (!p || (*p != '-' && (*p < '0' || *p > '9'))) return def;
    return strtoll(p, NULL, 10);
}

static int j_str(const char *body, const char *key, char *out, size_t outsz) {
    const char *p = json_find_key(body, key);
    if (!p || *p != '"') return -1;
    p++;
    size_t n = 0;
    while (*p && *p != '"' && n + 1 < outsz) out[n++] = *p++;
    out[n] = '\0';
    return *p == '"' ? 0 : -1;
}

static void send_all(int fd, const char *buf, size_t len) {
    size_t off = 0;
    while (off < len) {
        ssize_t w = send(fd, buf + off, len - off, 0);
        if (w < 0) { if (errno == EINTR) continue; return; }
        off += (size_t)w;
    }
}

static void send_response(int fd, int code, const char *ctype,
                          const char *body, size_t blen) {
    char hdr[512];
    const char *reason = code == 200 ? "OK" : code == 400 ? "Bad Request"
                       : code == 404 ? "Not Found" : code == 500 ? "Internal Error"
                       : "OK";
    int hn = snprintf(hdr, sizeof(hdr),
        "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\n"
        "Connection: close\r\nCache-Control: no-store\r\n\r\n",
        code, reason, ctype, blen);
    send_all(fd, hdr, (size_t)hn);
    if (body && blen) send_all(fd, body, blen);
}

static void send_json(int fd, int code, const char *json) {
    send_response(fd, code, "application/json; charset=utf-8", json, strlen(json));
}

static char *read_file_all(const char *path, size_t *out_len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return NULL; }
    long sz = ftell(f);
    if (sz < 0 || sz > 2 * 1024 * 1024) { fclose(f); return NULL; }
    rewind(f);
    char *buf = malloc((size_t)sz + 1);
    if (!buf) { fclose(f); return NULL; }
    size_t rd = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    buf[rd] = '\0';
    *out_len = rd;
    return buf;
}

static void handle_queues(int fd) {
    char json[8192];
    int n = 0;
    n += snprintf(json + n, sizeof(json) - n, "{\"queues\":[");
    int first = 1;
    for (int i = 0; i < MAX_QUEUES; i++) {
        if (!g_qs[i].used) continue;
        wq_pipe_t *p = &g_qs[i].pipe;
        n += snprintf(json + n, sizeof(json) - n,
            "%s{\"name\":\"%s\",\"depth\":%d,\"pending\":%d,"
            "\"total_writes\":%lld,\"total_landed\":%lld,"
            "\"total_groups\":%lld,\"total_merges\":%lld}",
            first ? "" : ",", p->queue, p->q.n, p->q.n,
            p->total_writes, p->total_landed, p->total_groups, p->total_merges);
        first = 0;
        if ((size_t)n >= sizeof(json) - 256) break;
    }
    n += snprintf(json + n, sizeof(json) - n, "]}");
    send_json(fd, 200, json);
}

static void handle_write(int fd, const char *body, const char *db_path,
                         const char *obj_root) {
    char qname[64];
    if (j_str(body, "queue", qname, sizeof(qname)) != 0 || !queue_name_ok(qname)) {
        send_json(fd, 400, "{\"ok\":0,\"error\":\"bad or missing queue name\"}");
        return;
    }
    long long sec = j_long(body, "sec", -1);
    long long len = j_long(body, "len", 0);
    if (sec < 0 || len <= 0) {
        send_json(fd, 400, "{\"ok\":0,\"error\":\"sec>=0 and len>0 required\"}");
        return;
    }
    qslot_t *qs = queue_get(qname, 1, db_path, obj_root);
    if (!qs) { send_json(fd, 500, "{\"ok\":0,\"error\":\"queue open failed\"}"); return; }
    if (!wqp_write(&qs->pipe, (unsigned long)sec, (int)len, (unsigned long)sec)) {
        send_json(fd, 500, "{\"ok\":0,\"error\":\"wqp_write failed\"}");
        return;
    }
    char resp[256];
    snprintf(resp, sizeof(resp),
             "{\"ok\":1,\"queue\":\"%s\",\"depth\":%d,\"seq\":%lu}",
             qs->pipe.queue, qs->pipe.q.n, qs->pipe.seq_next - 1);
    send_json(fd, 200, resp);
}

static void handle_flush(int fd, const char *body) {
    char qname[64];
    int has_q = (j_str(body, "queue", qname, sizeof(qname)) == 0);
    if (has_q && strcmp(qname, "*") != 0 && !queue_name_ok(qname)) {
        send_json(fd, 400, "{\"ok\":0,\"error\":\"bad queue name\"}");
        return;
    }
    int flushed_groups = 0, merges = 0, queues = 0;
    for (int i = 0; i < MAX_QUEUES; i++) {
        if (!g_qs[i].used) continue;
        if (has_q && strcmp(qname, "*") != 0 && strcmp(g_qs[i].name, qname) != 0)
            continue;
        int g = wqp_flush(&g_qs[i].pipe);
        if (g < 0) { send_json(fd, 500, "{\"ok\":0,\"error\":\"flush failed\"}"); return; }
        flushed_groups += g;
        merges += g_qs[i].pipe.last_merges;
        queues++;
    }
    char resp[256];
    snprintf(resp, sizeof(resp),
             "{\"ok\":1,\"queues_flushed\":%d,\"groups_landed\":%d,\"merges\":%d}",
             queues, flushed_groups, merges);
    send_json(fd, 200, resp);
}

/* 大小写不敏感地在 HTTP 头部里找 "name:"（请求缓冲已 NUL 结尾）。 */
static char *find_header_ci(char *req, const char *name) {
    size_t n = strlen(name);
    for (char *p = req; *p; p++) {
        size_t i = 0;
        while (i < n) {
            char a = p[i], b = name[i];
            if (a >= 'A' && a <= 'Z') a = (char)(a + 32);
            if (b >= 'A' && b <= 'Z') b = (char)(b + 32);
            if (a != b) break;
            i++;
        }
        if (i == n) return p;
    }
    return NULL;
}

static void handle_connection(int fd, const char *web_index,
                              const char *db_path, const char *obj_root) {
    char *req = malloc(REQ_CAP);
    if (!req) { close(fd); return; }
    /* 必须清零：malloc 可能复用刚释放的请求缓冲，残留的上一条请求里
     * 含有 "\r\n\r\n"，若先 strstr 再 recv 会把旧请求当成新请求。 */
    memset(req, 0, REQ_CAP);
    size_t total = 0;
    while (total < REQ_CAP - 1) {
        if (total > 0 && strstr(req, "\r\n\r\n")) break;
        ssize_t r = recv(fd, req + total, REQ_CAP - 1 - total, 0);
        if (r <= 0) break;
        total += (size_t)r;
        req[total] = '\0';
    }
    char *hend = strstr(req, "\r\n\r\n");
    if (!hend) { free(req); close(fd); return; }
    char *body = hend + 4;
    size_t header_bytes = (size_t)(body - req);

    long long clen = 0;
    char *cl = find_header_ci(req, "content-length:");
    if (cl) clen = strtoll(cl + strlen("content-length:"), NULL, 10);
    size_t body_have = total - header_bytes;
    while (body_have < (size_t)clen && total < REQ_CAP - 1) {
        ssize_t r = recv(fd, req + total, REQ_CAP - 1 - total, 0);
        if (r <= 0) break;
        total += (size_t)r;
        req[total] = '\0';
        body_have = total - header_bytes;
    }
    if (clen >= 0 && (size_t)clen < REQ_CAP - header_bytes)
        body[clen] = '\0';
    else
        *body = '\0';

    char method[16], path[256];
    if (sscanf(req, "%15s %255s", method, path) != 2) {
        send_json(fd, 400, "{\"ok\":0,\"error\":\"bad request line\"}");
        free(req); close(fd); return;
    }
    char *q = strchr(path, '?');
    if (q) *q = '\0';

    if (strcmp(method, "GET") == 0 && strcmp(path, "/api/health") == 0) {
        send_json(fd, 200, "{\"ok\":1,\"service\":\"wq_serve\"}");
    } else if (strcmp(method, "GET") == 0 && strcmp(path, "/api/queues") == 0) {
        handle_queues(fd);
    } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/write") == 0) {
        handle_write(fd, body, db_path, obj_root);
    } else if (strcmp(method, "POST") == 0 && strcmp(path, "/api/flush") == 0) {
        handle_flush(fd, body);
    } else if (strcmp(method, "GET") == 0 &&
               (strcmp(path, "/") == 0 || strcmp(path, "/index.html") == 0)) {
        size_t flen = 0;
        char *page = read_file_all(web_index, &flen);
        if (page) {
            send_response(fd, 200, "text/html; charset=utf-8", page, flen);
            free(page);
        } else {
            send_json(fd, 404, "{\"ok\":0,\"error\":\"index.html not found\"}");
        }
    } else {
        send_json(fd, 404, "{\"ok\":0,\"error\":\"unknown route\"}");
    }
    fprintf(stderr, "wq_serve: %s %s\n", method, path);
    free(req);
    close(fd);
}

int main(int argc, char **argv) {
    if (argc < 4) {
        fprintf(stderr, "usage: %s <db_path> <obj_root> <index.html> [port]\n", argv[0]);
        return 2;
    }
    const char *db_path = argv[1];
    const char *obj_root = argv[2];
    const char *web_index = argv[3];
    int port = argc >= 5 ? atoi(argv[4])
             : getenv("WQ_PORT") ? atoi(getenv("WQ_PORT")) : 18091;
    if (port <= 0 || port > 65535) port = 18091;

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    signal(SIGPIPE, SIG_IGN);

    int lfd = socket(AF_INET, SOCK_STREAM, 0);
    if (lfd < 0) { perror("socket"); return 1; }
    int one = 1;
    setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons((uint16_t)port);
    if (bind(lfd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        perror("bind");
        close(lfd);
        return 1;
    }
    if (listen(lfd, 16) != 0) { perror("listen"); close(lfd); return 1; }
    fprintf(stderr, "wq_serve: listening on 127.0.0.1:%d db=%s obj=%s web=%s WQ=%d\n",
            port, db_path, obj_root, web_index, WQ);

    while (!g_stop) {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(lfd, &rfds);
        struct timeval tv = { .tv_sec = 1, .tv_usec = 0 };
        int sr = select(lfd + 1, &rfds, NULL, NULL, &tv);
        if (sr < 0) { if (errno == EINTR) continue; perror("select"); break; }
        if (sr == 0) continue;
        int cfd = accept(lfd, NULL, NULL);
        if (cfd < 0) { if (errno == EINTR) continue; perror("accept"); continue; }
        handle_connection(cfd, web_index, db_path, obj_root);
    }

    for (int i = 0; i < MAX_QUEUES; i++)
        if (g_qs[i].used) wqp_close(&g_qs[i].pipe);
    close(lfd);
    fprintf(stderr, "wq_serve: stopped\n");
    return 0;
}
