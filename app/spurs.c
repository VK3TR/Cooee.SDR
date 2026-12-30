/* spurs.c — the spur list's FRAM record (spurs.h) */
#include "spurs.h"
#include <string.h>

_Static_assert(16 + BP_BLOB_MAX <= SPUR_FRAM_OFF, "the band plan's record must end before the spurs'");
_Static_assert(16 + SIGMON_SPUR_CAP * SPUR_REC_BYTES <= SPUR_FRAM_SIZE, "the spur record must fit its area");

typedef struct { uint32_t magic, version, len, crc; } sp_hdr_t;
#define SPUR_MAGIC 0x31525053u                         /* "SPR1" */

static bool blank(const uint8_t *p, uint32_t n)
{
    bool z = true, f = true;
    for (uint32_t i = 0; i < n; ++i) { z &= p[i] == 0x00; f &= p[i] == 0xff; }
    return z || f;
}

set_load_t spurs_load(set_read_fn rd, sigmon_spur_t *s, int *n)
{
    *n = 0;
    sp_hdr_t h;
    if (!rd(SPUR_FRAM_ADDR, &h, sizeof h)) return SET_IO_ERROR;
    if (h.magic != SPUR_MAGIC) {
        uint8_t area[64];
        for (uint32_t a = 0; a < SPUR_FRAM_SIZE; a += sizeof area) {
            if (!rd((uint16_t)(SPUR_FRAM_ADDR + a), area, sizeof area)) return SET_IO_ERROR;
            if (!blank(area, sizeof area)) return SET_FOREIGN;
        }
        return SET_BLANK;
    }
    if (h.version != 1 || h.len % SPUR_REC_BYTES || h.len > SIGMON_SPUR_CAP * SPUR_REC_BYTES) return SET_BAD_CRC;
    uint8_t b[SIGMON_SPUR_CAP * SPUR_REC_BYTES];
    if (h.len && !rd(SPUR_FRAM_ADDR + sizeof h, b, h.len)) return SET_IO_ERROR;
    if (settings_crc32(b, h.len) != h.crc) return SET_BAD_CRC;
    for (uint32_t k = 0; k < h.len / SPUR_REC_BYTES; ++k) {
        const uint8_t *p = b + k * SPUR_REC_BYTES;
        s[k].hz = (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
        s[k].half_hz = (uint16_t)(p[4] | p[5] << 8);
        s[k].spare = 0;
    }
    *n = (int)(h.len / SPUR_REC_BYTES);
    return SET_LOADED;
}

bool spurs_save(set_write_fn wr, const sigmon_spur_t *s, int n)
{
    if (n < 0) n = 0;
    if (n > SIGMON_SPUR_CAP) n = SIGMON_SPUR_CAP;
    uint8_t b[SIGMON_SPUR_CAP * SPUR_REC_BYTES] = {0};
    for (int k = 0; k < n; ++k) {
        uint8_t *p = b + k * SPUR_REC_BYTES;
        p[0] = (uint8_t)s[k].hz; p[1] = (uint8_t)(s[k].hz >> 8); p[2] = (uint8_t)(s[k].hz >> 16); p[3] = (uint8_t)(s[k].hz >> 24);
        p[4] = (uint8_t)s[k].half_hz; p[5] = (uint8_t)(s[k].half_hz >> 8);
    }
    const uint32_t len = (uint32_t)n * SPUR_REC_BYTES;
    const sp_hdr_t h = { SPUR_MAGIC, 1, len, settings_crc32(b, len) };
    return (!len || wr(SPUR_FRAM_ADDR + sizeof h, b, len)) && wr(SPUR_FRAM_ADDR, &h, sizeof h);   /* payload first, header last */
}
