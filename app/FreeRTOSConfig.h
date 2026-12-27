/* FreeRTOSConfig.h — kernel configuration for Cooee SDR (branch freertos-port, docs/FREERTOS-PORT.md).
 *
 * Interrupt priorities (NVIC, 4 bits, 0 = highest):
 *   2 OTG_FS, SysTick (board_millis)   3 SAI DMA (the receive chain)   4 encoders
 *   these stay ABOVE the kernel: it never masks them, and they never call FreeRTOS.
 *   15 kernel tick (CEC vector, pended from SysTick), PendSV, the USB pump (SWPMI1).
 * Phase 1: static allocation only, so the kernel has no heap of its own and the AXI heap
 * stays whole for FT8 (about 328 KB contiguous). */
#ifndef FREERTOS_CONFIG_H
#define FREERTOS_CONFIG_H

#include <stdint.h>
void fault_rtos_assert(const char *file, int line);

#define configCPU_CLOCK_HZ                      480000000UL   /* hal/clock.c: PLL1 P = 480 MHz */
#define configTICK_RATE_HZ                      1000
#define configPRIO_BITS                         4             /* STM32H7: __NVIC_PRIO_BITS */
#define configUSE_PREEMPTION                    1
#define configUSE_TIME_SLICING                  1
#define configUSE_PORT_OPTIMISED_TASK_SELECTION 1
#define configUSE_TICKLESS_IDLE                 0
#define configMAX_PRIORITIES                    8
#define configMINIMAL_STACK_SIZE                128           /* words */
#define configMAX_TASK_NAME_LEN                 8
#define configTICK_TYPE_WIDTH_IN_BITS           TICK_TYPE_WIDTH_32_BITS
#define configIDLE_SHOULD_YIELD                 1
#define configUSE_TASK_NOTIFICATIONS            1
#define configTASK_NOTIFICATION_ARRAY_ENTRIES   1
#define configUSE_MUTEXES                       0             /* none used yet: their code would push NN=1 past 1 MB */
#define configUSE_RECURSIVE_MUTEXES             0
#define configUSE_COUNTING_SEMAPHORES           0
#define configQUEUE_REGISTRY_SIZE               0
#define configUSE_QUEUE_SETS                    0
#define configENABLE_BACKWARD_COMPATIBILITY     0
#define configNUM_THREAD_LOCAL_STORAGE_POINTERS 0
#define configUSE_NEWLIB_REENTRANT              1             /* per-task newlib state (76 B): printf's float conversion */
#define configSUPPORT_STATIC_ALLOCATION         1
#define configSUPPORT_DYNAMIC_ALLOCATION        0
#define configKERNEL_PROVIDED_STATIC_MEMORY     0             /* hal/rtos.c gives the idle task its TCB and stack (V11.1.0 needs timer settings otherwise) */
#define configUSE_IDLE_HOOK                     1             /* __WFI: the core sleeps when no task runs */
#define configUSE_TICK_HOOK                     0
#if COOEE_NN   /* NN=1: at the 1 MB the ROM DFU loader can write; the stack peaks are checked in the default build */
#define configCHECK_FOR_STACK_OVERFLOW          0
#else
#define configCHECK_FOR_STACK_OVERFLOW          2
#endif
#define configUSE_MALLOC_FAILED_HOOK            0
#define configUSE_TRACE_FACILITY                0
#define configGENERATE_RUN_TIME_STATS           0
#define configUSE_TIMERS                        0
#define configUSE_CO_ROUTINES                   0
#define configUSE_STATS_FORMATTING_FUNCTIONS    0
#define configCHECK_HANDLER_INSTALLATION        1

/* lowest priority 15 for the kernel; FreeRTOS calls allowed from priority 5 and below (numerically >= 5) */
#define configLIBRARY_LOWEST_INTERRUPT_PRIORITY       15
#define configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY  5
#define configKERNEL_INTERRUPT_PRIORITY      (configLIBRARY_LOWEST_INTERRUPT_PRIORITY << (8 - configPRIO_BITS))
#define configMAX_SYSCALL_INTERRUPT_PRIORITY (configLIBRARY_MAX_SYSCALL_INTERRUPT_PRIORITY << (8 - configPRIO_BITS))

/* a failed check is a fault: hal/fault.c records it and resets, like a hard fault. NN=1 leaves the
 * checks out: they cost about 2 KB of flash and that image is already at the ROM DFU loader's 1 MB */
#if COOEE_NN
#define configASSERT(x) ((void)0)
#else
#define configASSERT(x) do { if (!(x)) fault_rtos_assert(__FILE__, __LINE__); } while (0)
#endif

#define INCLUDE_vTaskPrioritySet                1
#define INCLUDE_uxTaskPriorityGet               1
#define INCLUDE_vTaskDelete                     0
#define INCLUDE_vTaskSuspend                    1
#define INCLUDE_vTaskDelayUntil                 1
#define INCLUDE_vTaskDelay                      1
#define INCLUDE_xTaskGetSchedulerState          1
#define INCLUDE_xTaskGetCurrentTaskHandle       1
#define INCLUDE_uxTaskGetStackHighWaterMark     1
#define INCLUDE_xTaskGetIdleTaskHandle          1

/* per-task CPU time (hal/rtos.c, the 5 s log line); not in NN=1 (flash) */
#if !COOEE_NN && !defined(__ASSEMBLER__)
void rtos_trace_in(void);
void rtos_trace_out(void);
#define traceTASK_SWITCHED_IN()  rtos_trace_in()
#define traceTASK_SWITCHED_OUT() rtos_trace_out()
#endif

/* the CMSIS vector names (startup_stm32h743xx.s); SysTick stays the board's (hal/rtos.c) */
#define vPortSVCHandler    SVC_Handler
#define xPortPendSVHandler PendSV_Handler

#endif
