/* sim_band.c: the simulator's synthetic band as I/Q (see sim_band.h).
 *
 * Each signal is a set of "partials": complex tones at an offset from the LO with an
 * amplitude, both updated once a block and the amplitude ramped across it, so nothing
 * clicks. A tone's phasor carries on from block to block (a table keyed by the signal),
 * so a frequency change (FSK, a voice's pitch) keeps its phase. FM signals (NFM, WFM)
 * integrate their frequency sample by sample instead. */
#include "sim_band.h"
#include <math.h>
#include <string.h>

#define TWO_PI   6.283185307179586
#define HALF_SPAN 80000.0               /* the I/Q band: +-80 kHz around the LO */
#define MAXP     64                     /* partials a signal may have */
#define NSTATE   1024                   /* signals remembered (power of two) */
#define MAXSRC   600

enum { K_CARRIER = SIM_SIG_CARRIER, K_AM_MUSIC = SIM_SIG_AM_MUSIC, K_AM_TALK = SIM_SIG_AM_TALK, K_USB = SIM_SIG_USB, K_LSB = SIM_SIG_LSB,
       K_CW = SIM_SIG_CW, K_FT8 = SIM_SIG_FT8, K_FT4 = SIM_SIG_FT4, K_NFM = SIM_SIG_NFM, K_WFM = SIM_SIG_WFM };

typedef struct { uint32_t id; uint8_t kind; double fc; float dbm; } src_t;
typedef struct {
    uint32_t id, used; bool live;
    float zr[MAXP], zi[MAXP], a[MAXP];   /* the partials' phasors and their amplitude at the end of the last block */
    double ph;                           /* FM: the carrier phase */
    double pilot;                        /* WFM: the 19 kHz pilot's phase */
    float m0, m1;                        /* FM: the modulation at the last two 16 kHz points */
    int sub;                             /* FM: 160 kHz samples since the last 16 kHz point (0..9) */
} st_t;
static st_t s_st[NSTATE];
static uint32_t s_block;

/* ---- hashing: a signal's parameters come from its frequency, so they are the same every time ---- */
static uint32_t hash32(uint32_t x)
{
    x ^= x >> 16; x *= 0x7feb352du; x ^= x >> 15; x *= 0x846ca68bu; x ^= x >> 16;
    return x;
}
static uint32_t hash2(uint32_t a, uint32_t b) { return hash32(a * 0x9e3779b9u ^ hash32(b + 0x632be5abu)); }
static float unit(uint32_t h) { return (float)(h >> 8) / 16777216.0f; }    /* 0..1 */

/* ---- the catalogue: which signals are where ---- */
typedef struct { double lo, hi; } seg_t;
static const seg_t BC_SW[] = {                       /* short-wave broadcast bands, Hz */
    { 3900e3, 4000e3 }, { 4750e3, 5060e3 }, { 5900e3, 6200e3 }, { 7200e3, 7450e3 }, { 9400e3, 9900e3 },
    { 11600e3, 12100e3 }, { 13570e3, 13870e3 }, { 15100e3, 15800e3 }, { 17480e3, 17900e3 },
    { 21450e3, 21850e3 }, { 25670e3, 26100e3 },
};
static const seg_t HAM[] = {                         /* HF amateur bands (region 3), Hz */
    { 1800e3, 1875e3 }, { 3500e3, 3800e3 }, { 7000e3, 7300e3 }, { 10100e3, 10150e3 }, { 14000e3, 14350e3 },
    { 18068e3, 18168e3 }, { 21000e3, 21450e3 }, { 24890e3, 24990e3 }, { 28000e3, 29700e3 },
};
static const seg_t NFM_BANDS[] = { { 146000e3, 148000e3 }, { 438000e3, 440000e3 } };
static const double FT8_HZ[] = { 1840e3, 3573e3, 7074e3, 10136e3, 14074e3, 18100e3, 21074e3, 24915e3, 28074e3 };
static const double FT4_HZ[] = { 3575e3, 7047.5e3, 10140e3, 14080e3, 18104e3, 21140e3, 24919e3, 28180e3 };

typedef struct { src_t *v; int n; double a, b; } cat_t;
static void add(cat_t *c, uint32_t id, int kind, double fc, float dbm)
{
    if (c->n < MAXSRC && fc >= c->a && fc <= c->b) c->v[c->n++] = (src_t){ id, (uint8_t)kind, fc, dbm };
}
/* the grid points of [lo, hi) between a and b, with a hash for each (the grid starts at lo,
 * so a signal stays where it is when the view moves) */
