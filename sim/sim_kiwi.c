/* sim_kiwi.c: a KiwiSDR as the simulator's tuner (see sim_kiwi.h). */
#include "sim_kiwi.h"
#include <errno.h>
#include <stdarg.h>
#include <math.h>
#include <netdb.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#define OUT_FS    160000.0
#define RING      (1u << 16)            /* input frames buffered: 5.5 s at 12 kHz */
#define TARGET_S  0.4                   /* buffered, seconds */
#define HALF_TAPS 16
#define TABLE     256
#define CLIENT_NAME "cooee-sim"         /* what the Kiwi's user list shows */

struct sim_kiwi {
    int fd;
    pthread_t th; bool th_ok;
    pthread_mutex_t mu, tx;              /* mu: the ring and the state; tx: socket writes */
    float ring[2 * RING];                /* I, Q (+-1.0) */
    uint64_t w;                          /* frames written */
    double pos;                          /* read position, input frames */
    bool primed;                         /* TARGET_S buffered once since the last flush */
    double rate;                         /* the Kiwi's sample rate (MSG sample_rate) */
    uint32_t centre;                     /* Hz (0: not tuned yet) */
    int gain_db;
    float rssi;
    bool closing, dead;
    char why[96];
    float h[2 * HALF_TAPS * TABLE + 1];  /* the interpolation filter (built for the rate) */
    double h_rate;
    uint32_t rng;
};

