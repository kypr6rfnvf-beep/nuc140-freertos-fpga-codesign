#include "NUC100Series.h"
#include "FreeRTOS.h"
#include "task.h"
#include "scope.h"

void SYS_Clock_Init()
{
    //Unlock System Registers
    SYS -> REGWRPROT = 0x59;
    SYS -> REGWRPROT = 0x16;
    SYS -> REGWRPROT = 0x88;

    //Enable 12 MHz High Frequency External crystal
    CLK -> PWRCON |= (0x01UL << 0);

    //Wait till stable
    while(!(CLK -> CLKSTATUS & (0x01UL << 0)));

    //Configure PLL to generate a 48 MHz clock
    CLK -> PLLCON = CLK_PLLCON_48MHz_HXT;

    //wait till stable
    while(!(CLK -> CLKSTATUS & (0x01UL << 2)));

    CLK -> CLKSEL0 = (CLK -> CLKSEL0 & ~(0x07UL << 0)) | (0x02UL << 0);

    SystemCoreClockUpdate();

    //Lock System Registers
    SYS -> REGWRPROT = 0x00;
}

static void BlinkTask1(void *pvParameters)
{
    (void) pvParameters;
    for(;;)
    {
        PC -> DOUT ^= (0x01UL << 12);
        
        //milliseconds to ticks
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

static void BlinkTask2(void *pvParameters)
{
    (void) pvParameters;
    for(;;)
    {
        PC -> DOUT ^= (0x01UL << 13);
        vTaskDelay(pdMS_TO_TICKS(500));
    }
}

void GPIO_Init()
{
    //Unlock System Registers
    SYS -> REGWRPROT = 0x59;
    SYS -> REGWRPROT = 0x16;
    SYS -> REGWRPROT = 0x88;

    //Configure PC.12 and PC.13 as GPIO Pins
    SYS -> GPC_MFP = (SYS -> GPC_MFP & ~(0x03UL << 12));

    //Configuring PC.12 and PC.13 as High
    PC -> DOUT |= (0x03UL << 12);

    //Configure PC.12 and PC.13 in push pull Output mode
    PC -> PMD &= ~(0x0FUL << 24);
    PC -> PMD |= (0x05UL << 24);

    //lock System Registers
    SYS -> REGWRPROT = 0x00;
}

int main()
{
    SYS_Clock_Init();
    GPIO_Init(); 
    Scope_Init();

    xTaskCreate(BlinkTask1,"BlinkTask1",128, NULL , 1, NULL );
    xTaskCreate(BlinkTask2,"BlinkTask2",128, NULL , 2, NULL );
    vTaskStartScheduler();
    while(1)
    {

    }
}