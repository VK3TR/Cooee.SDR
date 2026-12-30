/* rtos.c — FreeRTOS glue (branch freertos-port, docs/FREERTOS-PORT.md).
 *
 * Tick: SysTick stays the board's 1 kHz interrupt at priority 2 (board_millis, the UTC clock,
 * the USB pump), above the SAI DMA (3) so no millisecond is ever lost while the receive chain
 * runs (up to about 2 ms at a stretch). It pends a software interrupt at the kernel priority
 * (15, the CEC vector: no CEC on this board) that advances the kernel's tick count to
 * board_millis, so a tick held back by a long interrupt is caught up, not lost.
 *
 * Stacks: the DTCM stack area (_ebss .. _estack, about 18 KB, the bare-metal firmware's one
 * stack) is divided: the top RTOS_MSP_BYTES stay the main stack (MSP: the boot code, then all
 * interrupts), the rest below is the stack of the task rtos_start() makes ("ui", the main loop). No RAM moves.
 *
 * Heap: newlib malloc (AXI SRAM, hal/syscalls.c) stays the only heap; __malloc_lock
 * suspends the scheduler so tasks can share it. The kernel itself allocates nothing.
 *
 * Watchdog supervisor (phase 2): the IWDG (about 8 s) is kicked only by the `wdog` task, at
 * the highest priority, every 250 ms, and only while every registered task has checked in
 * (wdg_kick()) within its own limit. A task that misses is recorded before the reset (name,
 * time since its last check-in, and the PC and LR saved in its context when it was last
 * switched out), so `status` shows where it hung. A hang inside an interrupt, or with
 * interrupts off, stops the `wdog` task too: then the IWDG resets alone, as before ("watchdog
 * (hang)" with no record), which itself says the hang was not in a task. */
#include "hal.h"
#include "FreeRTOS.h"
#include "task.h"
#include <reent.h>
#include <stdio.h>
#include "task_name.h"

#define KTICK_IRQn       CEC_IRQn
#define KTICK_IRQHandler CEC_IRQHandler
#define RTOS_MSP_BYTES   7168u      /* interrupts, worst nesting from -fcallgraph-info=su (2026-12-27): USB pump (15)
                                     * 720 B, encoder (4), SAI DMA (3) 4996 B with the neural NR, OTG/SysTick (2)
                                     * 232 B, plus four 104 B FPU exception frames = about 6.4 KB */

extern uint32_t _ebss, _estack;
static volatile bool s_kt_on;
static uint32_t s_kt;               /* board_millis() the kernel has counted up to */
static volatile uint32_t s_kt_runs;  /* KTICK entries (a stalled tick: did it run at all?) */
static StaticTask_t s_main_tcb;
static TaskHandle_t s_main;
static uint32_t *s_msp_floor;       /* the lowest address of the main stack (MSP) */

/* ---- per-task CPU time: cycles between switch-in and switch-out (interrupts inside included) ---- */
#define CPU_SLOTS 9                 /* ui (the main loop), four added tasks (rtos_task_add), one spawned (rtos_task_spawn),
                                     * wdog, idle, other */
#define CPU_SPAWN 5
#define CPU_WDOG  6
#define CPU_IDLE  7
static uint32_t s_cpu_at, s_cpu[CPU_SLOTS];
static TaskHandle_t s_cpu_h[CPU_SLOTS - 1];
static const char *s_cpu_name[CPU_SLOTS] = { "ui", "-", "-", "-", "-", "-", "wdog", "idle", "other" };
void rtos_trace_in(void) { s_cpu_at = DWT->CYCCNT; }
void rtos_trace_out(void)
{
    const TaskHandle_t me = xTaskGetCurrentTaskHandle();
    int i = 0;
    while (i < CPU_SLOTS - 1 && s_cpu_h[i] != me) ++i;
    s_cpu[i] += DWT->CYCCNT - s_cpu_at;
}
/* "main 12.3%, deco 40.1%, ..." since the last call (call every few seconds: 32-bit cycle counts) */
void rtos_cpu_report(char *out, unsigned n, uint32_t window_ms)
{
    if (!s_cpu_h[CPU_IDLE]) s_cpu_h[CPU_IDLE] = xTaskGetIdleTaskHandle();
    uint32_t c[CPU_SLOTS];
    taskENTER_CRITICAL();
    for (int i = 0; i < CPU_SLOTS; ++i) { c[i] = s_cpu[i]; s_cpu[i] = 0; }
    taskEXIT_CRITICAL();
    const float tot = (float)clock_cpu_hz() / 1000.0f * (float)window_ms / 100.0f;
    int k = 0;
    float sum = 0;
    for (int i = 0; i < CPU_SLOTS && k < (int)n; ++i) {
        sum += (float)c[i];
        if (s_cpu_name[i][0] != '-')
            k += snprintf(out + k, n - (unsigned)k, "%s%s %.1f%%", i ? ", " : "", s_cpu_name[i], (double)(c[i] / tot));
    }
    /* DWT CYCCNT stops while the core sleeps in __WFI (idle hook), so the rest of the window is sleep.
     * "idle" above is the idle task awake: the interrupts that land while it is current */
    if (k < (int)n) snprintf(out + k, n - (unsigned)k, ", asleep %.1f%%", (double)(100.0f - sum / tot));
}
static void cpu_slot(int i, TaskHandle_t h) { s_cpu_h[i] = h; }
static void cpu_slot_add(TaskHandle_t h, const char *name)     /* slots 1-4, in the order the tasks are made */
{
    for (int i = 1; i <= 4; ++i) if (!s_cpu_h[i]) { s_cpu_h[i] = h; s_cpu_name[i] = name; return; }
}

