#include "NUC100Series.h"
#include "FreeRTOS.h"
#include "system_NUC100Series.h"

void SYS_Clock_Init()
{
    //Unlock System Registers
    SYS -> REGWRPROT = 0x59;
    SYS -> REGWRPROT = 0x16;
    SYS -> REGWRPROT = 0x88;

    //Enable 12 MHz High Frequency External Crystal
    CLK -> PWRCON |= (0x01UL << 0);

    //Wait till Clock is Stable
    while(!(CLK -> CLKSTATUS & (0x01UL << 0)));

    //Configure PLL to generate 48 MHz clock
    CLK -> PLLCON = CLK_PLLCON_48MHz_HXT;

    //Wait till Clock is stable
    while(!(CLK -> CLKSTATUS & (0x01UL << 2)));

    //Select PLL Clock as the core clock.
    CLK -> CLKSEL0 = (CLK -> CLKSEL0 & ~(0x07UL << 0)) | (0x02UL << 0);

    SystemCoreClockUpdate();

    //Lock system registers
    SYS -> REGWRPROT = 0x00;
}

void GPIO_Init()
{
    //Unlock System Registers
    SYS -> REGWRPROT = 0x59;
    SYS -> REGWRPROT = 0x16;
    SYS -> REGWRPROT = 0x88;

    //Configure PC.12 as GPIO Pin
    SYS -> GPC_MFP &= ~(0x01UL << 12);

    //Configure PC.12 as Push Pull Output Mode
    PC -> PMD = (PC -> PMD & ~(0x03UL << 24)) | (0x01UL << 24);

    //Lock System Registers
    SYS -> REGWRPROT = 0x00;
}

void UART1_Init()
{
    //Unlock System Registers
    SYS -> REGWRPROT = 0x59;
    SYS -> REGWRPROT = 0x16;
    SYS -> REGWRPROT = 0x88;

    //Enable the UART1 Gate Clock Source
    

    //Lock System Registers
    SYS -> REGWRPROT = 0x00;
}

int main()
{
    SYS_Clock_Init();
    GPIO_Init();
    UART1_Init();
    while(1)
    {

    }
}