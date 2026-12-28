#include "NUC100Series.h"
#include "FreeRTOS.h"
#include "portmacro.h"
#include "projdefs.h"
#include "task.h"
#include "semphr.h"
#include "scope.h"

/* Shared lock: starts as Binary Semaphore (before fix); swap to Mutex (after fix) */
static SemaphoreHandle_t xLockSem = NULL;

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
    TickType_t previousWakeUpTime = xTaskGetTickCount();
    for(;;)
    {

        //Take Semaphore
        if(xSemaphoreTake(xLockSem,portMAX_DELAY) == pdTRUE)
        {
            TickType_t start = xTaskGetTickCount();
            while(xTaskGetTickCount() - start < pdMS_TO_TICKS(20));
            xSemaphoreGive(xLockSem);
        }
        vTaskDelayUntil(&previousWakeUpTime,pdMS_TO_TICKS(300));
    }
}

void MediumPriorityTask(void *pvParameters)
{
    (void) pvParameters;
    vTaskDelay(pdMS_TO_TICKS(10));                       // Wait 10 ms first
    TickType_t previousWakeUpTime = xTaskGetTickCount(); // Anchor at t = 10 ms

    for (;;)
    {
        TickType_t start = xTaskGetTickCount();
        while ((xTaskGetTickCount() - start) < pdMS_TO_TICKS(100));
        vTaskDelayUntil(&previousWakeUpTime, pdMS_TO_TICKS(300));
    }
}

void HighPriorityTask(void *pvParameters)
{
    (void) pvParameters;
    vTaskDelay(pdMS_TO_TICKS(5));
    TickType_t previousWakeUpTime = xTaskGetTickCount();
    for(;;)
    {
        // Drive PC.12 HIGH while HighPriorityTask is waiting for xLockSem
        // (pulse width on PA.6 scope = priority inversion blocking delay)
        PC -> DOUT |= (0x01UL << 12);
        if(xSemaphoreTake(xLockSem,portMAX_DELAY) == pdTRUE)
        {
            PC -> DOUT &= ~(0x01UL << 12); // Acquired lock -> pulse goes LOW
            xSemaphoreGive(xLockSem);
        }
        vTaskDelayUntil(&previousWakeUpTime,pdMS_TO_TICKS(300));
    }

}


int main()
{
    SYS_Clock_Init();
    GPIO_Init();
    Scope_Init(); // 1 kHz Web Serial oscilloscope on PA.6 -> UART1

    //Creating Semaphore (binary starts empty=0, so Give once to make it unlocked=1)
    xLockSem = xSemaphoreCreateBinary();
    if(xLockSem != NULL)
    {
        xSemaphoreGive(xLockSem);

        //Creating the task
        xTaskCreate(LowPriorityTask,"LowPriorityTask",128,NULL,1,NULL);
        xTaskCreate(MediumPriorityTask,"MediumPriorityTask",128,NULL,2,NULL);
        xTaskCreate(HighPriorityTask,"HighPriorityTask",128,NULL,3,NULL);
        vTaskStartScheduler();
    }

    while(1)
    {
        
    }
}