/* ---- watchdog supervisor ---- */
#define WD_SLOTS     6
#define WD_PERIOD_MS 250u
typedef struct {
    const char *name;
    TaskHandle_t h;
    StaticTask_t *tcb;
    uint32_t limit_ms;
    volatile uint32_t seen;          /* board_millis() of the last check-in */
    volatile bool armed;             /* checked only while armed (a task waiting for work cannot check in) */
} wd_slot_t;
static wd_slot_t s_wd[WD_SLOTS];
static int s_wd_n;
static StaticTask_t s_wd_tcb;
__attribute__((section(".itcm_bss"))) static StackType_t s_wd_stack[256];   /* ITCM: DTCM is for the big stacks */

static void wd_register(TaskHandle_t h, StaticTask_t *tcb, const char *name, uint32_t limit_ms)
{
    if (s_wd_n >= WD_SLOTS) return;
    s_wd[s_wd_n] = (wd_slot_t){ name, h, tcb, limit_ms, board_millis(), true };
    s_wd_n++;
}

/* the PC and LR a switched-out task resumes at: its context as the CM4F port's PendSV saved it,
 * from pxTopOfStack (the TCB's first word) up: r4-r11, EXC_RETURN, s16-s31 if the task used the
 * FPU (EXC_RETURN bit 4 clear), then the hardware frame r0-r3, r12, LR, PC, xPSR */
static void wd_task_pc(const StaticTask_t *tcb, uint32_t *pc, uint32_t *lr)
{
    const uint32_t *sp = *(uint32_t *const *)tcb;
    const uint32_t *hw = sp + 9 + ((sp[8] & 0x10u) ? 0 : 16);
    *lr = hw[5]; *pc = hw[6];
}

static void wd_task(void *arg)
{
    (void)arg;
    TickType_t wake = xTaskGetTickCount();
    for (;;) {
        const uint32_t now = board_millis();
        for (int i = 0; i < s_wd_n; ++i) {
            const uint32_t late = now - s_wd[i].seen;
            if (s_wd[i].armed && late > s_wd[i].limit_ms) {
                uint32_t pc, lr;
                wd_task_pc(s_wd[i].tcb, &pc, &lr);
                const uint32_t n = task_name_pack(s_wd[i].name);
                fault_task_hang(n, late, pc, lr);          /* records and resets */
            }
        }
        IWDG1->KR = 0xAAAA;
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(WD_PERIOD_MS));
    }
}

/* wdg_kick() from a task: that task checks in (before the scheduler: the IWDG directly) */
void rtos_checkin(void)
{
    if (xTaskGetSchedulerState() == taskSCHEDULER_NOT_STARTED) { IWDG1->KR = 0xAAAA; return; }
    const TaskHandle_t me = xTaskGetCurrentTaskHandle();
    for (int i = 0; i < s_wd_n; ++i) if (s_wd[i].h == me) { s_wd[i].seen = board_millis(); return; }
}

/* the calling task's supervision on (its limit counts from now) or off (it waits for work) */
void rtos_wd_arm(bool on)
{
    const TaskHandle_t me = xTaskGetCurrentTaskHandle();
    for (int i = 0; i < s_wd_n; ++i) if (s_wd[i].h == me) { s_wd[i].seen = board_millis(); s_wd[i].armed = on; return; }
}

void rtos_sleep_ms(uint32_t ms) { vTaskDelay(pdMS_TO_TICKS(ms)); }

/* board_delay_ms in a task: sleep, so the tasks below run (the beeps, the LCD and touch waits, the
 * power-off sequence spun in the ui task). Not before the scheduler runs, in an interrupt, with
 * interrupts masked (board_power_off) or in a critical section: false, and the caller spins. One
 * tick more than asked, since the first may come at once: drivers need at least ms. */