#define GRID(c, lo, hi, step, salt, h, f)                                                                  \
    for (int64_t k_ = (int64_t)fmax(0.0, floor(((c)->a - (lo)) / (step)) - 1.0);                          \
         (lo) + (double)k_ * (step) < (hi) && (lo) + (double)k_ * (step) <= (c)->b + (step); ++k_)         \
        for (double f = (lo) + (double)k_ * (step); f >= 0; f = -1)                                        \
            for (uint32_t h = hash2((uint32_t)(int64_t)llround(f / 10.0), (salt)), once_ = 1; once_; once_ = 0)

static int catalogue(double a, double b, src_t *v)
{
    cat_t c = { v, 0, a, b };
    GRID(&c, 87.7e6, 108e6, 200e3, 1u, h, f)
        if (unit(h) < 0.45f) add(&c, h, K_WFM, f, -80.0f + 30.0f * unit(hash32(h)));
    GRID(&c, 531e3, 1611e3, 9e3, 2u, h, f)
        if (unit(h) < 0.5f) add(&c, h, (h & 1u) ? K_AM_MUSIC : K_AM_TALK, f, -105.0f + 40.0f * unit(hash32(h)));
    for (unsigned i = 0; i < sizeof BC_SW / sizeof BC_SW[0]; ++i)
        GRID(&c, BC_SW[i].lo, BC_SW[i].hi, 5e3, 3u, h, f)
            if (unit(h) < 0.3f) add(&c, h, (h & 1u) ? K_AM_MUSIC : K_AM_TALK, f, -110.0f + 45.0f * unit(hash32(h)));
    for (unsigned i = 0; i < sizeof HAM / sizeof HAM[0]; ++i) {
        const double cw_end = HAM[i].lo + (HAM[i].hi - HAM[i].lo < 100e3 ? 30e3 : 60e3);
        GRID(&c, HAM[i].lo, cw_end, 500.0, 4u, h, f)
            if (unit(h) < 0.05f) add(&c, h, K_CW, f, -122.0f + 38.0f * unit(hash32(h)));
        GRID(&c, cw_end + 10e3, HAM[i].hi, 3e3, 5u, h, f)
            if (unit(h) < 0.10f) add(&c, h, f < 10e6 ? K_LSB : K_USB, f, -118.0f + 42.0f * unit(hash32(h)));
    }
    for (unsigned i = 0; i < sizeof FT8_HZ / sizeof FT8_HZ[0]; ++i) add(&c, hash2((uint32_t)FT8_HZ[i], 7u), K_FT8, FT8_HZ[i], 0.0f);
    for (unsigned i = 0; i < sizeof FT4_HZ / sizeof FT4_HZ[0]; ++i) add(&c, hash2((uint32_t)FT4_HZ[i], 8u), K_FT4, FT4_HZ[i], 0.0f);
    for (unsigned i = 0; i < sizeof NFM_BANDS / sizeof NFM_BANDS[0]; ++i)
        GRID(&c, NFM_BANDS[i].lo, NFM_BANDS[i].hi, 25e3, 9u, h, f)
            if (unit(h) < 0.12f) add(&c, h, K_NFM, f, -110.0f + 50.0f * unit(hash32(h)));
    GRID(&c, 100e3, 2000e6, 1e3, 6u, h, f)
        if (unit(h) < 0.015f) add(&c, h, K_CARRIER, f, -118.0f + 28.0f * unit(hash32(h)));
    return c.n;
}

/* ---- programme material ---- */

