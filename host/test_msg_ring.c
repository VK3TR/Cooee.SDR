/* test_msg_ring: app/msg_ring.c (the stream task's results to the main loop, FreeRTOS port phase 4) */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <pthread.h>
#include "msg_ring.h"

static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

/* ---- single thread: order, two pieces, alignment, wrap, full, too big ---- */
static uint8_t got[64][1200]; static uint32_t got_n[64]; static int ngot;
static void take(void *m, uint32_t n)
{
    CHECK(((uintptr_t)m & 7u) == 0, "message not 8-byte aligned");
    if (ngot < 64) { memcpy(got[ngot], m, n); got_n[ngot] = n; }
    ngot++;
}

static void single(void)
{
    static uint8_t buf[4096] __attribute__((aligned(16)));
    msg_ring_t q; msg_ring_init(&q, buf, sizeof buf);
    CHECK(q.size == 4096, "size %u", q.size);
    /* two pieces arrive as one message, in order */
    const char a[] = "line", k[] = "key";
    CHECK(msg_ring_put(&q, take, a, sizeof a, k, sizeof k), "put");
    CHECK(msg_ring_put(&q, take, "x", 2, NULL, 0), "put 2");
    ngot = 0;
    CHECK(msg_ring_drain(&q) == 2 && ngot == 2, "drained %d", ngot);
    CHECK(got_n[0] == 9 && !strcmp((char *)got[0], "line") && !strcmp((char *)got[0] + 5, "key"), "two pieces");
    CHECK(!strcmp((char *)got[1], "x"), "second");
    CHECK(msg_ring_drain(&q) == 0, "empty");
    /* a message over half the ring is dropped and counted */
    static uint8_t big[2100];
    CHECK(!msg_ring_put(&q, take, big, sizeof big, NULL, 0) && msg_ring_take_lost(&q) == 1, "too big");
    /* full: messages dropped, none half-written; the ring works again once drained */
    static uint8_t m[900];
    int put = 0;
    for (int i = 0; i < 10; ++i) { m[0] = (uint8_t)i; put += msg_ring_put(&q, take, m, sizeof m, NULL, 0); }
    CHECK(put >= 3 && put <= 4, "%d of 10 900-byte messages fit in 4 KB", put);
    CHECK(msg_ring_take_lost(&q) == (uint32_t)(10 - put), "lost count");
    ngot = 0; msg_ring_drain(&q);
    CHECK(ngot == put, "drained %d of %d", ngot, put);
    for (int i = 0; i < put && i < 64; ++i) CHECK(got[i][0] == i && got_n[i] == 900, "message %d intact", i);
    /* wrap: many messages of awkward sizes cross the end; each comes out whole and in order */
    uint32_t seq = 0, next = 0; int bad = 0;
    for (int round = 0; round < 20000; ++round) {
        const uint32_t n = 1u + (uint32_t)(round * 37 % 700);
        uint8_t msg[704];
        memcpy(msg, &seq, 4);
        for (uint32_t i = 4; i < n + 4; ++i) msg[i] = (uint8_t)(seq + i);
        if (msg_ring_put(&q, take, msg, n + 4, NULL, 0)) seq++;
        if (round % 3 == 2) {
            ngot = 0; const int k2 = msg_ring_drain(&q);
            for (int i = 0; i < k2 && i < 64; ++i) {
                uint32_t s; memcpy(&s, got[i], 4);
                if (s != next++) bad++;
                for (uint32_t j = 4; j < got_n[i]; ++j) if (got[i][j] != (uint8_t)(s + j)) { bad++; break; }
            }
        }
    }
    ngot = 0; msg_ring_drain(&q);
    CHECK(bad == 0, "%d messages out of order or damaged across the wrap", bad);
    /* off: no buffer */
    msg_ring_t z; msg_ring_init(&z, NULL, 0);
    CHECK(!msg_ring_put(&z, take, "a", 1, NULL, 0) && msg_ring_drain(&z) == 0 && msg_ring_take_lost(&z) == 1, "off");
    /* the counts wrap at 2^32 without a jump */
    msg_ring_init(&q, buf, sizeof buf);
    q.w = q.r = 0xFFFFF000u;
    int okw = 1;
    for (int i = 0; i < 100; ++i) {
        uint32_t v = (uint32_t)i;
        okw &= msg_ring_put(&q, take, &v, 4, NULL, 0);
        ngot = 0; msg_ring_drain(&q);
        uint32_t g; memcpy(&g, got[0], 4);
        okw &= ngot == 1 && g == v;
    }
    CHECK(okw, "through the 2^32 wrap");
}

/* ---- two threads: a producer and a consumer, as the stream task and the main loop ---- */
#define N_MSG 2000000u
static msg_ring_t tq;
static volatile int t_done;
static uint32_t t_next, t_bad, t_got;
static void t_take(void *m, uint32_t n)
{
    uint32_t s; memcpy(&s, m, 4);
    if (s < t_next) t_bad++;                               /* order: never backwards (drops skip ahead) */
    t_next = s + 1;
    const uint8_t *p = m;
    for (uint32_t j = 4; j < n; ++j) if (p[j] != (uint8_t)(s ^ j)) { t_bad++; break; }
    t_got++;
}
static void *producer(void *arg)
{
    (void)arg;
    uint8_t msg[300];
    for (uint32_t s = 0; s < N_MSG; ++s) {
        const uint32_t n = 4u + s % 290u;
        memcpy(msg, &s, 4);
        for (uint32_t j = 4; j < n; ++j) msg[j] = (uint8_t)(s ^ j);
        msg_ring_put(&tq, t_take, msg, n, NULL, 0);
    }
    __atomic_store_n(&t_done, 1, __ATOMIC_RELEASE);
    return NULL;
}
static void threads(void)
{
    static uint8_t buf[4096] __attribute__((aligned(16)));
    msg_ring_init(&tq, buf, sizeof buf);
    pthread_t th;
    pthread_create(&th, NULL, producer, NULL);
    while (!__atomic_load_n(&t_done, __ATOMIC_ACQUIRE)) msg_ring_drain(&tq);
    pthread_join(th, NULL);
    msg_ring_drain(&tq);
    const uint32_t lost = msg_ring_take_lost(&tq);
    CHECK(t_bad == 0, "%u messages damaged or out of order between threads", t_bad);
    CHECK(t_got + lost == N_MSG, "got %u + lost %u != %u", t_got, lost, N_MSG);
    printf("threads: %u messages, %u through, %u dropped (ring full)\n", N_MSG, t_got, lost);
}

int main(void)
{
    single();
    threads();
    printf("test_msg_ring: %s\n", fails ? "FAILED" : "all passed");
    return fails != 0;
}
