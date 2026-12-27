/* task_name.h — the hang and stack-overflow records keep a task's name in one RTC backup register:
 * its first 4 characters, one a byte. Unpacking stops at the first NUL, so a short name ("ui") does
 * not end the record's text after the name. Header only, so the host tests build it. */
#ifndef TASK_NAME_H
#define TASK_NAME_H
#include <stdint.h>

static inline uint32_t task_name_pack(const char *name)
{
    uint32_t n = 0;
    for (int k = 0; k < 4 && name[k]; ++k) n |= (uint32_t)(uint8_t)name[k] << (8 * k);
    return n;
}

/* out: up to 4 printable characters and a NUL; "?" when the register holds none */
static inline void task_name_unpack(uint32_t n, char out[5])
{
    int j = 0;
    for (int k = 0; k < 4; ++k) {
        const char c = (char)((n >> (8 * k)) & 0x7f);
        if (!c) break;
        out[j++] = c >= 0x20 && c < 0x7f ? c : '?';
    }
    if (!j) out[j++] = '?';
    out[j] = 0;
}
#endif