/* a synthetic voice at time t: pitch f0 (Hz), two formants, loudness 0..1 (0 = a pause) */
typedef struct { float f0, f1, f2, env; } voice_t;
static voice_t voice_at(uint32_t id, double t)
{
    voice_t v = { 0, 0, 0, 0 };
    /* turns: about 15-35 s talking, then 4-12 s quiet (the other station's turn) */
    const double turn = 20.0 + 25.0 * unit(hash32(id ^ 0xa5a5u));
    const double tt = t + turn * unit(hash32(id ^ 0x77u));
    const uint32_t ti = (uint32_t)(tt / turn);
    const double tf = tt - ti * turn;
    if (tf > turn * (0.62 + 0.2 * unit(hash2(id, ti)))) return v;
    const double sd = 0.16 + 0.10 * unit(hash32(id ^ 0x1234u));          /* syllable length */
    const uint32_t si = (uint32_t)(tt / sd);
    const double ph = tt / sd - si;
    const uint32_t h = hash2(id, si);
    if (unit(h) < 0.22f) return v;                                       /* a gap between words */
    const float base = 95.0f + 90.0f * unit(hash32(id ^ 0x5151u));       /* this speaker's pitch */
    v.f0 = base * (0.88f + 0.24f * unit(hash32(h))) * (1.0f + 0.06f * (float)(0.5 - ph));
    v.f1 = 300.0f + 500.0f * unit(hash32(h ^ 1u));
    v.f2 = 900.0f + 1400.0f * unit(hash32(h ^ 2u));
    v.env = (float)sqrt(sin(3.14159265 * ph)) * (0.6f + 0.4f * unit(hash32(h ^ 3u)));
    return v;
}
static float formant_w(const voice_t *v, float f)
{
    const float d1 = (f - v->f1) / 130.0f, d2 = (f - v->f2) / 190.0f;
    return expf(-d1 * d1) + 0.7f * expf(-d2 * d2) + 0.04f;
}
/* the voice's harmonics between lo and hi Hz: amp[k] (k = harmonic - 1) with sum amp^2 = 1 * env^2 */
static int voice_harmonics(const voice_t *v, float lo, float hi, float *fr, float *amp, int max)
{
    int n = 0; float sum = 0;
    for (int k = 0; k < max; ++k) { fr[k] = 0; amp[k] = 0; }
    if (v->env <= 0) return max;
    for (int k = 0; k < max; ++k) {
        const float f = (float)(k + 1) * v->f0;
        if (f > hi) break;
        if (f < lo) continue;
        fr[k] = f; amp[k] = formant_w(v, f); sum += amp[k] * amp[k]; n = k + 1;
    }
    const float g = sum > 0 ? v->env / sqrtf(sum) : 0;
    for (int k = 0; k < n; ++k) amp[k] *= g;
    return max;
}

/* music: three notes from a pentatonic scale, each held for 1-3 beats, decaying */
static int music_notes(uint32_t id, double t, float *fr, float *amp)
{
    static const float PENTA[] = { 196.0f, 220.0f, 246.9f, 293.7f, 329.6f, 392.0f, 440.0f, 493.9f, 587.3f, 659.3f, 784.0f };
    const double beat = 0.28 + 0.2 * unit(hash32(id ^ 0x3333u));
    int n = 0;
    for (int voice = 0; voice < 3; ++voice) {
        const double len = beat * (voice + 1);
        const uint32_t bi = (uint32_t)(t / len);
        const double ph = t / len - bi;
        const uint32_t h = hash2(id + (uint32_t)voice * 977u, bi);
        const float f = PENTA[h % 11u] * (voice == 2 ? 0.5f : 1.0f);
        const float a = (voice == 2 ? 0.45f : 0.35f) * expf(-2.2f * (float)ph) * fminf(1.0f, (float)ph * 30.0f);
        fr[n] = f; amp[n++] = a;                                         /* the note */
        fr[n] = 2 * f; amp[n++] = 0.35f * a;                             /* its octave */
    }
    return n;
}

/* Morse: "CQ CQ DE SIM xx K" and a pause, repeated; key down at time t? */
static bool morse_key(uint32_t id, double t)
{
    static const char *const CODE[26] = { ".-", "-...", "-.-.", "-..", ".", "..-.", "--.", "....", "..", ".---", "-.-",
        ".-..", "--", "-.", "---", ".--.", "--.-", ".-.", "...", "-", "..-", "...-", ".--", "-..-", "-.--", "--.." };
    char msg[24];
    const uint32_t h = hash32(id ^ 0x4d4du);
    msg[0] = 0;
    strcat(msg, "CQ CQ DE SIM");
    const size_t l = strlen(msg);
    msg[l] = (char)('A' + h % 26u); msg[l + 1] = (char)('A' + (h >> 8) % 26u); msg[l + 2] = 0;
    strcat(msg, " K");
    const double unit_s = 1.2 / (14.0 + 14.0 * unit(hash32(id ^ 0x5757u)));
    /* the message's length in units: dit 1, dah 3, gap 1 inside a letter, 3 between letters, 7 between words */
    int total = 0;
    for (const char *p = msg; *p; ++p) {
        if (*p == ' ') { total += 4; continue; }
        for (const char *q = CODE[*p - 'A']; *q; ++q) total += (*q == '.' ? 1 : 3) + 1;
        total += 2;
    }
    total += 20;                                                         /* the pause before it repeats */
    double u = fmod(t / unit_s + total * unit(h), (double)total);
    for (const char *p = msg; *p; ++p) {
        if (*p == ' ') { u -= 4; if (u < 0) return false; continue; }
        for (const char *q = CODE[*p - 'A']; *q; ++q) {
            const int on = *q == '.' ? 1 : 3;
            if (u < on) return true;
            u -= on + 1;
            if (u < 0) return false;
        }
        u -= 2; if (u < 0) return false;
    }
    return false;
}

