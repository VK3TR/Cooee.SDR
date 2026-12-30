/* syscalls.c — minimal newlib hooks: heap in AXI-SRAM, stdout -> rtt log. */
#include <errno.h>
#include <reent.h>
#include <stdint.h>
#include "hal.h"
#include <stddef.h>
#include <sys/stat.h>
#include "rtt.h"

extern char _heap_start[], _heap_end[];
static char *s_brk = _heap_start;

void *_sbrk(ptrdiff_t inc)
{
    if (s_brk + inc > _heap_end || s_brk + inc < _heap_start) { errno = ENOMEM; return (void *)-1; }
    char *old = s_brk; s_brk += inc; return old;
}
unsigned long heap_unclaimed(void) { return (unsigned long)(_heap_end - s_brk); }

/* newlib-nano's malloc (nano-mallocr.c): each chunk starts with its size (header included), the
 * chunks lie end to end from __malloc_sbrk_start to the break, and the free ones are on
 * __malloc_free_list in address order. Console "heap": where FT8's ~328 KB could not be found. */
typedef struct nchunk { long size; struct nchunk *next; } nchunk_t;
extern nchunk_t *__malloc_free_list;
extern char *__malloc_sbrk_start;
void __malloc_lock(struct _reent *r);
void __malloc_unlock(struct _reent *r);
int heap_chunks(heap_chunk_t *out, int max)
{
    int n = 0;
    __malloc_lock(_REENT);
    char *p = __malloc_sbrk_start ? __malloc_sbrk_start : s_brk;
    const nchunk_t *f = __malloc_free_list;
    while (p < s_brk && n < max) {
        const long sz = ((const nchunk_t *)p)->size;
        if (sz <= 0 || p + sz > s_brk || (sz & 3)) { n = -1; break; }
        while (f && (char *)f < p) f = f->next;
        out[n].off = (uint32_t)(p - _heap_start); out[n].size = (uint32_t)sz; out[n].used = (char *)f != p;
        ++n; p += sz;
    }
    __malloc_unlock(_REENT);
    return n;
}

/* newlib-nano's malloc never grows the free chunk at the top of the heap: when nothing on the free
 * list fits, it claims a whole new piece above the break. So once the monitor, a scan or the wide
 * view had grown the heap and freed it, FT8's ~328 KB no longer fitted (on the radio, 2026-12-30:
 * 81,784 bytes free on top + 259,956 unclaimed, and "FT8 start failed (heap)": its 17 KB went into
 * the top chunk, its next block above the break, and the big one found no room). Giving the top
 * chunk back first puts the heap as it was at boot. */
unsigned long heap_trim(void)
{
    unsigned long got = 0;
    __malloc_lock(_REENT);
    nchunk_t **pp = &__malloc_free_list;
    while (*pp && (*pp)->next) pp = &(*pp)->next;
    nchunk_t *f = *pp;
    if (f && f->size > 0 && (char *)f + f->size == s_brk && (char *)f >= _heap_start) {
        *pp = NULL;                                  /* the last on the list (it is in address order) */
        got = (unsigned long)f->size;
        s_brk = (char *)f;
    }
    __malloc_unlock(_REENT);
    return got;
}
int _write(int fd, const char *buf, int len) { (void)fd; rtt_write(buf, (unsigned)len); return len; }
int _read(int fd, char *b, int n) { (void)fd; (void)b; (void)n; return 0; }
int _close(int fd) { (void)fd; return -1; }
int _lseek(int fd, int p, int d) { (void)fd; (void)p; (void)d; return 0; }
int _fstat(int fd, struct stat *st) { (void)fd; st->st_mode = S_IFCHR; return 0; }
int _isatty(int fd) { (void)fd; return 1; }
void _exit(int c) { (void)c; for (;;) {} }
int _kill(int p, int s) { (void)p; (void)s; return -1; }
int _getpid(void) { return 1; }
