/* ap_hamnoise.h — neural noise reduction ("NR type: Neural") for the 16 kHz audio.
 *
 * Runs the Cooee NR networks (dsp/ap_cnr.c, tools/nr_train): the CW network for filters up to
 * 1 kHz, the voice network otherwise. (The file keeps the name of HamNoise, whose models it
 * ran before; none of HamNoise is linked any more.) Around the network:
 *
 *   16 kHz --(3/5 polyphase, 238-tap 48 kHz low-pass, 4.2 kHz)--> 9.6 kHz
 *     -> network (its own level normaliser) -> wet/dry mix with the dry signal delayed the
 *     network's latency -> (5/3 polyphase, same low-pass) -> 16 kHz
 *
 * Works in blocks of 160 input samples (one 96-sample hop at 9.6 kHz). A hop is computed in
 * slices during the next block, so the whole latency is ap_hn_delay() = AP_HN_DELAY + one block
 * (45 ms); bypass, AP_HN_DELAY. No allocation, fixed state, plain C.
 */
#ifndef AP_HAMNOISE_H
#define AP_HAMNOISE_H

#include <stdint.h>
#include <stddef.h>

#ifndef COOEE_HN
#define COOEE_HN 1                  /* 0: no network linked (make HN=0, NN=1): Neural = bypass */
#endif
#ifndef COOEE_CNR
#define COOEE_CNR COOEE_HN
#endif
#include "ap_cnr.h"                 /* sizes (the engine is linked only with COOEE_CNR) */

#define AP_HN_BLK        160        /* 16 kHz samples per hop */
#define AP_HN_HOP        CNR_HOP    /* 9.6 kHz samples per hop (96) */
#define AP_HN_MDLY       CNR_DELAY  /* network latency, 9.6 kHz samples (192) */
#define AP_HN_TAPS       238        /* 48 kHz prototype low-pass (TAPS - 1 a multiple of 3: the
                                     * whole delay comes to a whole number of 16 kHz samples) */
#define AP_HN_HD         80         /* down-path history, 16 kHz samples (ceil(TAPS / 3)) */
#define AP_HN_HU         48         /* up-path history, 9.6 kHz samples (ceil(TAPS / 5)) */
#define AP_HN_DELAY      559        /* (160 x 3 + 237 + 192 x 5) / 3: block, filters and network
                                     * at 48 kHz, in 16 kHz samples; ap_hn_delay() */

typedef enum { AP_HN_CW = 0, AP_HN_VOICE, AP_HN_BYPASS } ap_hn_model_t;

typedef struct {
#if COOEE_CNR
    ap_cnr_t cnr;
#endif
    int   pending;                  /* a hop is being computed in slices */
    float inq[AP_HN_BLK], outq[AP_HN_BLK];   /* 16 kHz block in / finished block out */
    int   k;                        /* position in the current block */
    float hd[AP_HN_HD];             /* down-path input history */
    float hu[AP_HN_HU];             /* up-path input history */
    float dry[AP_HN_MDLY + AP_HN_HOP];   /* dry signal at 9.6 kHz, delayed AP_HN_MDLY */
    float dn[3][AP_HN_HD];          /* down polyphase banks, taps reversed, x3 */
    float up[5][AP_HN_HU];          /* up polyphase banks, taps reversed, x5 */
    float buf[AP_HN_HD + AP_HN_BLK];    /* scratch (kept off the interrupt stack) */
    float ub[AP_HN_HU + AP_HN_HOP];
    float wet;                      /* 0..1: share of the network output */
    ap_hn_model_t model;
} ap_hn_t;

/* Returns 0, or -1 if the network's FFT configs do not fit. */
int  ap_hn_init(ap_hn_t *h);
void ap_hn_reset(ap_hn_t *h);                    /* clear the signal state */
void ap_hn_set(ap_hn_t *h, ap_hn_model_t model, float wet);  /* resets on a model change */
void ap_hn_process(ap_hn_t *h, float *x, size_t n);          /* in place, delay ap_hn_delay() */
int  ap_hn_delay(const ap_hn_t *h);                          /* latency of the current model, 16 kHz samples */

#endif
