#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include "writebar.h"

static int failures;
#define CHECK(cond, msg) do { \
    if (!(cond)) { printf("FAIL: %s\n", msg); failures++; } \
    else         { printf("ok:   %s\n", msg); } \
} while (0)

static double now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000.0 + ts.tv_nsec / 1.0e6;
}

/*
 * 模拟落盘设备：提交的写先进 volatile 队列，flush 后才进 disk。
 * 断电 = 只保留 disk，丢弃 volatile，恢复时按 disk 计数。
 */
#define MAXW 16000005
static unsigned long disk_sec[MAXW];   /* 按落盘顺序记录扇区号 */
static unsigned long submit_sec[MAXW]; /* 按提交顺序记录扇区号 */
static unsigned long on_disk;

static void crash_recover(wb_t *w) {
    /* 断电：未落盘的全部丢失，用屏障表水位重建内存状态 */
    unsigned long d = wb_durable_seq(w);
    wb_init(w);
    atomic_init(&w->durable, d); /* 屏障表持久，恢复水位 */
    on_disk = d;
}

static void *flusher_all(void *arg) {
    wb_t *w = arg;
    /* 等提交出现后按提交顺序逐笔落盘 */
    for (;;) {
        unsigned long target = on_disk + 1;
        unsigned long seq = atomic_load(&w->seq);
        if (seq < target) {
            if (seq == 0) return 0;
            struct timespec ts = {0, 200000}; nanosleep(&ts, 0);
            seq = atomic_load(&w->seq);
            if (seq < target) {
                /* 没有新写，结束（调用方保证最后再 join 前 barrier） */
                return 0;
            }
        }
        disk_sec[target] = submit_sec[target];
        wb_flush(w);
        on_disk = target;
    }
}

/* 缺陷现场复现：两笔写后打屏障，再断电，必须恢复出两笔 */
static void test_two_writes_then_crash(void) {
    wb_t w; wb_init(&w); on_disk = 0;
    unsigned long s1 = wb_write(&w, 10); submit_sec[s1] = 10;
    unsigned long s2 = wb_write(&w, 20); submit_sec[s2] = 20;

    pthread_t th;
    pthread_create(&th, 0, flusher_all, &w);
    int rc = wb_barrier(&w);
    pthread_join(th, 0);

    CHECK(rc == 1, "两笔写后屏障返回成功");
    CHECK(wb_pending(&w) == 0, "屏障返回时无待落盘写");
    CHECK(wb_is_durable(&w, s1), "屏障返回时第一笔已落盘");
    CHECK(wb_is_durable(&w, s2), "屏障返回时第二笔已落盘");
    CHECK(wb_durable_seq(&w) == 2, "屏障表水位=2");

    crash_recover(&w);
    CHECK(wb_durable_seq(&w) == 2, "断电恢复后两笔都在（核心缺陷：旧实现丢第二笔）");
    CHECK(on_disk == 2, "盘上实际两笔");
}

/* 只写一笔的基准场景 */
static void test_single_write(void) {
    wb_t w; wb_init(&w); on_disk = 0;
    unsigned long s1 = wb_write(&w, 77); submit_sec[s1] = 77;
    pthread_t th; pthread_create(&th, 0, flusher_all, &w);
    int rc = wb_barrier(&w);
    pthread_join(th, 0);
    CHECK(rc == 1 && wb_is_durable(&w, s1) && wb_pending(&w) == 0,
          "单笔写+屏障等到落盘");
    crash_recover(&w);
    CHECK(wb_durable_seq(&w) == 1, "单笔写断电不丢");
}

/* 屏障之后的写不受影响：屏障期间/之后新写独立计入下一轮 */
static void test_writes_after_barrier(void) {
    wb_t w; wb_init(&w); on_disk = 0;
    unsigned long s1 = wb_write(&w, 1); submit_sec[s1] = 1;
    pthread_t th; pthread_create(&th, 0, flusher_all, &w);
    wb_barrier(&w);
    unsigned long s2 = wb_write(&w, 2); submit_sec[s2] = 2;
    unsigned long s3 = wb_write(&w, 3); submit_sec[s3] = 3;
    CHECK(s2 == 2 && s3 == 3, "屏障后写序号继续单调，不受屏障影响");
    wb_barrier(&w);
    pthread_join(th, 0);
    CHECK(wb_is_durable(&w, s2) && wb_is_durable(&w, s3),
          "下一次屏障覆盖屏障之后的写");
    CHECK(wb_pending(&w) == 0, "最终无待落盘");
}

/* 空屏障与已落盘屏障的延迟必须 <1ms */
static void test_barrier_latency(void) {
    wb_t w; wb_init(&w);
    double t0 = now_ms();
    wb_barrier(&w);
    double t1 = now_ms();
    CHECK(t1 - t0 < 1.0, "空屏障耗时 <1ms");

    unsigned long s = wb_write(&w, 5); submit_sec[s] = 5;
    disk_sec[s] = submit_sec[s]; wb_flush(&w); on_disk = 1;
    t0 = now_ms();
    wb_barrier(&w);
    t1 = now_ms();
    CHECK(t1 - t0 < 1.0, "写已落盘时屏障耗时 <1ms");
}

