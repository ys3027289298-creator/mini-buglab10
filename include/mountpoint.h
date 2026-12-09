#include <stddef.h>
/* 挂载点：按路径找最长的挂载前缀。 */
#define MP 10000     /* 挂载表容量 */
#define MP_PATH 64   /* 单个路径最长字符数（不含结尾 NUL） */
#define MP_BUCKET 32768
typedef struct { char path[MP_PATH + 1]; int len; int dev; } mpent_t;
typedef struct {
    mpent_t e[MP];
    int n;
    unsigned short bk[MP_BUCKET]; /* 冲突链：存项下标 + 1，0 表示空桶 */
} mpt_t;
void mp_init(mpt_t *t);
int  mp_add(mpt_t *t, const char *path, int dev);
int  mp_find(const mpt_t *t, const char *path);
