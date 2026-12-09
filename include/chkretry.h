#include <stddef.h>
/* 校验失败重试：读 max 次都坏才算坏。
 * bad    — 块永久坏（每次尝试校验都失败）
 * glitch — 瞬时故障剩余次数：接下来这么多次尝试失败，之后读即成功；
 *          用来模拟“第一次坏第二次好”的瞬时读错误。
 * 重试只是重读，不写、不改数据。 */
typedef struct { int tries; int max; int bad; int glitch; } cr_t;
void cr_init(cr_t *c, int max);
int  cr_read(cr_t *c);
int  cr_tries(const cr_t *c);
