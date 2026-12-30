/* spurs.h — the signal monitor's spur list in the FRAM (MONITOR > SPUR, ui/sigmon.h).
 * A record of its own in the last 384 bytes of the band plan's 1 KB area: the band plan's
 * blob is at most 16 + BP_BLOB_MAX = 592 bytes (0x4400-0x464F), so 0x4680-0x47FF is free
 * (VK3TR's choice, 2026-12-30: our own area, keeps the settings record's spare room).
 * Record: magic, version, length, CRC32, then per spur its Hz (u32) and half width (u16),
 * little-endian. Portable: the caller supplies the storage functions. */
#ifndef SPURS_H
#define SPURS_H
#include <stdint.h>
#include <stdbool.h>
#include "settings.h"
#include "band_plan.h"
#include "sigmon.h"

#define SPUR_FRAM_OFF  BP_SPUR_OFF                     /* from BP_FRAM_ADDR: 0x280 */
#define SPUR_FRAM_ADDR (BP_FRAM_ADDR + SPUR_FRAM_OFF)  /* 0x4680 */
#define SPUR_FRAM_SIZE (BP_FRAM_SIZE - SPUR_FRAM_OFF)  /* 384 bytes */
#define SPUR_REC_BYTES 6

/* SET_LOADED: s[0..*n-1]; SET_BLANK: none stored (*n = 0); SET_FOREIGN: the area holds something
 * else (do not write); SET_BAD_CRC: damaged (*n = 0, may be written) */
set_load_t spurs_load(set_read_fn rd, sigmon_spur_t *s, int *n);
bool spurs_save(set_write_fn wr, const sigmon_spur_t *s, int n);   /* n 0: an empty list */

#endif