bool rtos_delay_ms(uint32_t ms)
{
    if (xTaskGetSchedulerState() != taskSCHEDULER_RUNNING || __get_IPSR() != 0u || __get_PRIMASK() != 0u || __get_BASEPRI() != 0u)
        return false;
    vTaskDelay(pdMS_TO_TICKS(ms) + 1u);
    return true;
}

void vApplicationIdleHook(void) { __WFI(); }   /* DMA and peripherals run on in Sleep (from GALENA SDR by Selenium2106) */

/* another supervised task (before rtos_start): stack and TCB from the caller, its limit while armed */
void *rtos_task_add(void (*fn)(void *), const char *name, unsigned long prio, void *stack, uint32_t stack_bytes,
                    void *tcb, uint32_t limit_ms, bool armed)
{
    TaskHandle_t h = xTaskCreateStatic(fn, name, stack_bytes / sizeof(StackType_t), NULL, prio, (StackType_t *)stack,
                                       (StaticTask_t *)tcb);
    wd_register(h, (StaticTask_t *)tcb, name, limit_ms);
    s_wd[s_wd_n - 1].armed = armed;
    cpu_slot_add(h, name);
    return h;
}

/* A supervised task made while the scheduler runs (one at a time: M17 voice), with its stack and TCB
 * from the caller (the heap: held only while the feature runs). Starts unarmed (waiting for work).
 * NULL if a slot is taken. It runs no sooner than the caller lets it (it is made in a critical
 * section, with its watchdog slot). */
void *rtos_task_spawn(void (*fn)(void *), const char *name, unsigned long prio, void *stack, uint32_t stack_bytes,
                      void *tcb, void *arg, uint32_t limit_ms)
{
    TaskHandle_t h = NULL;
    const bool up = xTaskGetSchedulerState() != taskSCHEDULER_NOT_STARTED;   /* at boot (the saved decoder): no critical section */
    if (up) taskENTER_CRITICAL();
    if (s_wd_n < WD_SLOTS && !s_cpu_h[CPU_SPAWN]) {
        h = xTaskCreateStatic(fn, name, stack_bytes / sizeof(StackType_t), arg, prio, (StackType_t *)stack, (StaticTask_t *)tcb);
        wd_register(h, (StaticTask_t *)tcb, name, limit_ms);
        s_wd[s_wd_n - 1].armed = false;
        s_cpu_h[CPU_SPAWN] = h; s_cpu_name[CPU_SPAWN] = name;
    }
    if (up) taskEXIT_CRITICAL();
    return h;
}

/* deletes a spawned task (from another task): out of the watchdog and CPU slots, then gone. Its stack
 * and TCB may be freed when this returns (a static task deleted by another is not referenced again).
 * The task must hold no lock: one that only waits for notifications and computes is fine. */
void rtos_task_remove(void *task)
{
    TaskHandle_t h = (TaskHandle_t)task;
    if (!h) return;
    const bool up = xTaskGetSchedulerState() != taskSCHEDULER_NOT_STARTED;
    if (up) taskENTER_CRITICAL();
    for (int i = 0; i < s_wd_n; ++i)
        if (s_wd[i].h == h) { for (int j = i; j + 1 < s_wd_n; ++j) s_wd[j] = s_wd[j + 1]; s_wd_n--; break; }
    if (s_cpu_h[CPU_SPAWN] == h) { s_cpu_h[CPU_SPAWN] = NULL; s_cpu_name[CPU_SPAWN] = "-"; s_cpu[CPU_SPAWN] = 0; }
    vTaskDelete(h);
    if (up) taskEXIT_CRITICAL();
}

void rtos_systick(void) { if (s_kt_on) NVIC_SetPendingIRQ(KTICK_IRQn); }
static uint32_t s_runs_at50;        /* KTICK entries when a stall was 50 ms old */
uint32_t rtos_tick_runs_at50(void) { return s_runs_at50; }
bool rtos_tick_stalled(uint32_t now_ms, uint32_t *late_ms)
{
    if (!s_kt_on) return false;
    *late_ms = now_ms - s_kt;
    if (*late_ms == 50u) s_runs_at50 = s_kt_runs;
    return *late_ms > 3000u;                         /* the IWDG would reset at ~8 s with no record */
}
uint32_t rtos_tick_irq_state(void)
{
    return (uint32_t)NVIC_GetEnableIRQ(KTICK_IRQn) | (uint32_t)NVIC_GetPendingIRQ(KTICK_IRQn) << 1 |
           (uint32_t)NVIC_GetActive(KTICK_IRQn) << 2 | (NVIC_GetPriority(KTICK_IRQn) & 0xffu) << 8 | (uint32_t)s_kt_on << 16;
}

