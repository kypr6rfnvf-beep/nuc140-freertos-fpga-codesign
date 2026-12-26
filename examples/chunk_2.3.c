#include "NUC100Series.h"
#include "FreeRTOS.h"
#include "portmacro.h"
#include "projdefs.h"
#include "system_NUC100Series.h"
#include "task.h"

void BlinkingTask1 (void *pvParameters)
{
    (void)pvParameters;
    TickType_t lastWakeUpTime = xTaskGetTickCount();
    const TickType_t xPeriod = pdMS_TO_TICKS(1);
    for(;;)
    {
        PC -> DOUT ^= (0x01UL << 12);
        vTaskDelayUntil(&lastWakeUpTime,xPeriod);
    }
}

void TIMER0_Init(void)
{
    SYS->REGWRPROT = 0x59;
    SYS->REGWRPROT = 0x16;
    SYS->REGWRPROT = 0x88;

    CLK->APBCLK |= (0x01UL << 2);                                    /* Enable Timer0 clock */
    CLK->CLKSEL1 = (CLK->CLKSEL1 & ~(0x07UL << 8)) | (0x02UL << 8);  /* Select HCLK (48 MHz) */

    SYS->REGWRPROT = 0x00;
}

static void Timer_2ms_Delay(void)
{
    TIMER0->TCSR = (0x01UL << 26);             /* Reset counter & prescaler */
    while (TIMER0->TCSR & (0x01UL << 26));     /* Wait until CRST clears to 0 */

    TIMER0->TISR = (0x01UL << 0);              /* Clear stale TIF */
    TIMER0->TCMPR = 2000UL;                    /* 2000 * 1 us = 2.000 ms */
    TIMER0->TCSR = (0x01UL << 30) | (47UL << 0); /* CEN=1, One-shot, PRESCALE=47 */

    while (!(TIMER0->TISR & (0x01UL << 0)))
    {
        __NOP();
    }
    TIMER0->TISR = (0x01UL << 0);              /* Clear TIF */
}

void DummyLoadTask(void *pvParameters)
{
    (void)pvParameters;
    for(;;)
    {
        Timer_2ms_Delay();
    }
}

void SYS_Clock_Init()
{
    //Unlock System Registers
    SYS -> REGWRPROT = 0x59;
    SYS -> REGWRPROT = 0x16;
    SYS -> REGWRPROT = 0x88;

    //Enable 12 MHz high Frequency Crystal
    CLK -> PWRCON |= (0x01UL << 0);

    //Wait till clock is stable
    while(!(CLK -> CLKSTATUS & (0x01UL << 0)));

    //Configure PLL clock to generate 48 MHz clock Frequency
    CLK -> PLLCON = CLK_PLLCON_48MHz_HXT;

    //Wait till the clock is stable
    while(!(CLK -> CLKSTATUS & (0x01UL << 2)));

    //Select the PLL Clock as the Core Clock
    CLK -> CLKSEL0 = (CLK -> CLKSEL0 & ~(0x07UL << 0)) | (0x02UL << 0);

    SystemCoreClockUpdate();

    //Lock System Registers
    SYS -> REGWRPROT = 0x00;
}

void GPIO_Init()
{
    //Unlock system registers
    SYS -> REGWRPROT = 0x59;
    SYS -> REGWRPROT = 0x16;
    SYS -> REGWRPROT = 0x88;

    //Configure PC.12 as the GPIO pin
    SYS -> GPC_MFP &= ~(0x01UL << 12);

    //Configure PC.12 as Push Pull OutPut Mode
    PC -> PMD = (PC -> PMD & ~(0x03UL << 24)) | (0x01UL << 24);

    //configure as High
    PC -> DOUT |= (0x01UL << 12);

    //lock system Registers
    SYS -> REGWRPROT = 0x00;
}

int main()
{
    SYS_Clock_Init();
    GPIO_Init();
    TIMER0_Init();
    xTaskCreate(BlinkingTask1,"BlinkingTask1", 128, NULL , 2 , NULL );
    xTaskCreate(DummyLoadTask,"DummyLoadTask",128,NULL,1,NULL);
    vTaskStartScheduler();
    while(1)
    {

    }
}