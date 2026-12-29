/**
 * Fixing Priority Inversion with a FreeRTOS Mutex (Priority Inheritance)
 *
 * Compare with priority_inversion_demo.c (Binary Semaphore, ~105 ms High-task blocking delay):
 *   - t = 0 ms  : LowPriorityTask (prio 1) takes xLockMutex and runs 20 ms busy work.
 *   - t = 5 ms  : HighPriorityTask (prio 3) drives PC.12 HIGH and blocks on xLockMutex.
 *                 FreeRTOS immediately boosts LowPriorityTask to prio 3 (priority inheritance).
 *   - t = 10 ms : MediumPriorityTask (prio 2) wakes up, but CANNOT preempt boosted Low (3 > 2).
 *   - t = 20 ms : LowPriorityTask releases xLockMutex (drops back to prio 1).
 *                 HighPriorityTask acquires xLockMutex immediately (~15 ms pulse on PC.12),
 *                 drives PC.12 LOW, releases xLockMutex, and MediumPriorityTask runs afterward.
 *
 * Probe PC.12 -> PA.6 using `make scope` (requires configUSE_MUTEXES 1 in FreeRTOSConfig.h).
 */

#include "NUC100Series.h"
#include "FreeRTOS.h"
#include "portmacro.h"
#include "projdefs.h"
#include "task.h"
#include "semphr.h"
#include "scope.h"

/* Shared lock using a FreeRTOS Mutex (priority inheritance enabled via configUSE_MUTEXES) */
static SemaphoreHandle_t xLockMutex = NULL;

void SYS_Clock_Init()
{
    //Unlock System registers
    SYS -> REGWRPROT = 0x59;
    SYS -> REGWRPROT = 0x16;
    SYS -> REGWRPROT = 0x88;

    //Enable 12 Mhz High Frequency External Crystal
    CLK -> PWRCON |= (0x01UL << 0);

    //Wait till the clock is stable
    while(!(CLK -> CLKSTATUS & (0x01UL << 0)));

    //Configure 48 Mhz Clock
    CLK -> PLLCON = CLK_PLLCON_48MHz_HXT;

    //Wait till clock is stable
    while(!(CLK -> CLKSTATUS & (0x01UL << 2)));

    //Select core clock as PLL clock
    CLK -> CLKSEL0 = (CLK ->CLKSEL0 & ~(0x07UL << 0)) | (0x02UL << 0);

    SystemCoreClockUpdate();

    //Lock system registers
    SYS -> REGWRPROT = 0x00;
}

void GPIO_Init()
{
    //Unlock system registers
    SYS -> REGWRPROT = 0x59;
    SYS -> REGWRPROT = 0x16;
    SYS -> REGWRPROT = 0x88;

    //Configure PC.12 as GPIO Pin
    SYS -> GPC_MFP &= ~(0x01UL << 12);

    //Configure PC.12 as Push Pull Output Mode and start LOW
    PC -> PMD = (PC -> PMD & ~(0x03UL << 24)) | (0x01UL << 24);
    PC -> DOUT &= ~(0x01UL << 12);

    //lock the system registers
    SYS -> REGWRPROT = 0x00;
}

void LowPriorityTask(void *pvParameters)
{
    (void) pvParameters;
    TickType_t previousWakeUpTime = xTaskGetTickCount(); // Anchored at t = 0, 300, 600...
    for(;;)
    {
        // Acquire shared Mutex; if HighPriorityTask blocks on it at 5 ms,
        // FreeRTOS boosts this task from priority 1 -> 3 until it gives the Mutex back.
        if(xSemaphoreTake(xLockMutex,portMAX_DELAY) == pdTRUE)
        {
            // Keep CPU busy for 20 ms (does not block) so MediumPriorityTask would compete
            TickType_t start = xTaskGetTickCount();
            while(xTaskGetTickCount() - start < pdMS_TO_TICKS(20));

            // Release Mutex -> priority returns to 1 and HighPriorityTask wakes immediately
            xSemaphoreGive(xLockMutex);
        }
        vTaskDelayUntil(&previousWakeUpTime,pdMS_TO_TICKS(300));
    }
}

void MediumPriorityTask(void *pvParameters)
{
    (void) pvParameters;
    vTaskDelay(pdMS_TO_TICKS(10));                       // One-time 10 ms startup offset
    TickType_t previousWakeUpTime = xTaskGetTickCount(); // Anchored at t = 10, 310, 610...

    for (;;)
    {
        // Hog CPU for 100 ms; held off until Low (boosted to 3) and High (3) finish
        TickType_t start = xTaskGetTickCount();
        while ((xTaskGetTickCount() - start) < pdMS_TO_TICKS(100));
        vTaskDelayUntil(&previousWakeUpTime, pdMS_TO_TICKS(300));
    }
}

void HighPriorityTask(void *pvParameters)
{
    (void) pvParameters;
    vTaskDelay(pdMS_TO_TICKS(5));                        // One-time 5 ms startup offset
    TickType_t previousWakeUpTime = xTaskGetTickCount(); // Anchored at t = 5, 305, 605...
    for(;;)
    {
        // Drive PC.12 HIGH while HighPriorityTask is blocked waiting for xLockMutex
        // (HIGH pulse width on PA.6 scope = ~15 ms with priority inheritance)
        PC -> DOUT |= (0x01UL << 12);
        if(xSemaphoreTake(xLockMutex,portMAX_DELAY) == pdTRUE)
        {
            PC -> DOUT &= ~(0x01UL << 12); // Acquired Mutex -> pulse goes LOW
            xSemaphoreGive(xLockMutex);    // Release Mutex before sleeping
        }
        vTaskDelayUntil(&previousWakeUpTime,pdMS_TO_TICKS(300));
    }

}


int main()
{
    // 1. Initialize 48 MHz PLL clock, PC.12 scope marker pin, and 1 kHz scope probe
    SYS_Clock_Init();
    GPIO_Init();
    Scope_Init(); // 1 kHz Web Serial oscilloscope on PA.6 -> UART1

    // 2. Create Mutex (starts unlocked=1; no initial xSemaphoreGive() needed)
    xLockMutex = xSemaphoreCreateMutex();
    if(xLockMutex != NULL)
    {
        // 3. Create tasks (Low=1, Medium=2, High=3) and hand control to FreeRTOS
        xTaskCreate(LowPriorityTask,"LowPriorityTask",128,NULL,1,NULL);
        xTaskCreate(MediumPriorityTask,"MediumPriorityTask",128,NULL,2,NULL);
        xTaskCreate(HighPriorityTask,"HighPriorityTask",128,NULL,3,NULL);
        vTaskStartScheduler();
    }

    // Safety trap: reached only if heap allocation or scheduler startup fails
    while(1)
    {
        
    }
}