uint32_t rtos_tick_runs(void) { return s_kt_runs; }
uint32_t rtos_current_name4(void)                /* the running task's name, packed (a read only: from any interrupt) */
{
    return xTaskGetSchedulerState() == taskSCHEDULER_NOT_STARTED ? 0u : task_name_pack(pcTaskGetName(NULL));
}
void KTICK_IRQHandler(void)
{
    s_kt_runs++;
    const uint32_t now = board_millis();
    bool sw = false;
    while (s_kt != now) {
        s_kt++;
        const UBaseType_t m = portSET_INTERRUPT_MASK_FROM_ISR();
        if (xTaskIncrementTick() != pdFALSE) sw = true;
        portCLEAR_INTERRUPT_MASK_FROM_ISR(m);
    }
    if (sw) portYIELD_FROM_ISR(pdTRUE);
}

/* the port calls this from vTaskStartScheduler after it set SysTick and PendSV to the lowest
 * priority: SysTick keeps running as configured (hal/board.c) and goes back to 2 */
void vPortSetupTimerInterrupt(void)
{
    NVIC_SetPriority(SysTick_IRQn, 2);
    s_kt = board_millis();
    NVIC_SetPriority(KTICK_IRQn, configLIBRARY_LOWEST_INTERRUPT_PRIORITY);
    NVIC_ClearPendingIRQ(KTICK_IRQn);
    NVIC_EnableIRQ(KTICK_IRQn);
    s_kt_on = true;
}

void __malloc_lock(struct _reent *r)   { (void)r; if (xTaskGetSchedulerState() != taskSCHEDULER_NOT_STARTED) vTaskSuspendAll(); }
void __malloc_unlock(struct _reent *r) { (void)r; if (xTaskGetSchedulerState() != taskSCHEDULER_NOT_STARTED) (void)xTaskResumeAll(); }

void vApplicationStackOverflowHook(TaskHandle_t t, char *name)
{
    (void)t;
    fault_rtos(FAULT_RTOS_STACK, task_name_pack(name), 0);
}

void vApplicationGetIdleTaskMemory(StaticTask_t **tcb, StackType_t **stack, configSTACK_DEPTH_TYPE *depth)
{
    static StaticTask_t idle_tcb;
    static StackType_t idle_stack[configMINIMAL_STACK_SIZE];
    *tcb = &idle_tcb; *stack = idle_stack; *depth = configMINIMAL_STACK_SIZE;
}

void fault_rtos_assert(const char *file, int line) { fault_rtos(FAULT_RTOS_ASSERT, (uint32_t)line, (uint32_t)file); }

void rtos_start(void (*fn)(void *), const char *name, unsigned long prio)
{
    uint32_t *lo = (uint32_t *)(((uintptr_t)&_ebss + 7u) & ~7u);
    uint32_t *top = (uint32_t *)(((uintptr_t)&_estack - RTOS_MSP_BYTES) & ~7u);
    s_msp_floor = top;
    s_main = xTaskCreateStatic(fn, name, (uint32_t)(top - lo), NULL, prio, (StackType_t *)lo, &s_main_tcb);
    /* the main loop: 3 s (phase 3: the FT8/WSPR decodes run in their own task; its longest
     * waits, for a WSPR decode to stop or a bench command, check in) */
    wd_register(s_main, &s_main_tcb, name, 3000u);
    TaskHandle_t wd = xTaskCreateStatic(wd_task, "wdog", sizeof s_wd_stack / sizeof s_wd_stack[0], NULL,
                                        configMAX_PRIORITIES - 1, s_wd_stack, &s_wd_tcb);
    cpu_slot(0, s_main); cpu_slot(CPU_WDOG, wd);
    vTaskStartScheduler();
    for (;;) {}                     /* not reached */
}

uint32_t rtos_msp_floor(void) { return (uint32_t)(uintptr_t)s_msp_floor; }

/* the stack of the task rtos_start() makes ("ui"): bytes used at most, and its size */
uint32_t rtos_task_stack_used(void)
{
    if (!s_main) return 0;
    const uint32_t size = (uint32_t)((uintptr_t)s_msp_floor - (((uintptr_t)&_ebss + 7u) & ~7u));
    return size - (uint32_t)uxTaskGetStackHighWaterMark(s_main) * sizeof(StackType_t);
}
uint32_t rtos_task_stack_size(void)
{
    return s_main ? (uint32_t)((uintptr_t)s_msp_floor - (((uintptr_t)&_ebss + 7u) & ~7u)) : 0;
}
