/* fault.c — crash and hang recovery (ours; stock behaviour not traced).
 *
 * - Hard/Mem/Bus/Usage faults: record PC, LR, CFSR, HFSR, fault address in RTC backup
 *   registers BKP2..BKP7, then reset. The next boot logs them (fault_report()).
 * - Independent watchdog IWDG1 (~8 s), fed by the main loop. A system reset stops it
 *   (bench 2026-12-12: the ROM DFU bootloader stayed up >6 s after `dfu` from a
 *   boot with the watchdog running), so DFU entry is unaffected.
 * - Stack high-water mark: the free stack is painted at boot; fault_stack_used()
 *   reports the deepest use seen.
 * Bench 2026-12-12: the radio hung once (no USB task, no CAT reply) during FT8 with
 * the default handler's endless loop; it needed a power cycle. This makes the next
 * one reset itself and say where it happened. */
#include "task_name.h"
#include "hal.h"
#include <stdio.h>

#define FAULT_MAGIC 0xFA017000u

static void bkp(void) { RCC->APB4ENR |= RCC_APB4ENR_RTCAPBEN; (void)RCC->APB4ENR; PWR->CR1 |= PWR_CR1_DBP; }

__attribute__((used)) void fault_record(uint32_t *frame, uint32_t exc)
{
    bkp();
    RTC->BKP2R = FAULT_MAGIC | (exc & 0xffu);
    RTC->BKP3R = frame[6];                         /* stacked PC */
    RTC->BKP4R = frame[5];                         /* stacked LR */
    RTC->BKP5R = SCB->CFSR;
    RTC->BKP6R = SCB->HFSR;
    RTC->BKP7R = (SCB->CFSR & 0x8000u) ? SCB->BFAR : (SCB->CFSR & 0x80u) ? SCB->MMFAR : 0;
    __DSB();
    NVIC_SystemReset();
}

/* a failed FreeRTOS check or a task stack overflow (hal/rtos.c): recorded like a fault, then reset.
 * The exception field holds the kind (0xFE check: a = line, b = the file name's address in flash;
 * 0xFD stack overflow: a = the task name's first 4 characters). */
void fault_rtos(uint32_t kind, uint32_t a, uint32_t b)
{
    __disable_irq();
    bkp();
    RTC->BKP2R = FAULT_MAGIC | (kind & 0xffu);
    RTC->BKP3R = a;
    RTC->BKP4R = b;
    RTC->BKP5R = RTC->BKP6R = RTC->BKP7R = 0;
    __DSB();
    NVIC_SystemReset();
}

/* the watchdog supervisor found a task that stopped checking in (hal/rtos.c) */
void fault_task_hang(uint32_t name4, uint32_t late_ms, uint32_t pc, uint32_t lr)
{
    __disable_irq();
    bkp();
    RTC->BKP2R = FAULT_MAGIC | FAULT_RTOS_HANG;
    RTC->BKP3R = pc;
    RTC->BKP4R = lr;
    RTC->BKP5R = name4;
    RTC->BKP6R = late_ms;
    RTC->BKP7R = 0;
    __DSB();
    NVIC_SystemReset();
}

/* The watchdog task wakes on the RTOS tick, which KTICK (the lowest priority) advances; SysTick
 * (priority 2) only pends it. If KTICK cannot run (a critical section left on, or the interrupts
 * above it busy all the time) the RTOS stops and the IWDG resets the radio 8 s later with no record
 * (on the radio, 2026-12-30: "watchdog (hang)", the fault registers unchanged, while CAT still
 * answered from the USB interrupt). SysTick notices first and records what it interrupted, KTICK's
 * state and the USB core's interrupts: that record found the endless TXFE interrupt of the mirror
 * endpoint (hal/cdc_tx_guard.h). */
