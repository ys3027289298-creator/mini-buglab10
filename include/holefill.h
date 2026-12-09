#include <stddef.h>
/* 空洞填充：读空洞时按页补零。 */
#define HF 8
typedef struct { long off; long len; int filled; } hfent_t;
typedef struct { hfent_t e[HF]; int n; } hft_t;
void hf_init(hft_t *t);
int  hf_add(hft_t *t, long off, long len);
int  hf_fill(hft_t *t, long off, long len);
