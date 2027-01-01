/* flash2.c — erase and program flash bank 2 (0x08100000, 8 sectors of 128 KB), for the
 * coastline file (ui/coast.h, app/coast_load.c). Bank 1, where this code runs, is never
 * touched: every address is checked against bank 2. RM0433 4.3.9 (programming: one 256-bit
 * flash word at a time, PG set, 8 words written, then QW clears) and 4.3.10 (sector erase:
 * SER, SNB, START). Parallelism x64 (PSIZE 3) at 3.3 V. The bank was measured blank as the
 * stock firmware left it, its protection off (console flashinfo), and an erase of sector 8
 * took ~0.9 s (docs/BENCH-BRINGUP.md, 2026-12-15). Called from the main loop only. */
#include "hal.h"
#include <string.h>

#define B2_BASE 0x08100000u
#define B2_SIZE 0x00100000u
#define ERRS (FLASH_SR_WRPERR | FLASH_SR_PGSERR | FLASH_SR_STRBERR | FLASH_SR_INCERR | FLASH_SR_OPERR)

static void unlock(void)
{
    if (FLASH->CR2 & FLASH_CR_LOCK) { FLASH->KEYR2 = 0x45670123u; FLASH->KEYR2 = 0xCDEF89ABu; }
}
static void lock(void) { FLASH->CR2 |= FLASH_CR_LOCK; }

static int wait_done(uint32_t limit_ms)
{
    const uint32_t t0 = board_millis();
    while (FLASH->SR2 & (FLASH_SR_QW | FLASH_SR_BSY)) {
        if (board_millis() - t0 > limit_ms) return -1;
        if (!rtos_delay_ms(1)) board_delay_us(50);
    }
    const uint32_t e = FLASH->SR2 & ERRS;
    if (e) { FLASH->CCR2 = e; return -2; }
    return 0;
}

static void drop_cache(uint32_t addr, uint32_t n)
{
    SCB_InvalidateDCache_by_Addr((void *)(addr & ~31u), (int32_t)((n + (addr & 31u) + 31u) & ~31u));
}

int flash2_erase_sector(int s)
{
    if (s < 0 || s > 7) return -3;
    if (wait_done(100) < 0) return -4;
    unlock();
    FLASH->CCR2 = ERRS;
    FLASH->CR2 = (FLASH->CR2 & ~(FLASH_CR_SNB | FLASH_CR_PSIZE | FLASH_CR_PG)) | FLASH_CR_SER |
                 ((uint32_t)s << FLASH_CR_SNB_Pos) | (3u << FLASH_CR_PSIZE_Pos);
    FLASH->CR2 |= FLASH_CR_START;
    const int r = wait_done(6000);                   /* typ. ~1 s for 128 KB */
    FLASH->CR2 &= ~FLASH_CR_SER;
    lock();
    drop_cache(B2_BASE + (uint32_t)s * 0x20000u, 0x20000u);
    return r;
}

int flash2_write(uint32_t off, const void *src, uint32_t n)
{
    if ((off & 31u) || (n & 31u) || off >= B2_SIZE || n > B2_SIZE - off) return -3;
    if (wait_done(100) < 0) return -4;
    unlock();
    FLASH->CCR2 = ERRS;
    FLASH->CR2 = (FLASH->CR2 & ~(FLASH_CR_SER | FLASH_CR_PSIZE)) | FLASH_CR_PG | (3u << FLASH_CR_PSIZE_Pos);
    int r = 0;
    const uint8_t *s = src;
    for (uint32_t i = 0; i < n && !r; i += 32u) {
        volatile uint32_t *d = (volatile uint32_t *)(B2_BASE + off + i);
        for (int k = 0; k < 8; ++k) {
            uint32_t w; memcpy(&w, s + i + 4u * (uint32_t)k, 4);
            d[k] = w;
        }
        __ISB(); __DSB();
        r = wait_done(10);
    }
    FLASH->CR2 &= ~FLASH_CR_PG;
    lock();
    drop_cache(B2_BASE + off, n);
    return r;
}

const uint8_t *flash2_base(void) { return (const uint8_t *)B2_BASE; }
uint32_t flash2_size(void) { return B2_SIZE; }
