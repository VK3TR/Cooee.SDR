/* sim_rsp.c: an SDRplay RSP2 as the simulator's tuner, the portable core (see sim_rsp.h).
 * The SDRplay API itself is in sim_rsp_api.c. */
#include "sim_rsp.h"
#include <math.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#define RING 65536u                      /* frames (0.41 s); a power of two */

struct sim_rsp {
    const sim_rsp_ops_t *ops; void *ctx;
    sim_rsp_ant_t ant;
    pthread_mutex_t m;
    /* the tuner: one retune in flight at a time (two before a stream block could share one
     * rf_changed flag). want: where it should go; asked: the last sent; tuned: in the stream */
    uint32_t want, asked, tuned;
    bool inflight;
    uint32_t wait;                       /* frames dropped while waiting for rf_changed (the timeout) */
    double sent_at, retune_ms;           /* when the retune in flight was sent; the time retunes take (average) */
    size_t last_got;                     /* frames the receiver's last read had from the stream */
    uint32_t skip;                       /* frames still to drop after a retune */
    uint32_t home;                       /* the receiver's LO */
    /* the receiver's buffer: frames at the home LO, L = Q, R = I */
    int16_t ring[2 * RING]; uint32_t w, rd;
    bool primed;
    /* a hop: frames at hop_lo for a scan step or a wide segment */
    bool hop_on; uint32_t hop_lo; size_t hop_n, hop_have; int16_t *hop_buf; size_t hop_cap;
    uint32_t since_hop;                  /* receiver reads since the last hop call */
    /* gains as sent */
    int grdb, lna;
    bool overload, gone, failed;
    uint32_t underruns, dropped, overloads;
    char why[96];
};

/* ---- gains ---- */
int sim_rsp_grdb(int if_gain_db)
{
    const int g = 59 - if_gain_db;
    return g < 20 ? 20 : g > 59 ? 59 : g;
}

int sim_rsp_lna_state(uint32_t hz, bool hiz, float reduce_db)
{
    /* the RSP2 LNA states' gain reduction in dB (SDRplay API specification, gain reduction tables) */
    static const float am[] = { 0, 6, 12, 18, 37 };                    /* the Hi-Z (AM) port, below 60 MHz */
    static const float lo[] = { 0, 10, 15, 21, 24, 34, 39, 45, 64 };   /* to 420 MHz */
    static const float mid[] = { 0, 7, 10, 17, 22, 41 };               /* 420-1000 MHz */
    static const float hi[] = { 0, 5, 21, 15, 15, 32 };                /* 1000-2000 MHz */
    const float *t; int n;
    if (hiz && hz < 60000000u) { t = am; n = 5; }
    else if (hz < 420000000u) { t = lo; n = 9; }
    else if (hz < 1000000000u) { t = mid; n = 6; }
    else { t = hi; n = 6; }
    int best = 0;
    for (int i = 1; i < n; ++i) if (fabsf(t[i] - reduce_db) < fabsf(t[best] - reduce_db)) best = i;
    return best;
}

bool sim_rsp_parse_ant(const char *s, sim_rsp_ant_t *ant)
{
    if (!strcasecmp(s, "a")) *ant = SIM_RSP_ANT_A;
    else if (!strcasecmp(s, "b")) *ant = SIM_RSP_ANT_B;
    else if (!strcasecmp(s, "hiz") || !strcasecmp(s, "hi-z") || !strcasecmp(s, "z")) *ant = SIM_RSP_ANT_HIZ;
    else return false;
    return true;
}

/* ---- the core ---- */
sim_rsp_t *sim_rsp_core(const sim_rsp_ops_t *ops, void *ctx, sim_rsp_ant_t ant, uint32_t lo_hz)
{
    sim_rsp_t *r = calloc(1, sizeof *r);
    if (!r) return NULL;
    r->ops = ops; r->ctx = ctx; r->ant = ant;
    pthread_mutex_init(&r->m, NULL);
    r->want = r->asked = r->tuned = r->home = lo_hz;   /* the device was opened at lo_hz */
    r->grdb = r->lna = -1;
    r->since_hop = SIM_RSP_HOME_AFTER;      /* no hop yet */
    return r;
}

void sim_rsp_close(sim_rsp_t *r)
{
    if (!r) return;
    if (r->ops && r->ops->close) r->ops->close(r->ctx);
    pthread_mutex_destroy(&r->m);
    free(r->hop_buf);
    free(r);
}

/* the receiver's thread: send the wanted frequency when no retune is in flight (the stream says
 * when it is in effect) */