/* ---- state ---- */
static st_t *state_for(uint32_t id)
{
    uint32_t i = hash32(id) & (NSTATE - 1u), oldest = i;
    for (int probe = 0; probe < 16; ++probe, i = (i + 1u) & (NSTATE - 1u)) {
        if (s_st[i].live && s_st[i].id == id) { s_st[i].used = s_block; return &s_st[i]; }
        if (!s_st[i].live) { oldest = i; break; }
        if (s_st[i].used < s_st[oldest].used) oldest = i;
    }
    st_t *s = &s_st[oldest];
    memset(s, 0, sizeof *s);
    s->id = id; s->live = true; s->used = s_block;
    for (int p = 0; p < MAXP; ++p) {                                     /* random starting phases */
        const double a = TWO_PI * unit(hash2(id, (uint32_t)p));
        s->zr[p] = (float)cos(a); s->zi[p] = (float)sin(a);
    }
    return s;
}
void sim_band_reset(void) { memset(s_st, 0, sizeof s_st); }

/* ---- rendering ---- */
static float s_i[8192], s_q[8192];                                        /* the block, before int16 */

/* one tone at off Hz, amplitude a0 -> a1 across the block, from phasor *zr, *zi (updated) */
static void tone(double off, float a0, float a1, float *zr, float *zi, size_t n)
{
    if ((a0 <= 0 && a1 <= 0) || fabs(off) > HALF_SPAN - 500.0) return;
    const float wr = (float)cos(TWO_PI * off / SIM_FS), wi = (float)sin(TWO_PI * off / SIM_FS);
    float r = *zr, i = *zi, a = a0;
    const float da = (a1 - a0) / (float)n;
    for (size_t k = 0; k < n; ++k) {
        s_i[k] += a * r; s_q[k] += a * i;
        const float nr = r * wr - i * wi; i = r * wi + i * wr; r = nr;
        a += da;
    }
    const float m = 1.0f / sqrtf(r * r + i * i);                         /* keep |z| = 1 */
    *zr = r * m; *zi = i * m;
}

/* FM: the carrier at off Hz, deviation dev Hz for m = +-1. The modulation m = sum of amp[k] sin(tone k) is
 * worked out at 16 kHz (each tone's phasor, the partials' zr/zi, carries on, so a pitch change does not
 * click) and drawn as a straight line between those points at 160 kHz. WFM: m is mono audio with a
 * 19 kHz pilot added at 10 % (rx_chain: 1.0 = 75 kHz). */
static void fm(st_t *st, double off, float amp, double dev, const float *fr, const float *am, int nt, bool pilot, size_t n)
{
    float wr[MAXP], wi[MAXP];
    for (int k = 0; k < nt; ++k) { wr[k] = (float)cos(TWO_PI * fr[k] / 16000.0); wi[k] = (float)sin(TWO_PI * fr[k] / 16000.0); }
    double p = st->ph, pp = st->pilot;
    for (size_t i = 0; i < n; ++i) {
        if (st->sub == 0) {                                              /* the next 16 kHz point */
            float m = 0;
            for (int k = 0; k < nt; ++k) {
                if (am[k] > 0) m += am[k] * st->zi[k];
                const float nr = st->zr[k] * wr[k] - st->zi[k] * wi[k];
                st->zi[k] = st->zr[k] * wi[k] + st->zi[k] * wr[k]; st->zr[k] = nr;
            }
            st->m0 = st->m1; st->m1 = m;
        }
        float m = st->m0 + (st->m1 - st->m0) * (float)st->sub * 0.1f;
        if (++st->sub == 10) st->sub = 0;
        if (pilot) { m = 0.9f * m + 0.1f * (float)sin(pp); pp += TWO_PI * 19000.0 / SIM_FS; }
        p += TWO_PI * (off + dev * m) / SIM_FS;
        s_i[i] += amp * (float)cos(p); s_q[i] += amp * (float)sin(p);
    }
    for (int k = 0; k < nt; ++k) { const float g = 1.0f / sqrtf(st->zr[k] * st->zr[k] + st->zi[k] * st->zi[k]); st->zr[k] *= g; st->zi[k] *= g; }
    st->ph = fmod(p, TWO_PI); st->pilot = fmod(pp, TWO_PI);
}

