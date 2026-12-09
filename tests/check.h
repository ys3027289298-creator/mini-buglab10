#ifndef FM_CHECK_H
#define FM_CHECK_H
#include <stdio.h>

/* 轻量断言：失败累加并打印，main 末尾返回失败数，Makefile 靠退出码判断。 */
static int check_fails = 0;
#define CHECK(cond) do { \
    if (!(cond)) { check_fails++; \
        printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } \
} while (0)
#define CHECK_SUMMARY(name) do { \
    if (check_fails == 0) printf("%s: PASS\n", name); \
    else printf("%s: %d FAILURE(S)\n", name, check_fails); \
    return check_fails; } while (0)
#endif