static double now_ms(void)
{
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}
static void kick(sim_rsp_t *r)
{
    pthread_mutex_lock(&r->m);
    if (r->inflight || r->want == r->asked || r->gone) { pthread_mutex_unlock(&r->m); return; }
    const uint32_t hz = r->asked = r->want;
    r->inflight = true; r->wait = 0; r->sent_at = now_ms();
    pthread_mutex_unlock(&r->m);
    if (!r->ops->set_freq(r->ctx, hz)) {
        pthread_mutex_lock(&r->m);
        r->failed = true; snprintf(r->why, sizeof r->why, "retune to %lu Hz failed", (unsigned long)hz);
        r->inflight = false; r->tuned = hz;  /* do not wait for it */
        pthread_mutex_unlock(&r->m);
    }
}
static void retune(sim_rsp_t *r, uint32_t hz)
{
    pthread_mutex_lock(&r->m);
    r->want = hz;
    pthread_mutex_unlock(&r->m);
    kick(r);
}
/* the stream thread: the retune in flight is in effect from now (the API said so, or it timed out) */
static void landed(sim_rsp_t *r)
{
    const double ms = now_ms() - r->sent_at;
    r->retune_ms = r->retune_ms > 0 ? 0.9 * r->retune_ms + 0.1 * ms : ms;
    r->inflight = false; r->tuned = r->asked; r->skip = SIM_RSP_SETTLE; r->rd = r->w; r->primed = false;
}

static uint32_t avail(const sim_rsp_t *r) { return r->w - r->rd; }

void sim_rsp_feed(sim_rsp_t *r, const int16_t *xi, const int16_t *xq, size_t n, bool rf_changed)
{
    pthread_mutex_lock(&r->m);
    if (r->inflight) {
        if (rf_changed) landed(r);
        else if ((r->wait += (uint32_t)n) >= SIM_RSP_RETUNE_TIMEOUT) landed(r);
        else { pthread_mutex_unlock(&r->m); return; }          /* still the old frequency, or between */
    }
    size_t i = 0;
    if (r->skip) { const size_t k = n < r->skip ? n : r->skip; r->skip -= (uint32_t)k; i = k; }
    if (r->hop_on && r->tuned == r->hop_lo)
        for (; i < n && r->hop_have < r->hop_n; ++i, ++r->hop_have) {
            r->hop_buf[2 * r->hop_have] = xq[i]; r->hop_buf[2 * r->hop_have + 1] = xi[i];
        }
    if (r->tuned == r->home)
        for (; i < n; ++i) {
            if (avail(r) >= RING) { r->rd++; r->dropped++; }      /* nobody reads: keep the newest */
            const uint32_t k = r->w++ & (RING - 1);
            r->ring[2 * k] = xq[i]; r->ring[2 * k + 1] = xi[i];
        }
    pthread_mutex_unlock(&r->m);
}

void sim_rsp_event_overload(sim_rsp_t *r, bool on)
{
    pthread_mutex_lock(&r->m);
    if (on && !r->overload) r->overloads++;
    r->overload = on;
    pthread_mutex_unlock(&r->m);
}
void sim_rsp_event_removed(sim_rsp_t *r)
{
    pthread_mutex_lock(&r->m);
    r->gone = true; snprintf(r->why, sizeof r->why, "the RSP was unplugged");
    pthread_mutex_unlock(&r->m);
}

void sim_rsp_tune(sim_rsp_t *r, uint32_t lo_hz)
{
    pthread_mutex_lock(&r->m);
    const bool hopping = r->since_hop < SIM_RSP_HOME_AFTER;
    r->home = lo_hz;
    pthread_mutex_unlock(&r->m);
    if (!hopping) retune(r, lo_hz);
}

void sim_rsp_gain(sim_rsp_t *r, int if_gain_db, float reduce_db, uint32_t hz)
{
    const int g = sim_rsp_grdb(if_gain_db);
    const int l = sim_rsp_lna_state(hz, r->ant == SIM_RSP_ANT_HIZ, reduce_db < 0 ? 0 : reduce_db);
    if (g == r->grdb && l == r->lna) return;
    r->grdb = g; r->lna = l;
    if (!r->ops->set_gain(r->ctx, g, l)) {
        pthread_mutex_lock(&r->m);
        r->failed = true; snprintf(r->why, sizeof r->why, "gain change failed");
        pthread_mutex_unlock(&r->m);
    }
}

static void copy_out(int16_t *d, const int16_t *s, size_t n2, float gain)
{
    if (gain == 1.0f) { memcpy(d, s, n2 * sizeof *d); return; }
    for (size_t i = 0; i < n2; ++i) {
        const float v = s[i] * gain;
        d[i] = (int16_t)(v > 32767.0f ? 32767 : v < -32768.0f ? -32768 : lrintf(v));
    }
}

