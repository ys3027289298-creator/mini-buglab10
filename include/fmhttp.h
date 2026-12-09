#ifndef FMHTTP_H
#define FMHTTP_H
#include "fmapi.h"
#include <pthread.h>

/*
 * 最小 HTTP/1.1 参考服务器：一个 acceptor 线程，连接串行处理
 * （GET /api/... 走 fmapi 路由；/ 与 /index.html 托管 webroot 下的
 * 前端页面）。响应统一 Connection: close，便于测试用裸 socket 收全。
 * 端口传 0 时由内核分配，启动后 h->port 为实际端口。
 */

typedef struct {
    int          listen_fd;
    int          port;
    pthread_t    thread;
    volatile int running;
    fmapi_t     *api;
    char         webroot[256];
} fmhttp_t;

/* webroot 传 NULL 时取环境变量 FM_WEB_ROOT，再缺省 "web"。 */
int  fmhttp_start(fmhttp_t *h, fmapi_t *api, const char *host, int port,
                   const char *webroot);
void fmhttp_stop(fmhttp_t *h);

/* 处理一条已连接 fd（解析请求、路由、回响应）；测试也可直接调用。 */
void fmhttp_serve_fd(fmhttp_t *h, int fd);

#endif /* FMHTTP_H */
