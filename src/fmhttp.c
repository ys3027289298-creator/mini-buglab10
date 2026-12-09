#define _POSIX_C_SOURCE 200809L
#include "fmhttp.h"
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <sys/time.h>
#include <pthread.h>

static void send_all(int fd, const char *buf, size_t len) {
    size_t off = 0;
    while (off < len) {
        ssize_t w = send(fd, buf + off, len - off, MSG_NOSIGNAL);
        if (w < 0) {
            if (errno == EINTR) continue;
            break;
        }
        off += (size_t)w;
    }
}

static const char *reason_phrase(int status) {
    switch (status) {
        case 200: return "OK";
        case 400: return "Bad Request";
        case 404: return "Not Found";
        case 405: return "Method Not Allowed";
        default:  return "Internal Server Error";
    }
}

static void send_response(int fd, int status, const char *ctype,
                          const char *body, size_t blen) {
    char hdr[640];
    int hlen = snprintf(hdr, sizeof(hdr),
        "HTTP/1.1 %d %s\r\n"
        "Content-Type: %s\r\n"
        "Content-Length: %zu\r\n"
        "Connection: close\r\n"
        "Access-Control-Allow-Origin: *\r\n"
        "\r\n",
        status, reason_phrase(status), ctype, blen);
    if (hlen > 0) send_all(fd, hdr, (size_t)hlen);
    if (body != NULL && blen > 0) send_all(fd, body, blen);
}

static void serve_static_index(fmhttp_t *h, int fd) {
    char path[320];
    snprintf(path, sizeof(path), "%s/index.html", h->webroot[0] ? h->webroot : "web");
    FILE *fp = fopen(path, "rb");
    if (fp == NULL) {
        const char *page =
            "<!doctype html><meta charset='utf-8'><body style='font-family:sans-serif'>"
            "<h3>fiemap server</h3><p>前端页面未找到（查找 %s）。</p>"
            "<p>API: <a href='/api/files'>/api/files</a></p></body>";
        char buf[512];
        int n = snprintf(buf, sizeof(buf), page, path);
        send_response(fd, 404, "text/html; charset=utf-8", buf, (size_t)n);
        return;
    }
    fseek(fp, 0, SEEK_END);
    long sz = ftell(fp);
    fseek(fp, 0, SEEK_SET);
    if (sz < 0 || sz > 2 * 1024 * 1024) { fclose(fp); send_response(fd, 500, "text/plain", "too large", 9); return; }
    char *data = (char *)malloc((size_t)sz + 1);
    if (data == NULL) { fclose(fp); send_response(fd, 500, "text/plain", "oom", 3); return; }
    size_t rd = fread(data, 1, (size_t)sz, fp);
    fclose(fp);
    send_response(fd, 200, "text/html; charset=utf-8", data, rd);
    free(data);
}

void fmhttp_serve_fd(fmhttp_t *h, int fd) {
    struct timeval rcvto;
    rcvto.tv_sec = 5;
    rcvto.tv_usec = 0;
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &rcvto, sizeof(rcvto));

    char req[4096];
    size_t total = 0;
    for (;;) {
        if (total >= sizeof(req) - 1) break;
        ssize_t r = recv(fd, req + total, sizeof(req) - 1 - total, 0);
        if (r <= 0) break;
        total += (size_t)r;
        req[total] = '\0';
        if (strstr(req, "\r\n\r\n") != NULL) break;
    }
    if (total == 0) return;
    req[total] = '\0';

    char method[16], target[2048];
    if (sscanf(req, "%15s %2047s", method, target) != 2) {
        const char *bad = "{\"ok\":false,\"error\":\"bad_request\"}";
        send_response(fd, 400, "application/json; charset=utf-8", bad, strlen(bad));
        return;
    }

    char path[2048];
    const char *q = strchr(target, '?');
    size_t pl = q ? (size_t)(q - target) : strlen(target);
    if (pl >= sizeof(path)) pl = sizeof(path) - 1;
    memcpy(path, target, pl);
    path[pl] = '\0';

    if (strcmp(path, "/") == 0 || strcmp(path, "/index.html") == 0) {
        serve_static_index(h, fd);
        return;
    }

    char *body = NULL;
    int status = fmapi_route(h->api, method, target, &body);
    if (body == NULL) {
        body = strdup("{\"ok\":false,\"error\":\"internal\"}");
        status = 500;
    }
    send_response(fd, status, "application/json; charset=utf-8", body, strlen(body));
    free(body);
}

static void *accept_loop(void *arg) {
    fmhttp_t *h = (fmhttp_t *)arg;
    while (h->running) {
        struct sockaddr_storage ss;
        socklen_t sl = sizeof(ss);
        int c = accept(h->listen_fd, (struct sockaddr *)&ss, &sl);
        if (c < 0) {
            if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) continue;
            if (!h->running) break;
            continue;
        }
        fmhttp_serve_fd(h, c);
        close(c);
    }
    return NULL;
}

int fmhttp_start(fmhttp_t *h, fmapi_t *api, const char *host, int port,
                 const char *webroot) {
    if (h == NULL || api == NULL) return -1;
    memset(h, 0, sizeof(*h));
    h->listen_fd = -1;
    h->api = api;
    h->running = 0;
    if (webroot != NULL) {
        snprintf(h->webroot, sizeof(h->webroot), "%s", webroot);
    } else {
        const char *env = getenv("FM_WEB_ROOT");
        snprintf(h->webroot, sizeof(h->webroot), "%s", env != NULL ? env : "web");
    }

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons((uint16_t)port);
    if (host == NULL || strcmp(host, "0.0.0.0") == 0) {
        addr.sin_addr.s_addr = htonl(INADDR_ANY);
    } else if (strcmp(host, "127.0.0.1") == 0 || strcmp(host, "localhost") == 0) {
        addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    } else if (inet_pton(AF_INET, host, &addr.sin_addr) != 1) {
        close(fd);
        return -1;
    }

    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        close(fd);
        return -1;
    }
    if (listen(fd, 16) != 0) {
        close(fd);
        return -1;
    }

    struct timeval atv;
    atv.tv_sec = 0;
    atv.tv_usec = 250000; /* accept 最多阻塞 250ms，保证 stop 及时 */
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &atv, sizeof(atv));

    struct sockaddr_in actual;
    socklen_t al = sizeof(actual);
    if (getsockname(fd, (struct sockaddr *)&actual, &al) == 0)
        h->port = ntohs(actual.sin_port);
    else
        h->port = port;

    h->listen_fd = fd;
    h->running = 1;
    if (pthread_create(&h->thread, NULL, accept_loop, h) != 0) {
        h->running = 0;
        close(fd);
        h->listen_fd = -1;
        return -1;
    }
    return 0;
}

void fmhttp_stop(fmhttp_t *h) {
    if (h == NULL) return;
    h->running = 0;
    if (h->listen_fd >= 0) shutdown(h->listen_fd, SHUT_RDWR);
    pthread_join(h->thread, NULL);
    if (h->listen_fd >= 0) close(h->listen_fd);
    h->listen_fd = -1;
}
