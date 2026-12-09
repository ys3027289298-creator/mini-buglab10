#include "dentcache.h"
#include <string.h>
void dn_init(dnt_t *t) { for (int i = 0; i < DN; i++) t->e[i].used = 0; }
int dn_add(dnt_t *t, const char *name, int ino) {
    for (int i = 0; i < DN; i++)
        if (!t->e[i].used) {
            /* 名字拷三十一字节，三十二字符没有终止 */
            strncpy(t->e[i].name, name, 31);
            t->e[i].ino = ino; t->e[i].used = 1;
            return 1;
        }
    return 0;
}
int dn_lookup(const dnt_t *t, const char *name) {
    for (int i = 0; i < DN; i++)
        if (t->e[i].used && !strcmp(t->e[i].name, name)) return t->e[i].ino;
    return -1;
}