size_t sim_rsp_read(sim_rsp_t *r, float gain, int16_t *lr, size_t frames)
{
    memset(lr, 0, 2 * frames * sizeof *lr);
    pthread_mutex_lock(&r->m);
    if (r->since_hop < SIM_RSP_HOME_AFTER) r->since_hop++;
    if (r->since_hop >= SIM_RSP_HOME_AFTER) r->hop_on = false;   /* a hop nobody came back for (the scan stopped) */
    const bool go_home = !r->hop_on && r->since_hop >= SIM_RSP_HOME_AFTER && r->want != r->home;
    const uint32_t home = r->home;
    size_t got = 0;
    if (r->tuned == r->home && !r->inflight && !r->hop_on) {
        if (avail(r) > SIM_RSP_HIGH) { r->dropped += avail(r) - SIM_RSP_PRIME; r->rd = r->w - SIM_RSP_PRIME; }
        if (!r->primed && avail(r) >= SIM_RSP_PRIME) r->primed = true;
        if (r->primed) {
            got = avail(r) < frames ? avail(r) : frames;
            for (size_t k = 0; k < got;) {                         /* the ring wraps: one or two pieces */
                const uint32_t at = r->rd & (RING - 1);
                size_t part = RING - at; if (part > got - k) part = got - k;
                copy_out(lr + 2 * k, r->ring + 2 * at, 2 * part, gain);
                r->rd += (uint32_t)part; k += part;
            }
            if (got < frames) { r->underruns++; r->primed = false; }
        }
    }
    r->last_got = got;
    pthread_mutex_unlock(&r->m);
    if (go_home) retune(r, home); else kick(r);
    return got;
}

bool sim_rsp_hop(sim_rsp_t *r, uint32_t lo_hz, float gain, int16_t *seg, size_t frames)
{
    pthread_mutex_lock(&r->m);
    r->since_hop = 0;
    if (r->hop_cap < frames) {
        int16_t *b = realloc(r->hop_buf, 2 * frames * sizeof *b);
        if (!b) { pthread_mutex_unlock(&r->m); return false; }
        r->hop_buf = b; r->hop_cap = frames;
    }
    if (!r->hop_on || r->hop_lo != lo_hz || r->hop_n != frames) {   /* a new hop */
        r->hop_on = true; r->hop_lo = lo_hz; r->hop_n = frames; r->hop_have = 0;
        pthread_mutex_unlock(&r->m);
        retune(r, lo_hz);
        return false;
    }
    if (r->hop_have < r->hop_n) {
        const bool dead = r->gone;
        pthread_mutex_unlock(&r->m);
        if (dead) { memset(seg, 0, 2 * frames * sizeof *seg); return true; }   /* nothing will come */
        kick(r);
        return false;
    }
    copy_out(seg, r->hop_buf, 2 * frames, gain);
    r->hop_on = false;
    pthread_mutex_unlock(&r->m);
    return true;
}

uint32_t sim_rsp_tuned(const sim_rsp_t *r) { return r->tuned; }
bool sim_rsp_waiting(sim_rsp_t *r, size_t frames)
{
    pthread_mutex_lock(&r->m);
    const bool streaming = r->tuned == r->home && !r->inflight && !r->hop_on && !r->gone;
    const bool w = streaming && avail(r) < (r->primed ? frames : SIM_RSP_PRIME);
    pthread_mutex_unlock(&r->m);
    return w;
}
bool sim_rsp_live(sim_rsp_t *r)
{
    pthread_mutex_lock(&r->m);
    const bool live = r->last_got > 0;
    pthread_mutex_unlock(&r->m);
    return live;
}
bool sim_rsp_ok(const sim_rsp_t *r) { return !r->gone && !r->failed; }

void sim_rsp_state(sim_rsp_t *r, char *out, size_t n)
{
    pthread_mutex_lock(&r->m);
    if (r->gone || r->failed) snprintf(out, n, "%s", r->why);
    else if (r->overload) snprintf(out, n, "overload");
    else snprintf(out, n, "%u kHz, %u ms buffered, retune %.0f ms", SIM_RSP_FS / 1000u, (unsigned)(avail(r) * 1000u / SIM_RSP_FS), r->retune_ms);
    pthread_mutex_unlock(&r->m);
}

void sim_rsp_counts(sim_rsp_t *r, uint32_t *underruns, uint32_t *dropped, uint32_t *overloads)
{
    pthread_mutex_lock(&r->m);
    *underruns = r->underruns; *dropped = r->dropped; *overloads = r->overloads;
    pthread_mutex_unlock(&r->m);
}
