#include <stddef.h>
/* 挂载点：按路径找最长的挂载前缀。 */
#define MP 8
typedef struct { char path[32]; int dev; int used; } mpent_t;
typedef struct { mpent_t e[MP]; } mpt_t;
void mp_init(mpt_t *t);
int  mp_add(mpt_t *t, const char *path, int dev);
int  mp_find(const mpt_t *t, const char *path);
