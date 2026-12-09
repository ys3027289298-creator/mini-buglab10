#include <stddef.h>
/* 目录缓存：按名字查节点号。 */
#define DN 16
typedef struct { char name[32]; int ino; int used; } dnent_t;
typedef struct { dnent_t e[DN]; } dnt_t;
void dn_init(dnt_t *t);
int  dn_add(dnt_t *t, const char *name, int ino);
int  dn_lookup(const dnt_t *t, const char *name);
