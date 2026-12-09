#include <stddef.h>
/* IO 轮询：按就绪位取事件。 */
#define IP 8
typedef struct { int fd; unsigned ready; int used; } ipent_t;
typedef struct { ipent_t e[IP]; int n; } ipt_t;
void ip_init(ipt_t *t);
int  ip_add(ipt_t *t, int fd);
int  ip_poll(ipt_t *t, int *fds, int cap);