static float amp_of(float dbm, float off) { return 32768.0f * powf(10.0f, (dbm + off) / 20.0f); }

static void render(const src_t *s, double lo, double t, float dboff, size_t n, bool stateless)
{
    st_t tmp, *st = stateless ? &tmp : state_for(s->id);
    if (stateless) {
        memset(&tmp, 0, sizeof tmp);
        for (int p = 0; p < MAXP; ++p) { const double a = TWO_PI * unit(hash2(s->id, (uint32_t)p)); tmp.zr[p] = (float)cos(a); tmp.zi[p] = (float)sin(a); }
    }
    const double tc = t + 0.5 * (double)n / SIM_FS;                       /* the block's middle */
    const double base = s->fc - lo;
    float fr[MAXP], am[MAXP], tgt[MAXP];
    int np = 0;
    const float A = amp_of(s->dbm, dboff);
    switch (s->kind) {
    case K_CARRIER: fr[0] = 0; tgt[0] = A; np = 1; break;
    case K_CW: fr[0] = 0; tgt[0] = morse_key(s->id, tc) ? A : 0; np = 1; break;
    case K_FT8: case K_FT4: {
        /* up to 16 signals in the slot, each in its own partial (base frequency from the slot) */
        const bool ft4 = s->kind == K_FT4;
        const double slot_s = ft4 ? 7.5 : 15.0, sym_s = ft4 ? 0.048 : 0.16, spacing = ft4 ? 20.833 : 6.25;
        const int nsym = ft4 ? 103 : 79, ntone = ft4 ? 4 : 8;
        const uint32_t slot = (uint32_t)(tc / slot_s);
        const double in = tc - slot * slot_s - 0.5;
        const int nsig = 4 + (int)(hash2(slot, s->id) % 13u);
        np = 16;
        for (int k = 0; k < 16; ++k) {
            const uint32_t h = hash2(slot * 31u + (uint32_t)k, s->id);
            const int sym = (int)(in / sym_s);
            const bool on = k < nsig && in >= 0 && sym < nsym;
            const int tn = on ? (int)(hash2(h, (uint32_t)sym) % (uint32_t)ntone) : 0;
            fr[k] = (float)(200.0 + 2500.0 * unit(h) + tn * spacing);
            tgt[k] = on ? amp_of(-118.0f + 26.0f * unit(hash32(h)), dboff) : 0;
        }
        break; }
    case K_USB: case K_LSB: {
        const voice_t v = voice_at(s->id, tc);
        np = voice_harmonics(&v, 300.0f, 2700.0f, fr, am, MAXP);
        for (int k = 0; k < np; ++k) { tgt[k] = am[k] * A; if (s->kind == K_LSB) fr[k] = -fr[k]; }
        break; }
    case K_AM_TALK: case K_AM_MUSIC: {
        float f1[MAXP], a1[MAXP];
        int m;
        if (s->kind == K_AM_TALK) { const voice_t v = voice_at(s->id, tc); m = voice_harmonics(&v, 100.0f, 4000.0f, f1, a1, (MAXP - 1) / 2); }
        else m = music_notes(s->id, tc, f1, a1);
        fr[0] = 0; tgt[0] = A; np = 1;
        for (int k = 0; k < m && np + 2 <= MAXP; ++k) {                  /* both sidebands, 50 % modulation */
            fr[np] = f1[k]; tgt[np++] = 0.25f * A * a1[k];
            fr[np] = -f1[k]; tgt[np++] = 0.25f * A * a1[k];
        }
        break; }
    case K_NFM: case K_WFM: {
        const bool wfm = s->kind == K_WFM;
        if (fabs(base) > HALF_SPAN - (wfm ? 0.0 : 8000.0)) return;
        if (wfm) {                                                       /* music, 75 kHz deviation, the pilot */
            const int m = music_notes(s->id, tc, fr, am);
            for (int k = 0; k < m; ++k) am[k] *= 0.8f;
            fm(st, base, A, 75000.0, fr, am, m, true, n);
        } else {                                                         /* a voice, 3 kHz deviation */
            const voice_t v = voice_at(s->id, tc);
            const bool on = v.env > 0 || voice_at(s->id, tc - 0.4).env > 0 || voice_at(s->id, tc + 0.4).env > 0;   /* the carrier stays up between words */
            if (!on) return;
            voice_harmonics(&v, 150.0f, 3000.0f, fr, am, 40);
            fm(st, base, A, 3000.0, fr, am, 40, false, n);
        }
        return; }
    default: return;
    }
    for (int p = 0; p < np; ++p) {
        const float a0 = stateless ? tgt[p] : st->a[p];
        tone(base + fr[p], a0, tgt[p], &st->zr[p], &st->zi[p], n);
        st->a[p] = tgt[p];
    }
    for (int p = np; p < MAXP && !stateless; ++p)                        /* partials that stopped: fade them out */
        if (st->a[p] > 0) { tone(base, st->a[p], 0, &st->zr[p], &st->zi[p], n); st->a[p] = 0; }
}

