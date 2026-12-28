/* test_sim_kiwi.c: the simulator's KiwiSDR client (sim/sim_kiwi.c) against a stand-in Kiwi on
 * 127.0.0.1. The stand-in speaks what a KiwiSDR sends (the WebSocket upgrade, "MSG" with the
 * rates, "SND" frames of big-endian I/Q with the S-meter) and records what the client asks for.
 * The client must log in, ask for IQ at the right frequency, follow a retune, show the Kiwi's
 * S-meter, and turn a tone 1 kHz above the Kiwi's centre into a tone 1 kHz above the LO at
 * 160 kHz (not below it: I and Q the right way round). */
#include "sim_kiwi.h"
#include <arpa/inet.h>
#include <math.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

static int fails;
#define CHECK(c, ...) do { if (!(c)) { printf("FAIL: " __VA_ARGS__); printf("\n"); fails++; } } while (0)

/* ---- the stand-in Kiwi ---- */
static int s_lfd, s_port;
static char s_said[4096];                       /* the client's text messages, one per line */
static pthread_mutex_t s_mu = PTHREAD_MUTEX_INITIALIZER;
static volatile bool s_stop;

static void ws_out(int fd, int op, const void *d, size_t n)   /* a server frame: not masked */
{
    uint8_t h[4]; size_t hn = 0;
    h[hn++] = (uint8_t)(0x80 | op);
    if (n < 126) h[hn++] = (uint8_t)n; else { h[hn++] = 126; h[hn++] = (uint8_t)(n >> 8); h[hn++] = (uint8_t)n; }
    if (send(fd, h, hn, MSG_NOSIGNAL) < 0 || send(fd, d, n, MSG_NOSIGNAL) < 0) s_stop = true;
}
static bool rd(int fd, void *p, size_t n) { uint8_t *b = p; while (n) { ssize_t k = recv(fd, b, n, 0); if (k <= 0) return false; b += k; n -= (size_t)k; } return true; }
/* one client frame (masked text): appended to s_said */
static bool ws_in(int fd)
{
    uint8_t h[2], m[4], d[512];
    if (!rd(fd, h, 2)) return false;
    size_t n = h[1] & 0x7f;
    if (n == 126) { uint8_t e[2]; if (!rd(fd, e, 2)) return false; n = (size_t)e[0] << 8 | e[1]; }
    if (!(h[1] & 0x80) || n >= sizeof d || !rd(fd, m, 4) || !rd(fd, d, n)) return false;
    for (size_t i = 0; i < n; ++i) d[i] ^= m[i & 3];
    d[n] = 0;
    pthread_mutex_lock(&s_mu);
    if (strlen(s_said) + n + 2 < sizeof s_said) { strcat(s_said, (char *)d); strcat(s_said, "\n"); }
    pthread_mutex_unlock(&s_mu);
    return true;
}
static bool said(const char *t) { pthread_mutex_lock(&s_mu); bool r = strstr(s_said, t) != NULL; pthread_mutex_unlock(&s_mu); return r; }

static void *kiwi(void *arg)
{
    (void)arg;
    const int fd = accept(s_lfd, NULL, NULL);
    if (fd < 0) return NULL;
    char req[2048]; size_t got = 0;
    while (got + 1 < sizeof req && recv(fd, req + got, 1, 0) == 1) { got++; req[got] = 0; if (got >= 4 && !memcmp(req + got - 4, "\r\n\r\n", 4)) break; }
    pthread_mutex_lock(&s_mu); snprintf(s_said + strlen(s_said), sizeof s_said - strlen(s_said), "%.200s\n", req); pthread_mutex_unlock(&s_mu);
    static const char ok[] = "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: x\r\n\r\n";
    send(fd, ok, sizeof ok - 1, MSG_NOSIGNAL);
    bool rates = false;
    uint32_t seq = 0; double ph = 0;
    struct timespec t0; clock_gettime(CLOCK_MONOTONIC, &t0);
    long sent = 0;                               /* frames sent */
    while (!s_stop) {
        struct pollfd p = { fd, POLLIN, 0 };
        if (poll(&p, 1, 5) > 0 && !ws_in(fd)) break;
        if (!rates && said("SET auth")) {
            ws_out(fd, 1, "MSG version_maj=1 version_min=700", 33);
            ws_out(fd, 1, "MSG audio_rate=12000", 20);
            ws_out(fd, 1, "MSG sample_rate=12000.000", 25);
            rates = true;
        }
        if (!rates || !said("SET mod=iq")) continue;
        /* real time: 12000 frames a second, 512 to a frame, a tone 1 kHz above the centre, S-meter -73 dBm */
        struct timespec now; clock_gettime(CLOCK_MONOTONIC, &now);
        const double el = (double)(now.tv_sec - t0.tv_sec) + (now.tv_nsec - t0.tv_nsec) * 1e-9;
        while (sent < (long)(el * 12000.0) + 512) {
            uint8_t b[3 + 7 + 10 + 512 * 4];
            memcpy(b, "SND", 3);
            b[3] = 0; memcpy(b + 4, &seq, 4); seq++;
            const uint16_t sm = (uint16_t)((-73.0 + 127.0) * 10.0);
            b[8] = (uint8_t)(sm >> 8); b[9] = (uint8_t)sm;
            memset(b + 10, 0, 10);
            for (int i = 0; i < 512; ++i) {
                const int16_t vi = (int16_t)lrint(8000.0 * cos(ph)), vq = (int16_t)lrint(8000.0 * sin(ph));
                ph += 2 * M_PI * 1000.0 / 12000.0;
                uint8_t *q = b + 20 + 4 * i;
                q[0] = (uint8_t)((uint16_t)vi >> 8); q[1] = (uint8_t)vi; q[2] = (uint8_t)((uint16_t)vq >> 8); q[3] = (uint8_t)vq;
            }
            ws_out(fd, 2, b, sizeof b);
            sent += 512;
        }
    }
    close(fd);
    return NULL;
}