/* ---- WebSocket framing (RFC 6455): the client masks what it sends ---- */
static bool send_all(int fd, const void *p, size_t n)
{
    const uint8_t *b = p;
    while (n) {
        const ssize_t k = send(fd, b, n, MSG_NOSIGNAL);
        if (k <= 0) { if (k < 0 && errno == EINTR) continue; return false; }
        b += k; n -= (size_t)k;
    }
    return true;
}
static bool ws_send(sim_kiwi_t *k, int opcode, const void *data, size_t n)
{
    uint8_t hdr[14]; size_t h = 0;
    hdr[h++] = (uint8_t)(0x80 | opcode);
    if (n < 126) hdr[h++] = (uint8_t)(0x80 | n);
    else { hdr[h++] = 0x80 | 126; hdr[h++] = (uint8_t)(n >> 8); hdr[h++] = (uint8_t)n; }
    uint8_t mask[4];
    for (int i = 0; i < 4; ++i) { k->rng = k->rng * 1664525u + 1013904223u; mask[i] = (uint8_t)(k->rng >> 24); }
    memcpy(hdr + h, mask, 4); h += 4;
    uint8_t *buf = malloc(h + n);
    if (!buf) return false;
    memcpy(buf, hdr, h);
    for (size_t i = 0; i < n; ++i) buf[h + i] = ((const uint8_t *)data)[i] ^ mask[i & 3];
    pthread_mutex_lock(&k->tx);
    const bool ok = send_all(k->fd, buf, h + n);
    pthread_mutex_unlock(&k->tx);
    free(buf);
    return ok;
}
static bool ws_text(sim_kiwi_t *k, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
static bool ws_text(sim_kiwi_t *k, const char *fmt, ...)
{
    char b[256];
    va_list ap; va_start(ap, fmt); vsnprintf(b, sizeof b, fmt, ap); va_end(ap);
    return ws_send(k, 1, b, strlen(b));
}
static bool recv_all(int fd, void *p, size_t n)
{
    uint8_t *b = p;
    while (n) {
        const ssize_t k = recv(fd, b, n, 0);
        if (k <= 0) { if (k < 0 && errno == EINTR) continue; return false; }
        b += k; n -= (size_t)k;
    }
    return true;
}
/* one message (fragments joined): its opcode, or -1 when the connection has gone */
static int ws_recv(sim_kiwi_t *k, uint8_t **msg, size_t *len)
{
    size_t cap = 0, n = 0; uint8_t *buf = NULL; int op = -1;
    for (;;) {
        uint8_t h[2];
        if (!recv_all(k->fd, h, 2)) break;
        uint64_t l = h[1] & 0x7f;
        if (l == 126) { uint8_t e[2]; if (!recv_all(k->fd, e, 2)) break; l = (uint64_t)e[0] << 8 | e[1]; }
        else if (l == 127) { uint8_t e[8]; if (!recv_all(k->fd, e, 8)) break; l = 0; for (int i = 0; i < 8; ++i) l = l << 8 | e[i]; }
        uint8_t mask[4] = { 0 };
        const bool masked = h[1] & 0x80;
        if (masked && !recv_all(k->fd, mask, 4)) break;
        if (l > (1u << 22)) break;                                      /* not from a Kiwi */
        const int fop = h[0] & 0x0f;
        if (fop >= 8) {                                                 /* control: answer a ping, stop at a close */
            uint8_t c[128];
            if (l > sizeof c || !recv_all(k->fd, c, (size_t)l)) break;
            if (fop == 9) ws_send(k, 10, c, (size_t)l);
            if (fop == 8) break;
            continue;
        }
        if (fop) op = fop;
        if (n + l > cap) { cap = n + (size_t)l + 1024; uint8_t *nb = realloc(buf, cap); if (!nb) break; buf = nb; }
        if (!recv_all(k->fd, buf + n, (size_t)l)) break;
        if (masked) for (size_t i = 0; i < l; ++i) buf[n + i] ^= mask[i & 3];
        n += (size_t)l;
        if (h[0] & 0x80) { *msg = buf; *len = n; return op; }
    }
    free(buf);
    return -1;
}

/* ---- the stream ---- */
static void set_dead(sim_kiwi_t *k, const char *why)
{
    pthread_mutex_lock(&k->mu);
    if (!k->dead) { k->dead = true; snprintf(k->why, sizeof k->why, "%s", why); }
    pthread_mutex_unlock(&k->mu);
}
static void send_mod(sim_kiwi_t *k)
{
    if (!k->centre) return;                                             /* not tuned yet: sim_kiwi_tune() sends it */
    const int half = (int)(k->rate * 0.49);
    ws_text(k, "SET mod=iq low_cut=%d high_cut=%d freq=%.3f", -half, half, k->centre / 1000.0);
}

static void on_msg(sim_kiwi_t *k, char *body)
{
    for (char *save = NULL, *p = strtok_r(body, " ", &save); p; p = strtok_r(NULL, " ", &save)) {
        char *eq = strchr(p, '=');
        if (!eq) continue;
        *eq = 0; const char *v = eq + 1;
        if (!strcmp(p, "audio_rate")) ws_text(k, "SET AR OK in=%d out=48000", atoi(v));
        else if (!strcmp(p, "sample_rate")) {
            pthread_mutex_lock(&k->mu);
            k->rate = atof(v);
            pthread_mutex_unlock(&k->mu);
            send_mod(k);
            if (k->gain_db < 0) ws_text(k, "SET agc=1 hang=0 thresh=-100 slope=6 decay=1000 manGain=50");
            else ws_text(k, "SET agc=0 hang=0 thresh=-100 slope=6 decay=1000 manGain=%d", k->gain_db);
            ws_text(k, "SET compression=0");
            ws_text(k, "SET squelch=0 max=0");
            ws_text(k, "SET genattn=0");
            ws_text(k, "SET gen=0 mix=-1");
            ws_text(k, "SET ident_user=%s", CLIENT_NAME);
        }
        else if (!strcmp(p, "badp") && !strcmp(v, "1")) set_dead(k, "the Kiwi refused the password");
        else if (!strcmp(p, "too_busy")) set_dead(k, "the Kiwi is busy (all its channels are in use)");
        else if (!strcmp(p, "down")) set_dead(k, "the Kiwi is down");
        else if (!strcmp(p, "inactivity_timeout_msg") || !strcmp(p, "kick")) set_dead(k, "the Kiwi ended the session");
    }
}

/* SND: flags (1), sequence (4, little-endian), S-meter (2, big-endian, 0.1 dB + 127 dBm);
 * IQ mode: the GPS time (10); then I, Q pairs, 16-bit big-endian */
static void on_snd(sim_kiwi_t *k, const uint8_t *b, size_t n)
{
    if (n < 7 + 10) return;
    const uint16_t sm = (uint16_t)(b[5] << 8 | b[6]);
    const uint8_t *d = b + 17;
    const size_t frames = (n - 17) / 4;
    pthread_mutex_lock(&k->mu);
    k->rssi = 0.1f * sm - 127.0f;
    for (size_t i = 0; i < frames; ++i) {
        const int16_t vi = (int16_t)(d[4 * i] << 8 | d[4 * i + 1]), vq = (int16_t)(d[4 * i + 2] << 8 | d[4 * i + 3]);
        float *r = &k->ring[2 * (k->w % RING)];
        r[0] = vi / 32768.0f; r[1] = vq / 32768.0f;
        k->w++;
    }
    pthread_mutex_unlock(&k->mu);
}

static void *rx_thread(void *arg)
{
    sim_kiwi_t *k = arg;
    struct timespec last_ka; clock_gettime(CLOCK_MONOTONIC, &last_ka);
    while (!k->closing) {
        struct pollfd p = { k->fd, POLLIN, 0 };
        const int r = poll(&p, 1, 1000);
        struct timespec now; clock_gettime(CLOCK_MONOTONIC, &now);
        if (now.tv_sec - last_ka.tv_sec >= 5) { ws_text(k, "SET keepalive"); last_ka = now; }
        if (r <= 0) continue;
        uint8_t *m = NULL; size_t n = 0;
        const int op = ws_recv(k, &m, &n);
        if (op < 0) { if (!k->closing) set_dead(k, "the Kiwi closed the connection"); break; }
        if (n >= 3 && !memcmp(m, "MSG", 3)) {
            char *t = malloc(n - 2);
            if (t) { memcpy(t, m + 3, n - 3); t[n - 3] = 0; on_msg(k, t); free(t); }
        } else if (n >= 3 && !memcmp(m, "SND", 3)) on_snd(k, m + 3, n - 3);
        free(m);
    }
    return NULL;
}

static int dial(const char *host, int port, char *err, size_t errlen)
{
    char ps[8]; snprintf(ps, sizeof ps, "%d", port);
    struct addrinfo hints = { .ai_socktype = SOCK_STREAM }, *res = NULL;
    const int g = getaddrinfo(host, ps, &hints, &res);
    if (g) { snprintf(err, errlen, "%s: %s", host, gai_strerror(g)); return -1; }
    int fd = -1;
    for (struct addrinfo *a = res; a; a = a->ai_next) {
        fd = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
        if (fd < 0) continue;
        struct timeval tv = { 5, 0 };
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
        setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
        if (connect(fd, a->ai_addr, a->ai_addrlen) == 0) break;
        close(fd); fd = -1;
    }
    freeaddrinfo(res);
    if (fd < 0) snprintf(err, errlen, "cannot connect to %s port %d", host, port);
    return fd;
}

/* the HTTP upgrade; true on "101" */
static bool upgrade(sim_kiwi_t *k, const char *host, int port, const char *path)
{
    static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    uint8_t nonce[18]; char key[25];
    for (int i = 0; i < 16; ++i) { k->rng = k->rng * 1664525u + 1013904223u; nonce[i] = (uint8_t)(k->rng >> 24); }
    nonce[16] = nonce[17] = 0;
    for (int i = 0, o = 0; i < 18; i += 3) {
        const uint32_t v = (uint32_t)nonce[i] << 16 | (uint32_t)nonce[i + 1] << 8 | nonce[i + 2];
        for (int j = 0; j < 4 && o < 24; ++j) key[o++] = B64[(v >> (18 - 6 * j)) & 63];
    }
    key[22] = key[23] = '='; key[24] = 0;
    char req[512];
    const int n = snprintf(req, sizeof req,
        "GET %s HTTP/1.1\r\nHost: %s:%d\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
        "Sec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\nUser-Agent: " CLIENT_NAME "\r\n\r\n", path, host, port, key);
    if (!send_all(k->fd, req, (size_t)n)) return false;
    char resp[2048]; size_t got = 0;
    while (got + 1 < sizeof resp) {                                     /* the headers, byte by byte to their end */
        if (recv(k->fd, resp + got, 1, 0) != 1) return false;
        got++; resp[got] = 0;
        if (got >= 4 && !memcmp(resp + got - 4, "\r\n\r\n", 4)) break;
    }
    return !strncmp(resp, "HTTP/1.1 101", 12) || !strncmp(resp, "HTTP/1.0 101", 12);
}

sim_kiwi_t *sim_kiwi_open(const char *host, int port, const char *password, int gain_db, char *err, size_t errlen)
{
    sim_kiwi_t *k = calloc(1, sizeof *k);
    if (!k) { snprintf(err, errlen, "out of memory"); return NULL; }
    pthread_mutex_init(&k->mu, NULL); pthread_mutex_init(&k->tx, NULL);
    k->rng = (uint32_t)time(NULL) ^ (uint32_t)getpid() * 2654435761u;
    k->gain_db = gain_db; k->rssi = -127.0f;
    const char *const PATHS[2] = { "/%lld/SND", "/kiwi/%lld/SND" };     /* older and newer Kiwis */
    bool up = false;
    for (int i = 0; i < 2 && !up; ++i) {
        k->fd = dial(host, port, err, errlen);
        if (k->fd < 0) { free(k); return NULL; }
        char path[64]; snprintf(path, sizeof path, PATHS[i], (long long)time(NULL));
        up = upgrade(k, host, port, path);
        if (!up) close(k->fd);
    }
    if (!up) { snprintf(err, errlen, "%s:%d did not answer as a KiwiSDR (no WebSocket)", host, port); free(k); return NULL; }
    struct timeval tv = { 0, 0 };                                       /* the thread polls; no timeout on reads now */
    setsockopt(k->fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    ws_text(k, "SET auth t=kiwi p=%s", password ? password : "");
    k->th_ok = pthread_create(&k->th, NULL, rx_thread, k) == 0;
    if (!k->th_ok) { close(k->fd); free(k); snprintf(err, errlen, "no thread"); return NULL; }
    return k;
}

void sim_kiwi_close(sim_kiwi_t *k)
{
    if (!k) return;
    k->closing = true;
    shutdown(k->fd, SHUT_RDWR);
    if (k->th_ok) pthread_join(k->th, NULL);
    close(k->fd);
    free(k);
}

void sim_kiwi_tune(sim_kiwi_t *k, uint32_t centre_hz)
{
    pthread_mutex_lock(&k->mu);
    const bool moved = centre_hz != k->centre;
    k->centre = centre_hz;
    if (moved) { k->pos = (double)k->w; k->primed = false; }            /* the old frequency's samples go */
    const bool known = k->rate > 0;
    pthread_mutex_unlock(&k->mu);
    if (moved && known) send_mod(k);
}
uint32_t sim_kiwi_centre(const sim_kiwi_t *k) { return k->centre; }
float sim_kiwi_half_bw(const sim_kiwi_t *k) { return (float)(k->rate * 0.49); }
float sim_kiwi_rssi_dbm(const sim_kiwi_t *k) { return k->rssi; }
double sim_kiwi_rate(const sim_kiwi_t *k) { return k->rate; }
bool sim_kiwi_ok(const sim_kiwi_t *k) { return !k->dead; }

void sim_kiwi_state(sim_kiwi_t *k, char *out, size_t n)
{
    pthread_mutex_lock(&k->mu);
    if (k->dead) snprintf(out, n, "%s", k->why);
    else if (k->rate <= 0) snprintf(out, n, "connecting");
    else snprintf(out, n, "%.0f Hz, %.2f s buffered", k->rate, ((double)k->w - k->pos) / k->rate);
    pthread_mutex_unlock(&k->mu);
}

static void build_filter(sim_kiwi_t *k)
{
    const double cut = 0.45;                                            /* cycles per input sample (input < 160 kHz) */
    for (int i = 0; i <= 2 * HALF_TAPS * TABLE; ++i) {
        const double x = (double)i / TABLE - HALF_TAPS;
        const double s = fabs(x) < 1e-9 ? 2 * cut : sin(2 * M_PI * cut * x) / (M_PI * x);
        const double w = 0.42 + 0.5 * cos(M_PI * x / HALF_TAPS) + 0.08 * cos(2 * M_PI * x / HALF_TAPS);
        k->h[i] = (float)(s * w);
    }
    k->h_rate = k->rate;
}

size_t sim_kiwi_read(sim_kiwi_t *k, float gain, int16_t *lr, size_t frames)
{
    pthread_mutex_lock(&k->mu);
    size_t got = 0;
    const double rate = k->rate;
    if (rate > 0 && k->h_rate != rate) build_filter(k);
    double avail = (double)k->w - k->pos;
    if (rate > 0 && avail > RING - 2 * HALF_TAPS) { k->pos = (double)k->w - TARGET_S * rate; avail = TARGET_S * rate; }   /* fell behind */
    if (rate > 0 && !k->primed && avail >= TARGET_S * rate) k->primed = true;
    /* the step: input frames per output frame, nudged to hold TARGET_S buffered */
    const double err = rate > 0 ? (avail - TARGET_S * rate) / (TARGET_S * rate) : 0;
    const double step = rate / OUT_FS * (1.0 + fmax(-0.005, fmin(0.005, 0.005 * err)));
    for (size_t i = 0; i < frames; ++i) {
        float vi = 0, vq = 0;
        if (k->primed && (double)k->w - k->pos > HALF_TAPS + 1) {
            const double c = k->pos;
            const long c0 = (long)floor(c);
            float si = 0, sq = 0;
            for (long j = c0 - HALF_TAPS + 1; j <= c0 + HALF_TAPS; ++j) {
                const double ti = ((double)j - c + HALF_TAPS) * TABLE;
                const long t0 = (long)ti;
                if (t0 < 0 || t0 >= 2L * HALF_TAPS * TABLE) continue;
                const float hv = k->h[t0] + (float)(ti - t0) * (k->h[t0 + 1] - k->h[t0]);
                const float *r = &k->ring[2 * ((uint64_t)j % RING)];
                si += hv * r[0]; sq += hv * r[1];
            }
            vi = si; vq = sq;
            k->pos += step;
            got++;
        } else if (k->primed) k->primed = false;                         /* ran dry: wait for TARGET_S again */
        /* a little noise everywhere (about -100 dBFS), so the panorama outside the Kiwi's band is not blank */
        k->rng = k->rng * 1664525u + 1013904223u;
        const float d1 = ((float)(k->rng >> 16) / 65536.0f - 0.5f) * 2e-5f;
        k->rng = k->rng * 1664525u + 1013904223u;
        const float d2 = ((float)(k->rng >> 16) / 65536.0f - 0.5f) * 2e-5f;
        const float ci = fmaxf(-1.0f, fminf(1.0f, vi * gain + d1)), cq = fmaxf(-1.0f, fminf(1.0f, vq * gain + d2));
        lr[2 * i] = (int16_t)lrintf(cq * 32767.0f);                      /* L = Q */
        lr[2 * i + 1] = (int16_t)lrintf(ci * 32767.0f);                  /* R = I */
    }
    pthread_mutex_unlock(&k->mu);
    return got;
}

bool sim_kiwi_parse(const char *spec, char *host, size_t hn, int *port)
{
    const char *p = strstr(spec, "://");
    p = p ? p + 3 : spec;
    size_t n = strcspn(p, ":/");
    if (n == 0 || n >= hn) return false;
    memcpy(host, p, n); host[n] = 0;
    *port = p[n] == ':' ? atoi(p + n + 1) : 8073;
    return *port > 0 && *port < 65536;
}
