#include <stddef.h>
/* 校验失败重试：读三次都坏才算坏。 */
typedef struct { int tries; int max; int bad; } cr_t;
void cr_init(cr_t *c, int max);
int  cr_read(cr_t *c);
int  cr_tries(const cr_t *c);
