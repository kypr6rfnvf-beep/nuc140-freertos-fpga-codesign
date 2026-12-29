#include "NUC100Series.h"
#include "FreeRTOS.h"
#include "task.h"

void SYS_Clock_Init(void)
{
    /* Unlock System Registers */
    SYS->REGWRPROT = 0x59;
    SYS->REGWRPROT = 0x16;
    SYS->REGWRPROT = 0x88;

    /* Enable 12 MHz High Frequency External Crystal */
    CLK->PWRCON |= (0x01UL << 0);

    /* Wait till stable */
    while (!(CLK->CLKSTATUS & (0x01UL << 0)));

    /* Configure PLL to generate a 48 MHz clock */
    CLK->PLLCON = CLK_PLLCON_48MHz_HXT;

    /* Wait till stable */
    while (!(CLK->CLKSTATUS & (0x01UL << 2)));

    CLK->CLKSEL0 = (CLK->CLKSEL0 & ~(0x07UL << 0)) | (0x02UL << 0);

    SystemCoreClockUpdate();

    /* Lock System Registers */
    SYS->REGWRPROT = 0x00;
}

/*
 * Strict 1 ms (1 kHz) periodic control task using vTaskDelayUntil().
 * Emits a positive ~100 us pulse on PC.12 at every 1 ms SysTick boundary so
 * the rising-edge period on a scope stays locked at 1.000 ms (1 kHz) even when
 * execution time varies or lower-priority tasks are running.
 */
static void ControlTask(void *pvParameters)
{
    (void)pvParameters;
    const TickType_t xPeriod = pdMS_TO_TICKS(1);
    TickType_t xLastWakeTime = xTaskGetTickCount();

    for (;;)
    {
        vTaskDelayUntil(&xLastWakeTime, xPeriod);

        /* Rising edge: start of 1 ms control cycle */
        PC->DOUT |= (0x01UL << 12);

        /* Simulated deterministic control-loop workload (~100 us at 48 MHz) */
        for (volatile uint32_t i = 0; i < 400UL; i++)
        {
            __NOP();
        }

        /* Falling edge: end of control cycle */
        PC->DOUT &= ~(0x01UL << 12);
    }
}

/*
 * Lower-priority background task on PC.13 to verify preemption determinism:
 * ControlTask (priority 2) preempts BackgroundTask (priority 1) on every 1 ms tick.
 */
static void BackgroundTask(void *pvParameters)
{
    (void)pvParameters;

    for (;;)
    {
        PC->DOUT ^= (0x01UL << 13);
        vTaskDelay(pdMS_TO_TICKS(5));
    }
}

void GPIO_Init(void)
{
    /* Unlock System Registers */
    SYS->REGWRPROT = 0x59;
    SYS->REGWRPROT = 0x16;
    SYS->REGWRPROT = 0x88;

    /* Configure PC.12 and PC.13 as GPIO Pins */
    SYS->GPC_MFP &= ~(0x03UL << 12);

    /* Start PC.12 LOW (positive pulse idle) and PC.13 HIGH (active-low LED off) */
    PC->DOUT = (PC->DOUT & ~(0x01UL << 12)) | (0x01UL << 13);

    /* Configure PC.12 and PC.13 in push-pull output mode */
    PC->PMD &= ~(0x0FUL << 24);
    PC->PMD |= (0x05UL << 24);

    /* Lock System Registers */
    SYS->REGWRPROT = 0x00;
}

int main(void)
{
    SYS_Clock_Init();
    GPIO_Init();

    xTaskCreate(ControlTask, "ControlTask", 128, NULL, 2, NULL);
    xTaskCreate(BackgroundTask, "BgTask", 128, NULL, 1, NULL);

    vTaskStartScheduler();

    for (;;)
    {
    }
}
