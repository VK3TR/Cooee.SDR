/* msg_ring.h — variable-length messages from one task to another (one producer, one consumer).
 *
 * The producer copies a message (one or two pieces of bytes) into the ring with the function that
 * will handle it; the consumer runs those functions on the copies, in order. Used by the stream task
 * (FreeRTOS port phase 4): the I/Q decoders' callbacks run there, and their results are handled in
 * the main loop, which owns the screen, the map, the clock and the log.
 *
 * Records are 8-byte aligned (a header, then the bytes); one that would cross the end of the buffer
 * is preceded by a skip record to the end. A message that does not fit is dropped and counted: the
 * producer never waits. Portable (no HAL): host/test_msg_ring.c tests it, threads included. */
#ifndef MSG_RING_H
#define MSG_RING_H
#include <stdbool.h>
#include <stdint.h>

typedef void (*msg_ring_fn)(void *msg, uint32_t len);   /* the message may be changed in place */

typedef struct {
    uint8_t *buf;                 /* 8-byte aligned; NULL: every put is dropped */
    uint32_t size;                /* rounded down to a power of two */
    uint32_t w, r;                /* byte counts: the producer writes w, the consumer r */
    uint32_t lost;                /* messages dropped (the producer's count) */
} msg_ring_t;

void msg_ring_init(msg_ring_t *q, void *buf, uint32_t size);   /* buf NULL: off */
/* the producer: a then b (b may be NULL with nb 0) as one message; false (and counted) when it does
 * not fit, the ring is off, or it is over half the ring */
bool msg_ring_put(msg_ring_t *q, msg_ring_fn fn, const void *a, uint32_t na, const void *b, uint32_t nb);
/* the consumer: run the messages in the ring; the number run */
int  msg_ring_drain(msg_ring_t *q);
uint32_t msg_ring_take_lost(msg_ring_t *q);                 /* dropped since the last call */

#endif