void fault_tick_stall(uint32_t late_ms, const uint32_t *frame, uint32_t irq_state)
{
    const uint32_t icsr = SCB->ICSR;
    __disable_irq();
    bkp();
    RTC->BKP2R = FAULT_MAGIC | FAULT_TICK_STALL;
    RTC->BKP3R = frame[6];                          /* PC */
    RTC->BKP4R = icsr;                              /* VECTPENDING, RETTOBASE, ISRPENDING */
    RTC->BKP5R = irq_state;                         /* KTICK: bit 0 enabled, 1 pending, 2 active, 8-15 priority, 16 on (rtos.c) */
    RTC->BKP6R = late_ms;
    RTC->BKP7R = (frame[7] & 0x1ffu) | (__get_BASEPRI() & 0xffu) << 16;   /* the interrupted exception number, BASEPRI */
    RTC->BKP16R = rtos_tick_runs();                 /* KTICK entries: did it run at all? */
    RTC->BKP17R = rtos_tick_runs_at50();             /* the same 50 ms into the stall: equal = never entered since */
    RTC->BKP18R = board_millis();
    RTC->BKP19R = __get_CONTROL() | __get_FAULTMASK() << 8 | (uint32_t)(SCB->AIRCR & 0x700u) << 8;
    RTC->BKP20R = rtos_current_name4();
    for (int i = 0; i < 5; ++i) { (&RTC->BKP21R)[i] = NVIC->IABR[i]; }   /* active interrupts */
    {   /* the USB core (OTG_FS, priority 2): which of its interrupts is asserted and unmasked */
        const volatile uint32_t *u = (const volatile uint32_t *)USB2_OTG_FS_PERIPH_BASE;
        RTC->BKP26R = u[0x14 / 4];                  /* GINTSTS */
        RTC->BKP27R = u[0x18 / 4];                  /* GINTMSK */
        RTC->BKP28R = u[0x818 / 4];                 /* DAINT */
        RTC->BKP29R = u[0x81C / 4];                 /* DAINTMSK */
        RTC->BKP30R = NVIC->ISPR[0] | NVIC->ISPR[3];   /* pending: IRQs 0-31 and 96-127 folded */
    }
    __DSB();
    NVIC_SystemReset();
}

#define FAULT_ENTRY(name) \
    __attribute__((naked)) void name(void) { \
        __asm volatile("tst lr, #4\n ite eq\n mrseq r0, msp\n mrsne r0, psp\n mrs r1, ipsr\n b fault_record\n"); }
FAULT_ENTRY(HardFault_Handler)
FAULT_ENTRY(MemManage_Handler)
FAULT_ENTRY(BusFault_Handler)
FAULT_ENTRY(UsageFault_Handler)

static char s_why[160];
static char s_why2[100];   /* a second line for a stalled tick */
static char s_why3[220];   /* and a third */
static bool s_crashed;

bool fault_last_crashed(void) { return s_crashed; }
const char *fault_last(void) { return s_why[0] ? s_why : "last reset: not reported yet"; }
const char *fault_last2(void) { return s_why2; }
const char *fault_last3(void) { return s_why3; }
void fault_regs(uint32_t r[5])
{
    r[0] = RTC->BKP3R; r[1] = RTC->BKP4R; r[2] = RTC->BKP5R; r[3] = RTC->BKP6R; r[4] = RTC->BKP7R;
}

