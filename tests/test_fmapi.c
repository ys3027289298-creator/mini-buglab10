#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include "fiemap.h"
#include "fmstore.h"
#include "fmapi.h"
#include "fmhttp.h"
#include "check.h"

/* 裸 socket 发一个 GET，收完整响应（服务器 Connection: close）。 */
static char *http_get(int port, const char *path, size_t *out_len) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return NULL;
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = htons((uint16_t)port);
    inet_pton(AF_INET, "127.0.0.1", &a.sin_addr);
    if (connect(fd, (struct sockaddr *)&a, sizeof(a)) != 0) { close(fd); return NULL; }

    char req[1024];
    int n = snprintf(req, sizeof(req),
                     "GET %s HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nConnection: close\r\n\r\n",
                     path, port);
    send(fd, req, (size_t)n, 0);

    size_t cap = 8192, len = 0;
    char *buf = (char *)malloc(cap);
    if (!buf) { close(fd); return NULL; }
    for (;;) {
        if (len == cap) { cap *= 2; char *p = realloc(buf, cap); if (!p) break; buf = p; }
        ssize_t r = recv(fd, buf + len, cap - len - 1, 0);
        if (r <= 0) break;
        len += (size_t)r;
    }
    close(fd);
    buf[len] = '\0';
    if (out_len) *out_len = len;
    return buf;
}

