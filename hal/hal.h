/* hal.h — Malahit DSP1 board support (STM32H743VIT6). Register-level CMSIS. */
#ifndef HAL_H
#define HAL_H
#include <stdint.h>
#include <stdbool.h>
#include "stm32h7xx.h"

/* ---- clocks (hal/clock.c) ----
 * HSE 22 MHz TCXO, PLL1 M11 N480 P2 -> 480 MHz (400 MHz on rev Y silicon)
 * PLL2 M11 N512 P25 -> 40.96 MHz -> SAI1 kernel -> Fs = 160 kHz (stock 1.10d)
 * USB from HSI48 (stock). */
#define HAL_SAI_FS_HZ 160000u
void     clock_init(void);
/* start-up steps that timed out (clock_init carries on with a fallback) */
#define CLOCK_FAIL_HSE     1u   /* TCXO did not start: PLLs from HSI */
#define CLOCK_FAIL_PLL     2u   /* PLLs did not lock from the TCXO: PLLs from HSI */
#define CLOCK_FAIL_PLL_HSI 4u   /* PLLs did not lock from HSI either: core on HSI, no PLLs */
#define CLOCK_FAIL_OTHER   8u   /* a power, flash, switch or HSI48 step */
uint32_t    clock_failures(void);
const char *clock_report(void);
uint32_t clock_cpu_hz(void);

/* ---- board (hal/board.c) ---- */
void     board_init(void);           /* GPIO for every confirmed pin */
void     board_delay_us(uint32_t us);/* DWT cycle counter */
void     board_delay_ms(uint32_t ms);
uint32_t board_millis(void);
/* flash bank 2 (hal/flash2.c, the coastline file): erase a sector 0..7, program 32-byte words
 * at an offset from 0x08100000; 0 = done, < 0 = error. Main loop only. */
int      flash2_erase_sector(int sector);
int      flash2_write(uint32_t off, const void *src, uint32_t n);
const uint8_t *flash2_base(void);
uint32_t flash2_size(void);
void     board_speaker(bool on);     /* PE1 Vspk_ON */
void     mpu_cache_init(void);       /* I/D cache on, D2 SRAM DMA region non-cacheable */

/* SysTick 1 kHz hook (app) */
void     app_tick_1khz(void);

/* ---- SAI1 + DMA2 (hal/sai_dma.c) ---- */
#define SAI_FRAMES 2048u             /* per DMA buffer (stock NDTR 4096 halfwords) */
/* Called from the RX DMA IRQ with the IQ buffer just filled (L=Q, R=I) and the
 * TX buffer that is free to be refilled with audio (stereo int16). */
void     app_sai_block(const int16_t *iq, int16_t *audio_out, uint32_t frames);
void     sai_dma_start(void);        /* stock order: DMA, then SAI B (slave), then SAI A */

/* ---- display + touch (hal/lcd_bus.c, hal/touch_i2c.c) ---- */
void     lcd_bus_init(void);
void     lcd_backlight(uint8_t percent);
void     lcd_bus_set_div(uint8_t mbr);
void     lcd_backlight_psc(uint16_t psc);            /* backlight PWM prescaler: 2 = 62.5 kHz */            /* display SPI clock: 0 = /2 (60 MHz) .. 3 = /16 */
void     touch_bus_init(void);

/* ---- input (hal/input.c) ---- */
#include "encoder.h"
extern encoder_t g_enc_tune, g_enc_vol;
void     input_init(bool reverse_tune, bool reverse_vol);
int32_t  input_take(encoder_t *e);          /* detents since last call, IRQ-safe */
void     knob_adc_init(void);                /* PA1 = ADC1 ch17 (knob-button ladder) */
uint16_t knob_adc_read(void);               /* 16-bit; classify with knob_code() */
bool     input_power_button(void);          /* PC13, high = pressed (bench 2026-12-12) */
uint16_t battery_adc_read(void);            /* PA0 = ADC1 ch16 */
uint32_t battery_mv(uint16_t raw);          /* assumed 1:2 divider (unverified) */

/* ---- FRAM (hal/fram.c), RTC (hal/rtc.c), power ---- */
bool     fram_init(void);
uint32_t fram_id(void);
bool     fram_read(uint16_t addr, void *dst, uint32_t n);
bool     fram_write(uint16_t addr, const void *src, uint32_t n);
bool     rtc_start(void);                   /* LSE + RTC as stock; false = no LSE */
bool     rtc_read_ms(int64_t *utc_ms);      /* false = calendar never set */
bool     rtc_write_ms(int64_t utc_ms);    /* to the ms; time of day without a date -> 2001-01-01 */
bool     rtc_ok(void);
/* The RTC's smooth calibration (RTC_CALR: 0.954 ppm steps, -487 .. +488 ppm): + speeds it up.
 * rtc_trim_ppm() reads back what the register holds (the step it rounded to). */
bool     rtc_set_trim_ppm(float ppm);
float    rtc_trim_ppm(void);
/* the sum of the steps rtc_write_ms() made (new time - the RTC's time before it), ms: a drift
 * measurement takes these off */
