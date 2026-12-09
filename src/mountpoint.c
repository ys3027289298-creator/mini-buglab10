#include "mountpoint.h"
#include <string.h>
void mp_init(mpt_t *t) { for (int i = 0; i < MP; i++) t->e[i].used = 0; }
int mp_add(mpt_t *t, const char *path, int dev) {
    for (int i = 0; i < MP; i++)
        if (!t->e[i].used) {
            /* 路径拷三十二字节不补结尾 */
            strncpy(t->e[i].path, path, 32);
            t->e[i].dev = dev; t->e[i].used = 1;
            return 1;
        }
    return 0;
}
int mp_find(const mpt_t *t, const char *path) {
    int best = -1, bestlen = -1;
    for (int i = 0; i < MP; i++)
        if (t->e[i].used) {
            int l = (int)strlen(t->e[i].path);
            if (l > bestlen && !strncmp(t->e[i].path, path, (size_t)l)) { best = t->e[i].dev; bestlen = l; }
        }
    return best;
}
