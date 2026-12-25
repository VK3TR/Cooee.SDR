/* cw_file.c — decode a recording with both CW decoders, as the radio would run them.
 *
 *   cw_file AUDIO.s16 [PITCH_HZ]
 *     AUDIO.s16  demodulated audio, s16 mono at 16 kHz (the decoders' input rate)
 *     PITCH_HZ   the tone; cw_rx is set to it (default: auto pitch, 300..1200 Hz).
 *                DeepCW always searches 300..1200 Hz itself.
 *
 * Prints "cw: <text>" (decoders/cw_rx, with its default min SNR gate as the radio runs it;
 * env MINSNR overrides) and "deepcw: <text>" (decoders/deepcw_rx). Used by
 * tools/nr_train/cw_eval.py to score noise reduction on CW by what the decoders can still
 * read. Leave 4 s of audio after the last element: DeepCW needs it to commit its last window. */
#include "cw_rx.h"
#include "deepcw_rx.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char s_cw[8192], s_deep[8192];

static void add(char *b, const char *t)
{
    size_t n = strlen(b), m = strlen(t);
    if (n + m + 1 < 8192) memcpy(b + n, t, m + 1);
}
static void on_cw(const char *t, void *u)   { (void)u; add(s_cw, t); }
static void on_deep(const char *t, void *u) { (void)u; add(s_deep, t); }

int main(int argc, char **argv)
{
    if (argc < 2) { fprintf(stderr, "usage: cw_file AUDIO.s16 [PITCH_HZ]\n"); return 2; }
    FILE *f = fopen(argv[1], "rb");
    if (!f) { perror(argv[1]); return 1; }
    fseek(f, 0, SEEK_END); long bytes = ftell(f); fseek(f, 0, SEEK_SET);
    size_t n = (size_t)bytes / 2;
    int16_t *s = malloc(n * 2); float *x = malloc(n * 4);
    if (!s || !x || fread(s, 2, n, f) != n) { fprintf(stderr, "read failed\n"); return 1; }
    fclose(f);
    for (size_t i = 0; i < n; ++i) x[i] = s[i] / 32768.0f;
    float pitch = argc > 2 ? (float)atof(argv[2]) : 0.0f;

    cw_rx_cfg_t cc; cw_rx_default_cfg(&cc);
    if (getenv("MINSNR")) cc.min_snr_db = (float)atof(getenv("MINSNR"));
    if (pitch > 0) { cc.pitch_hz = pitch; cc.auto_pitch = false; } else cc.auto_pitch = true;
    static cw_rx_t cw;
    cw_rx_init(&cw, &cc, on_cw, NULL);

    deepcw_rx_cfg_t dc; deepcw_rx_default_cfg(&dc);
    void *mem = malloc(deepcw_rx_size(&dc));
    deepcw_rx_t *deep = deepcw_rx_init(mem, &dc, on_deep, NULL);
    if (!deep) { fprintf(stderr, "deepcw_rx_init failed\n"); return 1; }

    for (size_t i = 0; i < n; i += 160) {
        size_t k = n - i < 160 ? n - i : 160;
        cw_rx_push(&cw, x + i, k);
        deepcw_rx_push(deep, x + i, k);
        deepcw_rx_poll(deep, 8);
    }
    while (deepcw_rx_busy(deep)) deepcw_rx_poll(deep, 8);
    printf("cw: %s\ndeepcw: %s\n", s_cw, s_deep);
    free(s); free(x); free(mem);
    return 0;
}