int64_t  rtc_steps_ms(void);
/* ---- crash/hang recovery (hal/fault.c) ---- */
bool     fault_last_crashed(void);         /* after fault_report(): last reset was a fault or the watchdog */
const char *fault_report(void);             /* last reset cause / recorded fault; clears it */
const char *fault_last2(void);              /* a stalled tick's second line, or "" */
const char *fault_last3(void);              /* and its third (two lines of text) */
const char *fault_last(void);               /* fault_report's line again, for "status" (a terminal opened late misses the boot) */
void     fault_regs(uint32_t r[5]);         /* the backup registers a fault or hang left (BKP3-7): kept across resets */
unsigned long heap_unclaimed(void);          /* heap above the current break (syscalls.c) */
/* the heap's blocks in address order (newlib-nano's chunks, a snapshot under the malloc lock):
 * offset from _heap_start, size with its header, used; returns how many (at most max), -1 if the
 * chain is broken */
typedef struct { uint32_t off, size; uint8_t used; } heap_chunk_t;
int heap_chunks(heap_chunk_t *out, int max);
/* the free chunk at the top of the heap (if any) back above the break; returns its bytes */
unsigned long heap_trim(void);
void     wdg_start(void);                   /* IWDG ~8 s */
void     wdg_kick(void);
void     stack_paint(void);
uint32_t fault_stack_used(void);
uint32_t fault_stack_size(void);
/* FreeRTOS glue (hal/rtos.c) */
#define FAULT_RTOS_ASSERT 0xFEu
#define FAULT_RTOS_STACK  0xFDu
#define FAULT_RTOS_HANG   0xFCu
#define FAULT_TICK_STALL  0xFBu
/* SysTick saw the RTOS tick (KTICK, the lowest priority) stall: what it interrupted, then reset */
void     fault_tick_stall(uint32_t late_ms, const uint32_t *frame, uint32_t irq_state);
bool     rtos_tick_stalled(uint32_t now_ms, uint32_t *late_ms);
uint32_t rtos_tick_irq_state(void);
uint32_t rtos_tick_runs(void);
uint32_t rtos_tick_runs_at50(void);
uint32_t rtos_current_name4(void);
void     fault_task_hang(uint32_t name4, uint32_t late_ms, uint32_t pc, uint32_t lr);
void     rtos_checkin(void);              /* wdg_kick() under FreeRTOS */
void     rtos_sleep_ms(uint32_t ms);      /* in a task only */
bool     rtos_delay_ms(uint32_t ms);      /* board_delay_ms: sleep if a task may (true), else false */
void     rtos_cpu_report(char *out, unsigned n, uint32_t window_ms);   /* per-task CPU since the last call */
void     rtos_wd_arm(bool on);            /* the calling task: supervised (true) or waiting for work */
void    *rtos_task_add(void (*fn)(void *), const char *name, unsigned long prio, void *stack, uint32_t stack_bytes,
                       void *tcb, uint32_t limit_ms, bool armed);
void    *rtos_task_spawn(void (*fn)(void *), const char *name, unsigned long prio, void *stack, uint32_t stack_bytes,
                         void *tcb, void *arg, uint32_t limit_ms);   /* while running; NULL if no slot */
void     rtos_task_remove(void *task);    /* a spawned task, from another task */
void     fault_rtos(uint32_t kind, uint32_t a, uint32_t b);
void     rtos_systick(void);
void     rtos_start(void (*fn)(void *), const char *name, unsigned long prio);
uint32_t rtos_msp_floor(void);          /* 0 before rtos_start */
uint32_t rtos_task_stack_used(void);
uint32_t rtos_task_stack_size(void);
/* ---- USB audio test boot (hal/usb_audio.c) ---- */
extern bool g_usb_audio;
void     usb_audio_boot_check(void);       /* before usb_init: one-shot flag -> audio layout + IWDG */
void     usb_audio_test_reboot(void);
void     usb_audio_enable(void);
void     usb_audio_push(const int16_t *lr, uint32_t frames, const float *audio, uint32_t n);
void     usb_audio_stats(uint32_t *iq_under, uint32_t *iq_over, uint32_t *au_under, uint32_t *au_over, bool *iq_on, bool *au_on);                      /* LSE running */
void     board_power_off(void);             /* MCU Standby, wake on the power button (stock) */
void     board_standby(void);               /* Standby now, wake-up pin 4 (PC13) armed */
void     board_off_check(void);             /* boot: a watchdog wake-up after power-off goes back to Standby */
const char *board_off_report(void);         /* boot log line after a power-off, or NULL */
void     board_boot_kind(bool *power_reset, bool *from_standby);   /* this boot's reset: power-on/brown-out; out of Standby */

/* ---- DFU bootloader entry (hal/dfu_boot.c) ---- */
void     dfu_boot_check(void);       /* first thing in main: PA1 held (or dfu_reboot) -> ROM DFU */
void     dfu_reboot(void);           /* restart straight into the ROM DFU bootloader */
const char *dfu_boot_pa1_reads(void);/* "1 1 1": what the power-on check read */

/* ---- USB serial log + console (hal/usb_cdc.c) ---- */
void     usb_init(void);             /* after board_init (needs SysTick) */
void     usb_task_start(void);       /* the "usb" task, before rtos_start (FreeRTOS port phase 5a) */
uint32_t usb_task_stack_used(void);
uint32_t usb_task_stack_size(void);
void     usb_tick_1khz(void);        /* from SysTick */
void     usb_log_write(const char *s, unsigned n);
bool     usb_take_request(int *cmd, int32_t *arg, int32_t *arg2);   /* console radio command (ui/console.h cmd_t) */
void     usb_cat_publish(uint32_t hz, int ts_mode, int smeter, int af); /* values CAT reads report */
#endif
