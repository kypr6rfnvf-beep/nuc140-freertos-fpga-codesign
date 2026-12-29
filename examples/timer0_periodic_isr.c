#include "NUC100Series.h"
#include "FreeRTOS.h"
#include "system_NUC100Series.h"
#include "task.h"

//Configure Clock to Run at 48 MHz
void SYS_Clock_Init()
{
    //Unlock System registers
    SYS -> REGWRPROT = 0x59;
    SYS -> REGWRPROT = 0x16;
    SYS -> REGWRPROT = 0x88;

    //Enable 12 MHz High Frequency External Crystal
    CLK -> PWRCON |= (0x01UL << 0);

    //Wait till Clock is Stable
    while(!(CLK -> CLKSTATUS & (0x01UL << 0)));

    //Configure PLL Clock to generate 48 MHz Clock
    CLK -> PLLCON = CLK_PLLCON_48MHz_HXT;

    //Wait till clock is Stable
    while(!(CLK -> CLKSTATUS & (0x01UL << 2)));

    //Select PLL Clock as the Core Clock
    CLK -> CLKSEL0 = ( CLK -> CLKSEL0 & ~(0x07UL << 0)) | (0x02UL << 0);

    //update the clock
    SystemCoreClockUpdate();

    //Lock System registers
    SYS -> REGWRPROT = 0x00;
}

//Configures the PC.12 as Output pin .
void GPIO_Init()
{
    //Unlock System Registers
    SYS -> REGWRPROT = 0x59;
    SYS -> REGWRPROT = 0x16;
    SYS -> REGWRPROT = 0x88;

    //Configure PC.12 as GPIO pin
    SYS -> GPC_MFP &= ~(0x01UL << 12);
    
    //Configure PC.12 as Push Pull Output Mode
    PC -> PMD = (PC -> PMD & ~(0x03UL << 24)) | (0x01UL << 24);

    //Configure PC.12 as Initially High
    PC -> DOUT |= (0x01UL << 12);

    //Lock System Registers
    SYS -> REGWRPROT = 0x00;
}

void TMR0_IRQHandler()
{
    if(TIMER0 -> TISR & (0x01UL << 0))
    {
        TIMER0 -> TISR = (0x01UL << 0);
        PC -> DOUT ^= (0x01UL << 12);
        //To implement to call a high Priority Task.
    }
}

void Timer0_Init()
{
    //Unlock System Registers
    SYS -> REGWRPROT = 0x59;
    SYS -> REGWRPROT = 0x16;
    SYS -> REGWRPROT = 0x88;

    //Enable the Timer Gate Clock
    CLK -> APBCLK |= (0x01UL << 2);

    //Select the PLL clock as the Timer Clock Source
    CLK -> CLKSEL1 = (CLK -> CLKSEL1 & ~(0x07UL << 8)) | (0x02UL << 8);

    //Lock System Registers
    SYS -> REGWRPROT = 0x00;

    //Clear stale Interrupt Flag
    TIMER0 -> TISR = (0x01UL << 0);

    //Reset Pre scale Register , Timer Counter Register
    TIMER0 -> TCSR = (0x01UL << 26);
    
    //Wait till it is reset
    while(TIMER0 -> TCSR & (0x01UL << 26));

    TIMER0 -> TCMPR = 1000UL;

    /*
    1. Set prescalar to 47 to gnerate 1 MHz clock.
    2. Set mode to Periodic Mode
    */
    TIMER0 -> TCSR = ( 47UL << 0 ) | (0x01UL << 29) | (0x01UL << 27) ;

    NVIC_ClearPendingIRQ(TMR0_IRQn);
    NVIC_SetPriority(TMR0_IRQn, 1);
    NVIC_EnableIRQ(TMR0_IRQn);

    TIMER0 -> TCSR |= (0x01UL << 30);
}

int main()
{
    SYS_Clock_Init();
    GPIO_Init();
    Timer0_Init();
    while(1)
    {

    }
}