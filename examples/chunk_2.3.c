#include "NUC100Series.h"
#include "FreeRTOS.h"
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
    xTaskCreate(BlinkingTask1,"BlinkingTask1", 128, NULL , 1 , NULL );
    vTaskStartScheduler();
    while(1)
    {

    }
}