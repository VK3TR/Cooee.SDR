/* cw_beep.h — a short Morse message as audio samples (the AR prosign at power-off).
 *
 * cw_beep_start() takes the message as dots and dashes ('.', '-'; ' ' is a gap between
 * characters, '/' between words) and the speed in words per minute (PARIS: a dit is
 * 1200 / wpm ms; a dah 3 dits; 1 dit between elements, 3 between characters, 7 between
 * words). cw_beep_render() writes the tone into stereo int16 frames (both channels the
 * same), in place of what is there, until the message ends; then it leaves the frames
 * alone and returns false. Every element rises and falls over CW_BEEP_EDGE_MS with a
 * raised cosine, so the keying does not click.
 *
 * Threading: start from the main loop with the renderer idle (or not running);
 * render in the audio ISR. `active` is the only shared flag.
 * Pure C99, no allocation, no platform headers. */
#ifndef CW_BEEP_H
#define CW_BEEP_H

#include <stdbool.h>
#include <stdint.h>

#define CW_BEEP_MAX_SEG   64            /* key-down / key-up segments in a message */
#define CW_BEEP_EDGE_MS   5.0f

typedef struct {
    uint32_t seg[CW_BEEP_MAX_SEG];      /* segment lengths in samples; even index = key down */
    int      nseg, i;                   /* segments; the one playing */
    uint32_t pos;                       /* samples into it */
    uint32_t edge;                      /* rise / fall, samples */
    float    c, s, dc, ds;              /* the tone's phasor and its step */
    float    amp;                       /* peak, int16 units */
    volatile bool active;
} cw_beep_t;

/* false if the message is empty or too long (nothing plays) */
bool     cw_beep_start(cw_beep_t *b, const char *code, float wpm, float pitch_hz, float fs_hz, float amp);
/* the message's length in ms (after cw_beep_start) */
uint32_t cw_beep_ms(const cw_beep_t *b, float fs_hz);
/* true while the message plays (these frames hold it) */
bool     cw_beep_render(cw_beep_t *b, int16_t *lr, uint32_t frames);
#endif
