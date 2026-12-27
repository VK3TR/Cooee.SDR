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
 * interrupts), the rest below is the main task's stack. No RAM moves.
 *
 * Heap: newlib malloc (AXI SRAM, hal/syscalls.c) stays the only heap; __malloc_lock
 * suspends the scheduler so tasks can share it. The kernel itself allocates nothing. */
#include "hal.h"
#include "FreeRTOS.h"
#include "task.h"
#include <reent.h>

#define KTICK_IRQn       CEC_IRQn
#define KTICK_IRQHandler CEC_IRQHandler
#define RTOS_MSP_BYTES   6144u      /* interrupts: app_sai_block's frame alone is 2600 B (-fstack-usage) */

extern uint32_t _ebss, _estack;
static volatile bool s_kt_on;
static uint32_t s_kt;               /* board_millis() the kernel has counted up to */
static StaticTask_t s_main_tcb;
static TaskHandle_t s_main;
static uint32_t *s_msp_floor;       /* the lowest address of the main stack (MSP) */

void rtos_systick(void) { if (s_kt_on) NVIC_SetPendingIRQ(KTICK_IRQn); }

void KTICK_IRQHandler(void)
{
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
    uint32_t n = 0;
    for (int i = 0; i < 4 && name[i]; ++i) n |= (uint32_t)(uint8_t)name[i] << (8 * i);
    fault_rtos(FAULT_RTOS_STACK, n, 0);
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
    vTaskStartScheduler();
    for (;;) {}                     /* not reached */
}

uint32_t rtos_msp_floor(void) { return (uint32_t)(uintptr_t)s_msp_floor; }

/* the main task's stack: bytes used at most, and its size */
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
