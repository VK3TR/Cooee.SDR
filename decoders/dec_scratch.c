/* dec_scratch.c — see dec_scratch.h. Weak references: a build without one of the decoders has an
 * empty area (address 0, size 0) rather than a link error. */
#include "dec_scratch.h"
#include <string.h>

#if defined(__arm__)
extern char _sovl_ftx[] __attribute__((weak)), _eovl_ftx[] __attribute__((weak));
extern char _sovl_wspr[] __attribute__((weak)), _eovl_wspr[] __attribute__((weak));
#else
extern char __start_dtcm_ovl_ftx[] __attribute__((weak)), __stop_dtcm_ovl_ftx[] __attribute__((weak));
extern char __start_dtcm_ovl_wspr[] __attribute__((weak)), __stop_dtcm_ovl_wspr[] __attribute__((weak));
#define _sovl_ftx  __start_dtcm_ovl_ftx
#define _eovl_ftx  __stop_dtcm_ovl_ftx
#define _sovl_wspr __start_dtcm_ovl_wspr
#define _eovl_wspr __stop_dtcm_ovl_wspr
#endif

void *dec_scratch_base(int which) { return which == DEC_SCRATCH_FTX ? (void *)_sovl_ftx : (void *)_sovl_wspr; }
size_t dec_scratch_size(int which)
{
    const char *s = which == DEC_SCRATCH_FTX ? _sovl_ftx : _sovl_wspr, *e = which == DEC_SCRATCH_FTX ? _eovl_ftx : _eovl_wspr;
    return s && e > s ? (size_t)(e - s) : 0;
}
void dec_scratch_clear(void)
{
    for (int k = DEC_SCRATCH_FTX; k <= DEC_SCRATCH_WSPR; ++k) {
        const size_t n = dec_scratch_size(k);
        if (n) memset(dec_scratch_base(k), 0, n);
    }
}
