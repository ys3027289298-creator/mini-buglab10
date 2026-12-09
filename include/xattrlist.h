#include <stddef.h>
/* 属性列表：列出全部属性名。 */
#define XL 8
typedef struct { char name[16]; int used; } xlent_t;
typedef struct { xlent_t e[XL]; int n; } xlt_t;
void xl_init(xlt_t *t);
int  xl_add(xlt_t *t, const char *name);
int  xl_list(const xlt_t *t, char out[][16], int cap);
