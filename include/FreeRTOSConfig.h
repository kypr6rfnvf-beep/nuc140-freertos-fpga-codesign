#ifndef FREERTOS_CONFIG_H
#define FREERTOS_CONFIG_H

/* Hardware & NUC140 Cortex-M0 port settings */
#define configCPU_CLOCK_HZ                      48000000UL
#define configTICK_RATE_HZ                      1000
#define configENABLE_MPU                        0
#define configCHECK_HANDLER_INSTALLATION        0

/* Scheduling & memory */
#define configUSE_PREEMPTION                    1
#define configMAX_PRIORITIES                    5
#define configMINIMAL_STACK_SIZE                64
#define configTOTAL_HEAP_SIZE                   4096
#define configUSE_16_BIT_TICKS                  0

/* Synchronization: enables xSemaphoreCreateMutex() with priority inheritance
 * to prevent priority inversion when tasks share resources. */
#define configUSE_MUTEXES                       1

/* Hooks & debug checks */
#define configUSE_IDLE_HOOK                     0
#define configUSE_TICK_HOOK                     0
#define configUSE_MALLOC_FAILED_HOOK            1
#define configCHECK_FOR_STACK_OVERFLOW          2

/* API inclusions */
#define INCLUDE_vTaskDelay                      1
#define INCLUDE_xTaskDelayUntil                 1
#define INCLUDE_uxTaskGetStackHighWaterMark     1

#endif /* FREERTOS_CONFIG_H */