double sim_band_noise_dbm_hz(double hz)
{
    double db = -155.0;
    if (hz < 30e6) db += 15.0 * log10(30e6 / fmax(hz, 100e3));
    return db;
}

static uint32_t s_rng = 0x2545f491u;
static float urand(void)                                                 /* (0, 1) */
{
    s_rng ^= s_rng << 13; s_rng ^= s_rng >> 17; s_rng ^= s_rng << 5;
    return ((float)(s_rng >> 8) + 0.5f) / 16777216.0f;
}

static src_t s_src[MAXSRC];

uint32_t sim_band_iq(double lo_hz, double t0_s, float dbfs_per_dbm, int16_t *lr, size_t frames, bool stateless)
{
    uint32_t clipped = 0;
    if (!stateless) s_block++;
    for (size_t done = 0; done < frames;) {
        const size_t n = frames - done > 8192 ? 8192 : frames - done;
        memset(s_i, 0, n * sizeof s_i[0]); memset(s_q, 0, n * sizeof s_q[0]);
        const double t = t0_s + (double)done / SIM_FS;
        const int ns = catalogue(lo_hz - HALF_SPAN - 100e3, lo_hz + HALF_SPAN + 100e3, s_src);
        for (int k = 0; k < ns; ++k) render(&s_src[k], lo_hz, t, dbfs_per_dbm, n, stateless);
        /* noise: complex Gaussian over the 160 kHz band */
        const double p_dbfs = sim_band_noise_dbm_hz(lo_hz) + 10.0 * log10((double)SIM_FS) + dbfs_per_dbm;
        const float sigma = 32768.0f * (float)pow(10.0, p_dbfs / 20.0) / sqrtf(2.0f);
        for (size_t k = 0; k < n; ++k) {
            const float r = sigma * sqrtf(-2.0f * logf(urand())), a = 6.2831853f * urand();
            const float vi = s_i[k] + r * cosf(a), vq = s_q[k] + r * sinf(a);
            const float ci = vi > 32767.0f ? 32767.0f : vi < -32767.0f ? -32767.0f : vi;
            const float cq = vq > 32767.0f ? 32767.0f : vq < -32767.0f ? -32767.0f : vq;
            clipped += (ci != vi) + (cq != vq);
            lr[2 * (done + k)] = (int16_t)lrintf(cq);                     /* L = Q */
            lr[2 * (done + k) + 1] = (int16_t)lrintf(ci);                 /* R = I */
        }
        done += n;
    }
    return clipped;
}

int sim_band_find(double a, double b, sim_sig_t *out, int max)
{
    static src_t v[MAXSRC];
    const int n = catalogue(a, b, v);
    int k = 0;
    for (int i = 0; i < n && k < max; ++i) out[k++] = (sim_sig_t){ (sim_sig_kind_t)v[i].kind, v[i].fc, v[i].dbm };
    return k;
}

bool sim_band_cw_key(double hz, double t)
{
    static src_t v[MAXSRC];
    const int n = catalogue(hz - 1, hz + 1, v);
    for (int i = 0; i < n; ++i) if (v[i].kind == K_CW) return morse_key(v[i].id, t);
    return false;
}
