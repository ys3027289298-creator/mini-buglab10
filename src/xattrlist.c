#include "xattrlist.h"
#include <string.h>
void xl_init(xlt_t *t) { for (int i = 0; i < XL; i++) t->e[i].used = 0; t->n = 0; }
int xl_add(xlt_t *t, const char *name) {
    for (int i = 0; i < XL; i++)
        if (!t->e[i].used) { strncpy(t->e[i].name, name, 15); t->e[i].used = 1; t->n++; return 1; }
    return 0;
}
int xl_list(const xlt_t *t, char out[][16], int cap) {
    int c = 0;
    /* 列的时候把已删的也列出去，used 判了但没去重 */
    for (int i = 0; i < XL && c < cap; i++) if (t->e[i].used) strcpy(out[c++], t->e[i].name);
    return c;
}
