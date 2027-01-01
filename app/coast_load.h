/* coast_load.h — the coastline file into flash bank 2 over the USB console (app/coast_load.c).
 * "coast load N": the next N bytes on the console port are the file (tools/coast.py load), in
 * blocks of COAST_BLOCK bytes; after each the radio answers "coast: ok OFFSET" and only then
 * takes the next block, so the sender waits for it. "coast erase" blanks the bank, "coast"
 * reports. The USB task collects a block; the main loop erases (one 128 KB sector, ~1 s, when a
 * block starts one) and programs it, and checks the whole file (ui/coast.c) at the end. */
#ifndef COAST_LOAD_H
#define COAST_LOAD_H
#include <stdbool.h>
#include <stdint.h>

#define COAST_BLOCK 4096u

/* main loop */
void coast_cmd(int32_t arg);              /* console: 0 status, 1 erase, >= 64 load that many bytes */
void coast_work(uint32_t now_ms);         /* each pass: a block to program, a sector to erase */
const uint8_t *coast_file(void);          /* the file in bank 2 if it checks, else NULL (checked once) */

/* USB task */
bool     coast_rx_active(void);           /* console bytes go to the file, not the command line */
uint32_t coast_rx_room(void);             /* bytes it can take now (0: a block waits for the main loop) */
void     coast_rx_put(const uint8_t *b, uint32_t n);
#endif