const char *fault_report(void)
{
    bkp();
    uint32_t rsr = RCC->RSR;
    const char *cause = (rsr & RCC_RSR_IWDG1RSTF) ? "watchdog (hang)" : (rsr & RCC_RSR_SFTRSTF) ? "software reset" :
                        (rsr & RCC_RSR_BORRSTF) ? "power on / brown-out" : (rsr & RCC_RSR_PINRSTF) ? "reset pin" : "other";
    s_crashed = (rsr & RCC_RSR_IWDG1RSTF) != 0;
    RCC->RSR |= RCC_RSR_RMVF;
    const uint32_t kind = RTC->BKP2R & 0xffu;
    if ((RTC->BKP2R & 0xffffff00u) == FAULT_MAGIC && kind == FAULT_RTOS_ASSERT) {
        const uint32_t f = RTC->BKP4R;           /* a string in this image's flash, if the image is the same */
        const bool ok = f >= 0x08000000u && f < 0x08100000u;
        snprintf(s_why, sizeof s_why, "last reset: RTOS check failed at %s:%lu", ok ? (const char *)f : "?", (unsigned long)RTC->BKP3R);
        RTC->BKP2R = 0;
        s_crashed = true;
    } else if ((RTC->BKP2R & 0xffffff00u) == FAULT_MAGIC && kind == FAULT_RTOS_HANG) {
        char nm[5]; task_name_unpack(RTC->BKP5R, nm);   /* stops at a NUL: "ui" is 2 characters */
        snprintf(s_why, sizeof s_why, "last reset: HANG, task %s no check-in for %lu ms, at PC %08lx LR %08lx", nm,
                 (unsigned long)RTC->BKP6R, (unsigned long)RTC->BKP3R, (unsigned long)RTC->BKP4R);
        RTC->BKP2R = 0;
        s_crashed = true;
    } else if ((RTC->BKP2R & 0xffffff00u) == FAULT_MAGIC && kind == FAULT_TICK_STALL) {
        snprintf(s_why, sizeof s_why, "last reset: RTOS tick stalled %lu ms; interrupted PC %08lx ICSR %08lx, exception %lu, BASEPRI %02lx, KTICK %08lx",
                 (unsigned long)RTC->BKP6R, (unsigned long)RTC->BKP3R, (unsigned long)RTC->BKP4R, (unsigned long)(RTC->BKP7R & 0x1ffu),
                 (unsigned long)((RTC->BKP7R >> 16) & 0xffu), (unsigned long)RTC->BKP5R);
        RTC->BKP2R = 0;
        s_crashed = true;
        char nm[5]; task_name_unpack(RTC->BKP20R, nm);
        snprintf(s_why2, sizeof s_why2, "  KTICK runs %lu (%lu at 50 ms), ms %lu, CONTROL/FAULTMASK/PRIGROUP %06lx, task %s",
                 (unsigned long)RTC->BKP16R, (unsigned long)RTC->BKP17R, (unsigned long)RTC->BKP18R, (unsigned long)RTC->BKP19R, nm);
        snprintf(s_why3, sizeof s_why3, "  IABR %08lx %08lx %08lx %08lx %08lx\n  USB GINTSTS %08lx GINTMSK %08lx DAINT %08lx DAINTMSK %08lx  ISPR %08lx",
                 (unsigned long)RTC->BKP21R, (unsigned long)RTC->BKP22R, (unsigned long)RTC->BKP23R, (unsigned long)RTC->BKP24R, (unsigned long)RTC->BKP25R,
                 (unsigned long)RTC->BKP26R, (unsigned long)RTC->BKP27R, (unsigned long)RTC->BKP28R, (unsigned long)RTC->BKP29R, (unsigned long)RTC->BKP30R);
    } else if ((RTC->BKP2R & 0xffffff00u) == FAULT_MAGIC && kind == FAULT_RTOS_STACK) {
        char nm[5]; task_name_unpack(RTC->BKP3R, nm);
        snprintf(s_why, sizeof s_why, "last reset: stack overflow in task %s", nm);
        RTC->BKP2R = 0;
        s_crashed = true;
    } else if ((RTC->BKP2R & 0xffffff00u) == FAULT_MAGIC) {
        snprintf(s_why, sizeof s_why, "last reset: FAULT (exception %lu) at PC %08lx LR %08lx CFSR %08lx HFSR %08lx addr %08lx",
                 (unsigned long)(RTC->BKP2R & 0xffu), (unsigned long)RTC->BKP3R, (unsigned long)RTC->BKP4R,
                 (unsigned long)RTC->BKP5R, (unsigned long)RTC->BKP6R, (unsigned long)RTC->BKP7R);
        RTC->BKP2R = 0;
        s_crashed = true;
    } else {
        snprintf(s_why, sizeof s_why, "last reset: %s", cause);
    }
    return s_why;
}

/* ---- watchdog ---- */
void wdg_start(void)
{
    IWDG1->KR = 0xCCCC;
    IWDG1->KR = 0x5555;
    IWDG1->PR = 5;                                   /* LSI ~32 kHz / 128 */
    IWDG1->RLR = 2000;                               /* ~8 s */
    for (uint32_t t = 0; IWDG1->SR && t < 1000000u; ++t) {}
    IWDG1->KR = 0xAAAA;
}
void wdg_kick(void) { rtos_checkin(); }          /* FreeRTOS: the calling task checks in (hal/rtos.c) */

/* ---- stack high-water mark ---- */
extern uint32_t _ebss, _estack;
#define PAINT 0x5AC0FFEEu
void stack_paint(void)
{
    uint32_t sp; __asm volatile("mov %0, sp" : "=r"(sp));
    for (uint32_t *p = &_ebss; (uint32_t)p < sp - 64u; ++p) *p = PAINT;
}
/* the main stack (MSP) only: under FreeRTOS the area below rtos_msp_floor() is the main task's */
static const uint32_t *stack_floor(void) { uint32_t f = rtos_msp_floor(); return f ? (const uint32_t *)f : &_ebss; }
uint32_t fault_stack_used(void)
{
    const uint32_t *p = stack_floor();
    while (p < &_estack && *p == PAINT) ++p;
    return (uint32_t)((uintptr_t)&_estack - (uintptr_t)p);
}
uint32_t fault_stack_size(void) { return (uint32_t)((uintptr_t)&_estack - (uintptr_t)stack_floor()); }