/* power of the complex tone at f Hz (160 kHz samples: L = Q, R = I), dB */
static double tone_db(const int16_t *lr, size_t n, double f)
{
    double re = 0, im = 0;
    for (size_t k = 0; k < n; ++k) {
        const double a = -2 * M_PI * f * (double)k / 160000.0, i = lr[2 * k + 1], q = lr[2 * k];
        re += i * cos(a) - q * sin(a); im += i * sin(a) + q * cos(a);
    }
    return 10 * log10((re * re + im * im) / ((double)n * n) + 1e-12);
}

int main(void)
{
    char host[64]; int port;
    CHECK(sim_kiwi_parse("http://kiwi.example.net:8074/", host, sizeof host, &port) && !strcmp(host, "kiwi.example.net") && port == 8074,
          "parse a URL: %s %d", host, port);
    CHECK(sim_kiwi_parse("kiwi.example.net", host, sizeof host, &port) && port == 8073, "parse a bare host: port %d", port);

    s_lfd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in a = { .sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK) };
    socklen_t al = sizeof a;
    if (bind(s_lfd, (struct sockaddr *)&a, sizeof a) || listen(s_lfd, 1) || getsockname(s_lfd, (struct sockaddr *)&a, &al)) { perror("socket"); return 2; }
    s_port = ntohs(a.sin_port);
    pthread_t th; pthread_create(&th, NULL, kiwi, NULL);

    char err[200];
    sim_kiwi_t *k = sim_kiwi_open("127.0.0.1", s_port, "secret", -1, err, sizeof err);
    CHECK(k != NULL, "connect: %s", err);
    if (!k) return 1;
    sim_kiwi_tune(k, 7074000);
    /* read as the receiver does: 2048 frames every 12.8 ms, for 1.5 s */
    static int16_t out[2 * 2048 * 120];
    size_t total = 0, from_stream = 0;
    for (int b = 0; b < 117; ++b) {
        from_stream += sim_kiwi_read(k, 1.0f, out + 2 * total, 2048);
        total += 2048;
        usleep(12800);
    }
    CHECK(said("GET /") && said("/SND HTTP/1.1") && said("Upgrade: websocket"), "WebSocket upgrade to /<time>/SND");
    CHECK(said("SET auth t=kiwi p=secret"), "login with the password");
    CHECK(said("SET AR OK in=12000"), "audio rate acknowledged");
    CHECK(said("SET mod=iq low_cut=-5880 high_cut=5880 freq=7074.000"), "IQ at 7074 kHz, +-5.88 kHz");
    CHECK(said("SET ident_user=cooee-sim"), "a generic name, nothing about the user");
    CHECK(fabs(sim_kiwi_rate(k) - 12000.0) < 0.01, "rate %.3f", sim_kiwi_rate(k));
    CHECK(fabsf(sim_kiwi_rssi_dbm(k) + 73.0f) < 0.05f, "S-meter %.1f dBm", sim_kiwi_rssi_dbm(k));
    CHECK(from_stream > 100000, "%zu of %zu frames from the stream (0.4 s held back first)", from_stream, total);
    /* the last 0.5 s: the tone at +1 kHz, nothing at -1 kHz */
    const int16_t *tail = out + 2 * (total - 80000);
    const double up = tone_db(tail, 80000, 1000.0), down = tone_db(tail, 80000, -1000.0), off = tone_db(tail, 80000, 3000.0);
    CHECK(up > 70.0 && up - down > 40.0 && up - off > 40.0, "tone +1 kHz %.1f dB, -1 kHz %.1f dB, +3 kHz %.1f dB", up, down, off);
    sim_kiwi_tune(k, 7080000);
    usleep(100000);
    CHECK(said("freq=7080.000"), "retune sent");
    char st[96]; sim_kiwi_state(k, st, sizeof st);
    CHECK(sim_kiwi_ok(k) && strstr(st, "12000 Hz"), "state: %s", st);

    s_stop = true;
    sim_kiwi_close(k);
    pthread_join(th, NULL);
    close(s_lfd);
    if (!fails) printf("sim_kiwi: all passed\n");
    return fails ? 1 : 0;
}
