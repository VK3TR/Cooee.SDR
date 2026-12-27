/* sim_iqfile.c: an I/Q recording as the simulator's tuner (see sim_iqfile.h). */
#include "sim_iqfile.h"
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define OUT_FS   160000.0
#define HALF_TAPS 16                     /* the resampler's filter: 32 input samples each side at the lower rate */
#define TABLE    256                     /* filter phases per input sample */

struct sim_iqfile {
    float *iq;                           /* interleaved I, Q as read (+-1.0) */
    size_t n;                            /* frames */
    uint32_t rate;
    double pos;                          /* read position, input frames */
    double step;                         /* input frames per output frame */
    double cut;                          /* low-pass cut-off, cycles per input sample */
    float *h;                            /* (2 * HALF_TAPS) * TABLE + 1 filter values over the input-sample span */
    int span;                            /* input samples each side */
};

static uint32_t rd32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }

sim_iqfile_t *sim_iqfile_open(const char *path, char *err, size_t errlen)
{
    FILE *fp = fopen(path, "rb");
    if (!fp) { snprintf(err, errlen, "cannot open %s", path); return NULL; }
    uint8_t hdr[12];
    if (fread(hdr, 1, 12, fp) != 12 || memcmp(hdr, "RIFF", 4) || memcmp(hdr + 8, "WAVE", 4)) {
        snprintf(err, errlen, "%s: not a WAV file", path); fclose(fp); return NULL;
    }
    uint16_t fmt = 0, ch = 0, bits = 0; uint32_t rate = 0; long data_at = -1; uint32_t data_len = 0;
    uint8_t ck[8];
    while (fread(ck, 1, 8, fp) == 8) {
        const uint32_t len = rd32(ck + 4);
        if (!memcmp(ck, "fmt ", 4)) {
            uint8_t f[40] = { 0 };
            if (len < 16 || fread(f, 1, len < sizeof f ? len : sizeof f, fp) < 16) break;
            if (len > sizeof f) fseek(fp, (long)(len - sizeof f), SEEK_CUR);
            fmt = rd16(f); ch = rd16(f + 2); rate = rd32(f + 4); bits = rd16(f + 14);
            if (fmt == 0xFFFE && len >= 26) fmt = rd16(f + 24);           /* WAVE_FORMAT_EXTENSIBLE: the sub-format */
        } else if (!memcmp(ck, "data", 4)) { data_at = ftell(fp); data_len = len; break; }
        else fseek(fp, (long)(len + (len & 1u)), SEEK_CUR);
    }
    if (data_at < 0 || ch != 2 || !((fmt == 1 && bits == 16) || (fmt == 3 && bits == 32)) || rate < 8000) {
        snprintf(err, errlen, "%s: need a 2-channel (I, Q) WAV, 16-bit PCM or 32-bit float (this one: format %u, %u channels, %u bits, %u Hz)",
                 path, fmt, ch, bits, rate);
        fclose(fp); return NULL;
    }
    const size_t bpf = (size_t)ch * bits / 8;
    if (data_len == 0 || data_len == 0xFFFFFFFFu) {                       /* a recording that was not closed: to the end */
        fseek(fp, 0, SEEK_END); data_len = (uint32_t)(ftell(fp) - data_at); fseek(fp, data_at, SEEK_SET);
    }
    const size_t n = data_len / bpf;
    sim_iqfile_t *f = calloc(1, sizeof *f);
    uint8_t *raw = malloc(n * bpf);
    if (!f || !raw || n < 1000 || fread(raw, bpf, n, fp) != n) {
        snprintf(err, errlen, "%s: cannot read its samples", path); free(raw); free(f); fclose(fp); return NULL;
    }
    fclose(fp);
    f->iq = malloc(2 * n * sizeof *f->iq);
    if (!f->iq) { snprintf(err, errlen, "%s: out of memory", path); free(raw); free(f); return NULL; }
    for (size_t i = 0; i < 2 * n; ++i) {
        if (fmt == 1) f->iq[i] = (int16_t)rd16(raw + 2 * i) / 32768.0f;
        else { float v; memcpy(&v, raw + 4 * i, 4); f->iq[i] = v; }
    }
    free(raw);
    f->n = n; f->rate = rate; f->step = rate / OUT_FS;
    /* low-pass at 0.45 of the lower rate, in cycles per input sample */
    f->cut = 0.45 * fmin((double)rate, OUT_FS) / rate;
    f->span = (int)ceil(HALF_TAPS * fmax(1.0, f->step));
    f->h = malloc(((size_t)2 * f->span * TABLE + 1) * sizeof *f->h);
    if (!f->h) { sim_iqfile_close(f); snprintf(err, errlen, "out of memory"); return NULL; }
    for (int k = 0; k <= 2 * f->span * TABLE; ++k) {                     /* sinc x Blackman over -span..+span input samples */
        const double x = (double)k / TABLE - f->span;
        const double s = fabs(x) < 1e-9 ? 2 * f->cut : sin(2 * M_PI * f->cut * x) / (M_PI * x);
        const double w = 0.42 + 0.5 * cos(M_PI * x / f->span) + 0.08 * cos(2 * M_PI * x / f->span);
        f->h[k] = (float)(s * w);
    }
    return f;
}