int main(void) {
    /* ---- 两个文件：文件1 挂物理介质（接缝样例），文件2 只有映射 ---- */
    fmt_t m1, m2;
    fm_init(&m1);
    CHECK(fm_add(&m1, 0, 100, 10) == 1);
    CHECK(fm_add(&m1, 100, 100, 20) == 1);
    CHECK(fm_add(&m1, 200, 100, 30) == 1);
    CHECK(fm_build(&m1) == 1);

    fmvolume_t v1;
    /* m1 的物理块号是 10/20/30，卷至少 31 块 */
    CHECK(fm_vol_init(&v1, 64 * 4096, 4096) == 1);
    unsigned char logical[300];
    for (int i = 0; i < 300; i++) logical[i] = (unsigned char)(i & 0xff);
    CHECK(fm_write_at(&v1, &m1, 0, logical, 300) == 300);

    fm_init(&m2);
    CHECK(fm_add(&m2, 0, 10, 1) == 1);
    CHECK(fm_add(&m2, 10, 20, 2) == 1);
    CHECK(fm_add(&m2, 1000, 50, 3) == 1);
    CHECK(fm_add(&m2, 2000, 1, 4) == 1);
    CHECK(fm_build(&m2) == 1);

    fmapi_t api;
    fmapi_init(&api);
    CHECK(fmapi_register(&api, 1, &m1, &v1) == 0);
    CHECK(fmapi_register(&api, 2, &m2, NULL) == 0);
    CHECK(fmapi_register(&api, 1, &m1, &v1) == -1); /* 重复 file_id */
    CHECK(fmapi_file_count(&api) == 2);
    CHECK(fmapi_interval_count(&api, 1) == 3);        /* 前端：每个文件占多少区间 */
    CHECK(fmapi_interval_count(&api, 2) == 4);
    CHECK(fmapi_interval_count(&api, 999) == -1);

    /* ---- 直接 JSON 接口 ---- */
    char *j = fmapi_files_json(&api);
    CHECK(j != NULL);
    CHECK(strstr(j, "\"file_id\":1,\"interval_count\":3") != NULL);
    CHECK(strstr(j, "\"file_id\":2,\"interval_count\":4") != NULL);
    free(j);

    j = fmapi_intervals_json(&api, 1);
    CHECK(j != NULL);
    CHECK(strstr(j, "\"seq\":1,\"start\":100,\"len\":100,\"phys\":20") != NULL);
    free(j);
    CHECK(fmapi_intervals_json(&api, 999) == NULL);

    int st = 0;
    j = fmapi_read_json(&api, 1, 100, &st);
    CHECK(st == 200);
    CHECK(strstr(j, "\"found\":true") != NULL);
    CHECK(strstr(j, "\"at_interval_start\":true") != NULL); /* 接缝起点归后段 */
    CHECK(strstr(j, "\"phys\":20") != NULL);
    CHECK(strstr(j, "\"byte\":100") != NULL);             /* logical[100]=0x64=100 */
    CHECK(strstr(j, "\"hex\":\"646566") != NULL);          /* 内容与写入一致 */
    free(j);

    j = fmapi_read_json(&api, 1, 300, &st);
    CHECK(st == 404);
    CHECK(strstr(j, "\"error\":\"not_found\"") != NULL);
    free(j);

    j = fmapi_read_json(&api, 9, 0, &st);
    CHECK(st == 404);
    free(j);

    /* ---- 路由状态码 ---- */
    char *body = NULL;
    CHECK(fmapi_route(&api, "GET", "/api/files", &body) == 200);
    CHECK(strstr(body, "\"interval_count\":4") != NULL);
    free(body);

    CHECK(fmapi_route(&api, "GET", "/api/files/1/intervals", &body) == 200);
    CHECK(strstr(body, "\"phys\":30") != NULL);
    free(body);

    CHECK(fmapi_route(&api, "GET", "/api/files/1/read?offset=100", &body) == 200);
    CHECK(strstr(body, "\"at_interval_start\":true") != NULL);
    free(body);

    CHECK(fmapi_route(&api, "GET", "/api/files/1/read?offset=bad", &body) == 400);
    free(body);
    CHECK(fmapi_route(&api, "GET", "/api/files/1/read", &body) == 400);
    free(body);
    CHECK(fmapi_route(&api, "GET", "/api/files/abc/intervals", &body) == 400);
    free(body);
    CHECK(fmapi_route(&api, "GET", "/api/files/9/intervals", &body) == 404);
    free(body);
    CHECK(fmapi_route(&api, "POST", "/api/files", &body) == 405);
    free(body);
    CHECK(fmapi_route(&api, "GET", "/no/such/path", &body) == 404);
    free(body);

    /* ---- 真实 HTTP 端到端（临时端口） ---- */
    fmhttp_t h;
    CHECK(fmhttp_start(&h, &api, "127.0.0.1", 0, NULL) == 0);
    CHECK(h.port > 0);

    size_t rlen = 0;
    char *resp = http_get(h.port, "/api/files", &rlen);
    CHECK(resp != NULL);
    CHECK(strstr(resp, "HTTP/1.1 200") != NULL);
    CHECK(strstr(resp, "\"file_id\":1,\"interval_count\":3") != NULL);
    CHECK(strstr(resp, "\"file_id\":2,\"interval_count\":4") != NULL);
    free(resp);

    resp = http_get(h.port, "/api/files/1/read?offset=100", &rlen);
    CHECK(resp != NULL);
    CHECK(strstr(resp, "HTTP/1.1 200") != NULL);
    CHECK(strstr(resp, "\"at_interval_start\":true") != NULL);
    CHECK(strstr(resp, "\"phys\":20") != NULL);
    CHECK(strstr(resp, "\"hex\":\"646566") != NULL);
    free(resp);

    resp = http_get(h.port, "/api/files/1/intervals", &rlen);
    CHECK(resp != NULL && strstr(resp, "HTTP/1.1 200") != NULL);
    CHECK(strstr(resp, "\"seq\":0,\"start\":0") != NULL);
    free(resp);

    resp = http_get(h.port, "/api/files/9/intervals", &rlen);
    CHECK(resp != NULL && strstr(resp, "HTTP/1.1 404") != NULL);
    free(resp);

    resp = http_get(h.port, "/", &rlen); /* 前端页面或 404 占位页，都应是合法 HTTP */
    CHECK(resp != NULL && strstr(resp, "HTTP/1.1 200") != NULL);
    free(resp);

    fmhttp_stop(&h);

    fm_vol_destroy(&v1);
    fm_destroy(&m1);
    fm_destroy(&m2);

    if (check_fails == 0)
        printf("FMAPI: PASS —— 接口计数/区间表/读内容/路由状态码/HTTP 端到端全部正确\n");
    CHECK_SUMMARY("fiemap-api-http");
}
