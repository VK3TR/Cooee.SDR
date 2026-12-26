/* cw_beep.c — see cw_beep.h */
#include "cw_beep.h"
#include <math.h>
#include <string.h>

bool cw_beep_start(cw_beep_t *b, const char *code, float wpm, float pitch_hz, float fs_hz, float amp)
{
    b->active = false;
    const uint32_t dit = (uint32_t)(fs_hz * 1.2f / wpm + 0.5f);
    int n = 0;                                           /* seg[even] key down, seg[odd] the gap after */
    uint32_t gap = 0;                                    /* the gap asked for since the last element */
    for (const char *p = code; *p; ++p) {
        const uint32_t on = *p == '.' ? dit : *p == '-' ? 3 * dit : 0;
        if (on) {
            if (n + 3 > CW_BEEP_MAX_SEG) return false;   /* this element, its gap, the last silence */
            if (n > 0) b->seg[n++] = gap > dit ? gap : dit;
            b->seg[n++] = on;
            gap = 0;
        } else if (*p == ' ' && gap < 3 * dit) gap = 3 * dit;
        else if (*p == '/') gap = 7 * dit;
    }
    if (n == 0) return false;
    b->seg[n++] = dit;                                   /* a dit's silence at the end */
    b->nseg = n; b->i = 0; b->pos = 0;
    b->edge = (uint32_t)(fs_hz * CW_BEEP_EDGE_MS / 1000.0f + 0.5f);
    if (2 * b->edge > dit) b->edge = dit / 2;
    b->c = 1.0f; b->s = 0.0f;
    b->dc = cosf(6.2831853f * pitch_hz / fs_hz); b->ds = sinf(6.2831853f * pitch_hz / fs_hz);
    b->amp = amp;
    b->active = true;
    return true;
}

uint32_t cw_beep_ms(const cw_beep_t *b, float fs_hz)
{
    double t = 0;
    for (int k = 0; k < b->nseg; ++k) t += b->seg[k];
    return (uint32_t)(t * 1000.0 / fs_hz + 0.5);
}

bool cw_beep_render(cw_beep_t *b, int16_t *lr, uint32_t frames)
{
    if (!b->active) return false;
    for (uint32_t f = 0; f < frames; ++f) {
        while (b->i < b->nseg && b->pos >= b->seg[b->i]) { b->pos = 0; b->i++; }
        if (b->i >= b->nseg) {                           /* done: silence the rest of the block */
            for (; f < frames; ++f) lr[2 * f] = lr[2 * f + 1] = 0;
            b->active = false;
            return true;
        }
        float v = 0.0f;
        if (!(b->i & 1)) {                               /* key down */
            const uint32_t len = b->seg[b->i], p = b->pos;
            float env = 1.0f;
            if (p < b->edge) env = 0.5f - 0.5f * cosf(3.1415927f * (float)p / (float)b->edge);
            else if (len - p <= b->edge) env = 0.5f - 0.5f * cosf(3.1415927f * (float)(len - p) / (float)b->edge);
            v = b->amp * env * b->s;
        }
        const float c = b->c * b->dc - b->s * b->ds, s = b->s * b->dc + b->c * b->ds;
        b->c = c; b->s = s;
        const int16_t o = (int16_t)lrintf(v);
        lr[2 * f] = lr[2 * f + 1] = o;
        b->pos++;
    }
    const float m = 1.5f - 0.5f * (b->c * b->c + b->s * b->s);   /* keep the phasor on the unit circle */
    b->c *= m; b->s *= m;
    return true;
}