void sim_iqfile_close(sim_iqfile_t *f)
{
    if (!f) return;
    free(f->iq); free(f->h); free(f);
}
uint32_t sim_iqfile_rate(const sim_iqfile_t *f) { return f->rate; }
double sim_iqfile_seconds(const sim_iqfile_t *f) { return (double)f->n / f->rate; }

void sim_iqfile_read(sim_iqfile_t *f, float gain, int16_t *lr, size_t frames)
{
    const bool same = f->rate == (uint32_t)OUT_FS;
    for (size_t k = 0; k < frames; ++k) {
        float vi, vq;
        if (same) {
            const size_t p = (size_t)f->pos;
            vi = f->iq[2 * p]; vq = f->iq[2 * p + 1];
        } else {
            const double c = f->pos;
            const long c0 = (long)floor(c);
            double si = 0, sq = 0;
            for (long j = c0 - f->span + 1; j <= c0 + f->span; ++j) {
                const double x = (double)j - c;                          /* -span..+span */
                const double ti = (x + f->span) * TABLE;
                const long t0 = (long)ti;
                if (t0 < 0 || t0 >= 2L * f->span * TABLE) continue;
                const double fr = ti - t0;
                const double hv = f->h[t0] + fr * (f->h[t0 + 1] - f->h[t0]);
                long jj = j % (long)f->n; if (jj < 0) jj += (long)f->n;
                si += hv * f->iq[2 * jj]; sq += hv * f->iq[2 * jj + 1];
            }
            vi = (float)si; vq = (float)sq;                               /* the kernel sums to 1 over the input samples */
        }
        const float ci = fmaxf(-1.0f, fminf(1.0f, vi * gain)), cq = fmaxf(-1.0f, fminf(1.0f, vq * gain));
        lr[2 * k] = (int16_t)lrintf(cq * 32767.0f);                        /* L = Q */
        lr[2 * k + 1] = (int16_t)lrintf(ci * 32767.0f);                    /* R = I */
        f->pos += f->step;
        if (f->pos >= (double)f->n) f->pos -= (double)f->n;
    }
}

uint32_t sim_iqfile_name_hz(const char *path)
{
    const char *base = strrchr(path, '/'); base = base ? base + 1 : path;
    for (const char *p = base; *p; ++p) {
        if (!isdigit((unsigned char)*p) || (p > base && (isdigit((unsigned char)p[-1]) || p[-1] == '.'))) continue;
        char *end; const double v = strtod(p, &end);
        if (!strncasecmp(end, "MHz", 3)) return (uint32_t)llround(v * 1e6);
        if (!strncasecmp(end, "kHz", 3)) return (uint32_t)llround(v * 1e3);
        if (!strncasecmp(end, "Hz", 2) && v >= 10000) return (uint32_t)llround(v);
    }
    return 0;
}
