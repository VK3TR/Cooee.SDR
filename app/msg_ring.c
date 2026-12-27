/* msg_ring.c — see msg_ring.h. The indexes are free-running byte counts (wrap at 2^32); the
 * producer publishes w with release order after the bytes, the consumer r after it ran a message. */
#include "msg_ring.h"
#include <string.h>

typedef struct { msg_ring_fn fn; uint32_t n; } hdr_t;      /* fn NULL: skip n bytes to the end */
/* every record is a whole number of headers (8 B on the M7, 16 on a 64-bit host), so the room left at
 * the end always holds a skip record, and each message starts 8-byte aligned */
#define HDR ((uint32_t)((sizeof(hdr_t) + 7u) & ~7u))

static uint32_t rec_bytes(uint32_t n) { return HDR + ((n + HDR - 1u) / HDR) * HDR; }

void msg_ring_init(msg_ring_t *q, void *buf, uint32_t size)
{
    /* a power of two: the byte counts wrap at 2^32, and count % size must not jump there */
    uint32_t p = HDR;
    while (p * 2u <= size && p * 2u != 0u) p *= 2u;
    q->buf = buf; q->size = buf && size >= 2u * HDR ? p : 0u;
    if (!q->size) q->buf = NULL;
    q->w = q->r = 0; q->lost = 0;
}

bool msg_ring_put(msg_ring_t *q, msg_ring_fn fn, const void *a, uint32_t na, const void *b, uint32_t nb)
{
    const uint32_t total = rec_bytes(na + nb);
    uint32_t w = q->w;
    const uint32_t r = __atomic_load_n(&q->r, __ATOMIC_ACQUIRE);
    if (!q->buf || !fn || total > q->size / 2u) { __atomic_add_fetch(&q->lost, 1u, __ATOMIC_RELAXED); return false; }
    uint32_t pos = w % q->size, room = q->size - pos;
    if (total > room) {                                    /* over the end: a skip record, then the start */
        if (q->size - (w - r) < room + total) { __atomic_add_fetch(&q->lost, 1u, __ATOMIC_RELAXED); return false; }
        hdr_t *s = (hdr_t *)(void *)(q->buf + pos);
        s->fn = NULL; s->n = room;
        w += room; pos = 0;
    } else if (q->size - (w - r) < total) { __atomic_add_fetch(&q->lost, 1u, __ATOMIC_RELAXED); return false; }
    hdr_t *h = (hdr_t *)(void *)(q->buf + pos);
    h->fn = fn; h->n = na + nb;
    uint8_t *p = q->buf + pos + HDR;
    if (na) memcpy(p, a, na);
    if (nb) memcpy(p + na, b, nb);
    __atomic_store_n(&q->w, w + total, __ATOMIC_RELEASE);
    return true;
}

int msg_ring_drain(msg_ring_t *q)
{
    if (!q->buf) return 0;
    int k = 0;
    uint32_t r = q->r;
    const uint32_t w = __atomic_load_n(&q->w, __ATOMIC_ACQUIRE);
    while (r != w) {
        hdr_t *h = (hdr_t *)(void *)(q->buf + r % q->size);
        if (!h->fn) r += h->n;
        else { h->fn(q->buf + r % q->size + HDR, h->n); r += rec_bytes(h->n); ++k; }
        __atomic_store_n(&q->r, r, __ATOMIC_RELEASE);
    }
    return k;
}

uint32_t msg_ring_take_lost(msg_ring_t *q) { return __atomic_exchange_n(&q->lost, 0u, __ATOMIC_RELAXED); }