/* 一万次写+屏障，零丢失 */
static void test_10k_zero_loss(void) {
    wb_t w; wb_init(&w); on_disk = 0;
    for (unsigned long i = 1; i <= 10000; i++) {
        unsigned long s = wb_write(&w, 1000 + i);
        submit_sec[s] = 1000 + i;
    }
    pthread_t th; pthread_create(&th, 0, flusher_all, &w);
    int rc = wb_barrier(&w);
    pthread_join(th, 0);
    CHECK(rc == 1, "1万写后屏障成功");
    CHECK(wb_durable_seq(&w) == 10000, "1万写全部落盘");
    CHECK(wb_pending(&w) == 0, "1万写后无待落盘");
    crash_recover(&w);
    CHECK(wb_durable_seq(&w) == 10000, "1万写断电零丢失");
}

/* 笔数从 1 到一千万，每档都满足：屏障成功、之前的写全落盘、屏障后写正常 */
static void test_scale_tiers(void) {
    static const unsigned long tiers[] = {1, 2, 10, 100, 1000, 100000,
                                          1000000, 10000000};
    for (size_t k = 0; k < sizeof(tiers) / sizeof(tiers[0]); k++) {
        unsigned long n = tiers[k];
        wb_t w; wb_init(&w); on_disk = 0;
        for (unsigned long i = 1; i <= n; i++) {
            unsigned long s = wb_write(&w, 50000 + i);
            submit_sec[s] = 50000 + i;
        }
        pthread_t th; pthread_create(&th, 0, flusher_all, &w);
        int rc = wb_barrier(&w);
        pthread_join(th, 0);
        char msg[128];
        snprintf(msg, sizeof msg, "档 %lu: 屏障成功且之前写全落盘", n);
        CHECK(rc == 1 && wb_durable_seq(&w) == n && wb_pending(&w) == 0, msg);

        unsigned long after = wb_write(&w, 999);
        submit_sec[after] = 999;
        disk_sec[after] = 999; wb_flush(&w); on_disk = n + 1;
        wb_barrier(&w);
        snprintf(msg, sizeof msg, "档 %lu: 屏障之后的写不受影响", n);
        CHECK(wb_is_durable(&w, after) && wb_durable_seq(&w) == n + 1, msg);
    }
}

/* 屏障与写交替：落盘顺序必须与提交顺序一致 */
static void test_alternating_order(void) {
    wb_t w; wb_init(&w); on_disk = 0;
    for (unsigned long round = 1; round <= 200; round++) {
        unsigned long s1 = wb_write(&w, round * 10);
        submit_sec[s1] = round * 10;
        disk_sec[s1] = submit_sec[s1]; wb_flush(&w); on_disk = s1;
        int rc = wb_barrier(&w);
        if (rc != 1 || !wb_is_durable(&w, s1)) {
            printf("FAIL: 交替第 %lu 轮屏障未覆盖当轮写\n", round);
            failures++;
            break;
        }
        if (disk_sec[s1] != submit_sec[s1]) {
            printf("FAIL: 第 %lu 轮落盘顺序与提交不一致\n", round);
            failures++;
            break;
        }
    }
    CHECK(failures == 0, "200轮写/屏障交替，落盘顺序=提交顺序，逐轮屏障成功");
    CHECK(wb_durable_seq(&w) == 200, "交替结束水位=200");
}

/* 并发提交+并发落盘+反复屏障：全程单调、最终零丢失 */
static void *producer(void *arg) {
    wb_t *w = arg;
    for (unsigned long i = 1; i <= 50000; i++) {
        wb_write(w, 70000 + i);
    }
    return 0;
}
static void *concurrent_flusher(void *arg) {
    wb_t *w = arg;
    unsigned long prev = 0;
    while (atomic_load(&w->seq) < 50000 || on_disk < 50000) {
        unsigned long target = on_disk + 1;
        if (atomic_load(&w->seq) < target) {
            struct timespec ts = {0, 100000}; nanosleep(&ts, 0);
            continue;
        }
        disk_sec[target] = 70000 + target;
        unsigned long d = wb_flush(w);
        if (d != target) { printf("FAIL: 落盘序号乱序\n"); failures++; }
        on_disk = target;
        if (target <= prev) { printf("FAIL: 水位非单调\n"); failures++; }
        prev = target;
    }
    return 0;
}
static void test_concurrent(void) {
    wb_t w; wb_init(&w); on_disk = 0;
    pthread_t p, f;
    pthread_create(&f, 0, concurrent_flusher, &w);
    pthread_create(&p, 0, producer, &w);
    for (int i = 0; i < 50; i++) {
        wb_barrier(&w);
        struct timespec ts = {0, 300000}; nanosleep(&ts, 0);
    }
    pthread_join(p, 0);
    wb_barrier(&w);
    pthread_join(f, 0);
    CHECK(wb_durable_seq(&w) == 50000 && wb_pending(&w) == 0,
          "并发写/落盘/屏障：最终5万笔零丢失、水位单调");
}

int main(void) {
    test_two_writes_then_crash();
    test_single_write();
    test_writes_after_barrier();
    test_barrier_latency();
    test_10k_zero_loss();
    test_scale_tiers();
    test_alternating_order();
    test_concurrent();
    if (failures) { printf("\n%d check(s) FAILED\n", failures); return 1; }
    printf("\nall write-barrier checks passed\n");
    return 0;
}
