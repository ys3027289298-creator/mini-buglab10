#include <stddef.h>
/* IO 轮询：按就绪位取事件。
 * 边沿语义：描述符就绪一次只交付一次，交付时清除就绪位并退出就绪队列，
 * 因此取完之后不会再出现，就绪计数回到零。
 * 容量默认 IP（8），可由 ip_setcap 调整，上限 IP_MAX（65536）。
 * 就绪队列为环形数组，取一条是 O(1)，不随容量或已注册数增长。
 */
#ifndef IP
#define IP 8
#endif
#ifndef IP_MAX
#define IP_MAX 65536
#endif

#define IP_NIL (-1)

typedef struct {
    int fd;              /* 描述符 */
    unsigned char ready; /* 已就绪、尚未交付 */
    unsigned char used;  /* 槽位已注册 */
} ipent_t;

typedef struct {
    ipent_t e[IP_MAX];        /* 注册表 */
    int hidx[2 * IP_MAX];     /* fd -> 槽位+1 的开放寻址哈希表，0 为空 */
    int n;                    /* 已注册描述符数 */
    int limit;                /* 当前容量 */
    int ring[IP_MAX];         /* 就绪队列（环形），存槽位 */
    unsigned rh, rt;          /* 就绪队列读、写位置 */
    int nready;               /* 就绪计数 */
} ipt_t;

void ip_init(ipt_t *t);
int  ip_setcap(ipt_t *t, int limit);
int  ip_add(ipt_t *t, int fd);
int  ip_arm(ipt_t *t, int fd);
int  ip_poll(ipt_t *t, int *fds, int cap);
int  ip_ready_count(const ipt_t *t);
int  ip_is_ready(const ipt_t *t, int fd);
