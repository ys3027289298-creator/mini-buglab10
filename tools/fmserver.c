/*
 * fmserver：区间映射的服务端读路径参考进程。
 *
 * 启动后在内存里建好三个演示文件的区间表与物理介质内容，注册到 fmapi，
 * 由 fmhttp 提供：
 *   GET /                                  前端页面（web/index.html）
 *   GET /api/files                         每个文件占多少区间
 *   GET /api/files/<id>/intervals         文件区间表
 *   GET /api/files/<id>/read?offset=N     经读路径映射并返回物理块/内容
 *
 * 构建：make fmserver
 * 运行：./build/fmserver [--port 18080] [--web-root web]
 *       （端口也可用环境变量 FM_PORT；Web 根可用 FM_WEB_ROOT）
 */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <unistd.h>
#include "fiemap.h"
#include "fmstore.h"
#include "fmapi.h"
#include "fmhttp.h"

static volatile sig_atomic_t g_stop = 0;
static void on_signal(int sig) { (void)sig; g_stop = 1; }

static unsigned char pat_byte(int i, int k) {
    return (unsigned char)((i * 7 + k * 5 + 0x11) & 0xff);
}

int main(int argc, char **argv) {
    int port = 0;
    const char *webroot = NULL;
    const char *env_port = getenv("FM_PORT");
    if (env_port != NULL) port = atoi(env_port);
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--port") == 0 && i + 1 < argc) port = atoi(argv[++i]);
        else if (strcmp(argv[i], "--web-root") == 0 && i + 1 < argc) webroot = argv[++i];
        else if (strcmp(argv[i], "-h") == 0 || strcmp(argv[i], "--help") == 0) {
            printf("usage: %s [--port N] [--web-root DIR]\n", argv[0]);
            return 0;
        }
    }
    if (port <= 0) port = 18080;

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);

    fmapi_t api;
    fmapi_init(&api);

    /* 文件 101：64 个相邻 128 字节区间（接缝批次样例），每段独立物理块与模式 */
    fmt_t m101; fm_init(&m101);
    fmvolume_t v101;
    if (!fm_vol_init(&v101, 1100UL * 4096, 4096)) { printf("vol101 oom\n"); return 2; }
    unsigned char pbuf[128];
    for (int i = 0; i < 64; i++) {
        if (fm_add(&m101, (long)i * 128, 128, 1000 + i) != 1) return 2;
        for (int k = 0; k < 128; k++) pbuf[k] = pat_byte(i, k);
        if (fm_write_at(&v101, &m101, (long)i * 128, pbuf, 128) != 128) return 2;
    }
    fm_build(&m101);
    fmapi_register(&api, 101, &m101, &v101);

    /* 文件 102：报告原例两区间 + 200 字节梯度逻辑内容 */
    fmt_t m102; fm_init(&m102);
    fmvolume_t v102;
    if (!fm_vol_init(&v102, 32UL * 4096, 4096)) return 2;
    fm_add(&m102, 0, 100, 10);
    fm_add(&m102, 100, 100, 20);
    fm_build(&m102);
    unsigned char grad[200];
    for (int i = 0; i < 200; i++) grad[i] = (unsigned char)(i & 0xff);
    fm_write_at(&v102, &m102, 0, grad, 200);
    fmapi_register(&api, 102, &m102, &v102);

    /* 文件 103：单个 1MiB 区间（长度档位在线演示） */
    fmt_t m103; fm_init(&m103);
    fmvolume_t v103;
    if (!fm_vol_init(&v103, 5500UL * 4096, 4096)) return 2;
    fm_add(&m103, 0, 1024 * 1024, 5000);
    fm_build(&m103);
    unsigned char *big = (unsigned char *)malloc(1024 * 1024);
    if (!big) return 2;
    for (int i = 0; i < 1024 * 1024; i++) big[i] = (unsigned char)(i * 3 + 1);
    fm_write_at(&v103, &m103, 0, big, 1024 * 1024);
    free(big);
    fmapi_register(&api, 103, &m103, &v103);

    /* 文件 104：带空洞的两区间，空洞偏移读返回 not_found */
    fmt_t m104; fm_init(&m104);
    fmvolume_t v104;
    if (!fm_vol_init(&v104, 16UL * 4096, 4096)) return 2;
    fm_add(&m104, 0, 64, 7);
    fm_add(&m104, 128, 64, 8);
    fm_build(&m104);
    fmapi_register(&api, 104, &m104, &v104);

    fmhttp_t http;
    if (fmhttp_start(&http, &api, NULL, port, webroot) != 0) {
        printf("fmhttp_start failed (port %d?)\n", port);
        return 2;
    }

    printf("fmserver listening on http://127.0.0.1:%d\n", http.port);
    printf("  frontend:        http://127.0.0.1:%d/\n", http.port);
    printf("  file interval counts: http://127.0.0.1:%d/api/files\n", http.port);
    printf("  intervals of 101:     http://127.0.0.1:%d/api/files/101/intervals\n", http.port);
    printf("  seam read off=128:    http://127.0.0.1:%d/api/files/101/read?offset=128\n", http.port);
    printf("  report case off=100:  http://127.0.0.1:%d/api/files/102/read?offset=100\n", http.port);
    printf("  hole read off=96:     http://127.0.0.1:%d/api/files/104/read?offset=96\n", http.port);
    printf("press Ctrl-C to stop.\n");

    while (!g_stop) sleep(1);

    fmhttp_stop(&http);
    fm_vol_destroy(&v104); fm_destroy(&m104);
    fm_vol_destroy(&v103); fm_destroy(&m103);
    fm_vol_destroy(&v102); fm_destroy(&m102);
    fm_vol_destroy(&v101); fm_destroy(&m101);
    printf("fmserver stopped.\n");
    return 0;
}
