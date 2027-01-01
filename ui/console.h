/* console.h — USB serial console, portable part (host-testable, no CMSIS).
 *
 * Log ring: the firmware writes log text with cring_put_crlf() (main context);
 * the USB pump drains it with cring_get(). When nobody is reading, new text is
 * dropped (the oldest text, normally the boot log, is kept) and counted, so the
 * reader can be told how much was lost.
 *
 * Command line: bytes typed on the terminal are fed to cline_feed(); a finished
 * line (CR or LF) returns the command. Commands are case-insensitive. */
#ifndef CONSOLE_H
#define CONSOLE_H
#include <stdint.h>
#include <stdbool.h>

typedef struct {
    char *buf;
    uint32_t size;               /* power of two */
    volatile uint32_t wr, rd;    /* free-running indices */
    volatile uint32_t dropped;   /* bytes lost since the reader last took the count */
} cring_t;

void     cring_init(cring_t *r, char *buf, uint32_t size_pow2);
uint32_t cring_used(const cring_t *r);
/* copies s, turning "\n" into "\r\n"; drops what does not fit (whole log line
 * granularity is not guaranteed). Returns bytes stored. */
uint32_t cring_put_crlf(cring_t *r, const char *s, uint32_t n);
uint32_t cring_get(cring_t *r, char *out, uint32_t max);
uint32_t cring_take_dropped(cring_t *r);

typedef enum {
    CMD_NONE, CMD_EMPTY, CMD_HELP, CMD_VERSION, CMD_DFU, CMD_UNKNOWN, CMD_BADARG,
    /* radio settings, applied by the main loop; value in cline_t.arg */
    CMD_GAIN, CMD_ATT, CMD_LNA, CMD_MIXER, CMD_PGABOOST, CMD_TUNE,
    CMD_TONE, CMD_SPK, CMD_CODEC, CMD_OUT, CMD_PREAMP, CMD_MODE, CMD_UTC, CMD_PRESEL,
    CMD_STATUS, CMD_SAVE, CMD_FRAM, CMD_FRAMSCAN, CMD_DEC, CMD_USBAUDIO, CMD_MYCALL, CMD_QTH,
    CMD_MEM,                                    /* arg = N (1..50) | (mode + 1) << 8 (0: clear), arg2 = Hz */
    CMD_CAT_FREQ, CMD_CAT_MODE, CMD_CAT_AF,     /* from the CAT port: arg = Hz / TS-480 mode / 0..255 */
    CMD_FLASHINFO,                              /* read-only: flash size, option bytes, bank status */
    CMD_NNBENCH,                                /* time one 8 s run of each neural decoder's network */
    CMD_NRBENCH,                                /* time the voice NR network */
    CMD_HOPTEST,                                /* retune timing: arg = hop in kHz */
    CMD_IQSHAPE,                                /* noise floor across the I/Q band */
    CMD_AR,                                     /* play the power-off AR prosign (no power-off) */
    CMD_EMI,                                    /* display/touch noise sources on or off (bench): arg = bits */
    CMD_HANGTEST,                               /* test the watchdog: 1 = the main task hangs, 2 = with interrupts off */
    CMD_DCCAL,                                  /* tuner DC offset calibration: arg = mode (0..7) | 8 speed-up */
    CMD_MON,                                    /* signal monitor: arg 0 list, then UI_MON_ON / _OFF / _CLEAR / _SPUR / _UNSPUR (1..5), 6 the spurs */
    CMD_SCAN,                                   /* monitor scan: arg 0 state, 1 off, 2 listen, 3 resume; >= 10: from kHz, arg2 to kHz */
    CMD_HEAP,                                   /* the heap's blocks, in address order (FT8 needs ~328 KB in one piece) */
    CMD_COAST,                                  /* coastline file in flash bank 2: arg 0 status, 1 erase, >= 64 load N bytes */
} cmd_t;

typedef struct {
    char line[24];
    uint8_t n;
    bool overflow;
    int32_t arg;                 /* argument of the last command (number, or on=1/off=0) */
    int32_t arg2;                /* second argument (codec R V) */
} cline_t;

void  cline_init(cline_t *c);
/* feed one received byte; returns CMD_NONE until a line ends. A radio command
 * with a missing or out-of-range argument returns CMD_BADARG. */
cmd_t cline_feed(cline_t *c, char ch);

extern const char CONSOLE_HELP[];
#endif
