/* dec_scratch.h — FT8/FT4 and WSPR never run at the same time, so their largest DTCM buffers
 * share one area: on the radio a linker OVERLAY (linker/STM32H743VITx_FLASH.ld) puts the two sets
 * at the same address, about 23 KB saved. start_decoder (app/main.c) calls dec_scratch_clear()
 * before any decoder starts, so each starts with these buffers zeroed, as after a power-on, even
 * though the other decoder wrote over them since.
 *
 * Rules for a buffer marked FTX_SCRATCH or WSPR_SCRATCH:
 *   - zero-initialised only (the radio's section is .bss-like: GCC refuses anything else);
 *   - used only while its decoder runs (no settings, no counters read by the main loop);
 *   - a cache flag or key for it is marked too, so zeroing makes the cache rebuild.
 * host/test_dec_scratch.c scribbles over both areas between decodes to check the rules hold.
 * On the host the sections are separate; their __start_/__stop_ symbols come from the linker. */
#ifndef DEC_SCRATCH_H
#define DEC_SCRATCH_H
#include <stddef.h>

#if defined(__arm__)
#define FTX_SCRATCH  __attribute__((section(".bss.dtcm_ovl_ftx")))
#define WSPR_SCRATCH __attribute__((section(".bss.dtcm_ovl_wspr")))
#else
#define FTX_SCRATCH  __attribute__((section("dtcm_ovl_ftx")))
#define WSPR_SCRATCH __attribute__((section("dtcm_ovl_wspr")))
#endif

enum { DEC_SCRATCH_FTX, DEC_SCRATCH_WSPR };
void   dec_scratch_clear(void);                 /* both areas to zero; no decoder may be running */
void  *dec_scratch_base(int which);             /* for tests */
size_t dec_scratch_size(int which);
#endif
