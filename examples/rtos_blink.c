#include "NUC100Series.h"
#include "FreeRTOS.h"
#include "task.h"

void SYS_Clock_Init()
{
    //Unlock System registers
    SYS -> REGWRPROT = 0x59;
    SYS -> REGWRPROT = 0x16;
    SYS -> REGWRPROT = 0x88;

    //Enable 12 MHz High Frequency External Clock
    CLK -> PWRCON |= (0x01UL << 0);

    //Wait till clock is stable
    while(!(CLK -> CLKSTATUS & (0x01UL << 0)));

    //Configure PLL to produce 48 MHz Clock
    CLK -> PLLCON = CLK_PLLCON_48MHz_HXT;

    //Wait Till clock is stable
    while(!(CLK -> CLKSTATUS & (0x01UL << 2)));

    CLK -> CLKSEL0 = ( CLK -> CLKSEL0 & ~(0x07UL << 0)) | (0x02UL << 0);

    SystemCoreClockUpdate();

    //lock System registers
    SYS -> REGWRPROT = 0x00;

}

static void vBlinkTask(void *pvParameters)
{
    (void)pvParameters;

    for (;;)
    {
        PC->DOUT ^= (0x01UL << 12);
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

void GPIO_Init()
{
    //Unlock System Registers
    SYS -> REGWRPROT = 0x59;
    SYS -> REGWRPROT = 0x16;
    SYS -> REGWRPROT = 0x88;

    //Configure PC.12 as GPIO Pin
    SYS -> GPC_MFP &= ~(0x01UL << 12);

    //Configure PC.12 as push Pull output mode
    PC -> PMD &= ~(0x03UL << 24);
    PC -> PMD |= (0x01UL << 24);

    //Initially Set LED High
    PC -> DOUT |= (0x01UL << 12);

    //lock System registers
    SYS -> REGWRPROT = 0x00;
}

int main()
{
    SYS_Clock_Init();
    GPIO_Init();
    xTaskCreate(vBlinkTask , "Blink" , 128 , NULL , 1 , NULL );
    vTaskStartScheduler();
    while(1)
    {

    }
}