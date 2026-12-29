#include "NUC100Series.h"
#include "FreeRTOS.h"
#include "projdefs.h"
#include "system_NUC100Series.h"
#include "task.h"
static TaskHandle_t xHighPriorityTaskHandle = NULL;

void SYS_Clock_Init()
{
    //Unlock system registers
    SYS -> REGWRPROT = 0x59;
    SYS -> REGWRPROT = 0x16;
    SYS -> REGWRPROT = 0x88;

    //Enable 12 MHz High Frquency External Crystal
    CLK -> PWRCON |= (0x01UL << 0);

    //Wait till clock is Stable
    while(!(CLK -> CLKSTATUS & (0x01UL << 0)));

    //Configure PLL Clock to generate 48 MHz
    CLK -> PLLCON = CLK_PLLCON_48MHz_HXT;

    while(!(CLK -> CLKSTATUS & (0x01UL << 2)));

    CLK -> CLKSEL0 = (CLK -> CLKSEL0 & ~(0x07UL << 0)) | (0x02UL << 0);

    SystemCoreClockUpdate();

    //Lock the system registers
    SYS -> REGWRPROT = 0x00;
}

void GPIO_Init()
{
    //Unlock system registers
    SYS -> REGWRPROT = 0x59;
    SYS -> REGWRPROT = 0x16;
    SYS -> REGWRPROT = 0x88;

    //Configure PC.12 (ISR pin) and PC.13 (Task pin) as GPIO Pins
    SYS -> GPC_MFP &= ~((0x01UL << 12) | (0x01UL << 13));

    //Configure PC.12 and PC.13 as Push-Pull Output mode
    PC -> PMD = (PC -> PMD & ~(0x0FUL << 24)) | (0x05UL << 24);

    //Configure PC.12 and PC.13 initially High
    PC -> DOUT |= (0x03UL << 12);

    //Lock system registers
    SYS -> REGWRPROT = 0x00;
}

void Timer0_Init()
{
    //Unlock system registers
    SYS -> REGWRPROT = 0x59;
    SYS -> REGWRPROT = 0x16;
    SYS -> REGWRPROT = 0x88;

    //Enable the Timer Gate Clock
    CLK -> APBCLK |= (0x01UL << 2);

    //Choose the core clock as Timer Clock 
    CLK -> CLKSEL1 = (CLK -> CLKSEL1 & ~(0x07UL << 8)) | (0x02UL << 8);

    //lock system registers
    SYS -> REGWRPROT = 0x00;

    //Clear the stale Interrupt Flag
    TIMER0 -> TISR = (0x01UL << 0);
}

void TMR0_IRQHandler()
{
    if(TIMER0 -> TISR & (0x01UL << 0))
    {
        BaseType_t xHigherPriorityTaskWoken = pdFALSE;

        TIMER0 -> TISR = (0x01UL << 0);
        PC -> DOUT ^= (0x01UL << 12);

        if(xHighPriorityTaskHandle != NULL)
        {
            vTaskNotifyGiveFromISR(xHighPriorityTaskHandle,&xHigherPriorityTaskWoken);
            portYIELD_FROM_ISR(xHigherPriorityTaskWoken);
        }
    }
}


void Timer0_Start_1ms()
{
    //Reset the Timer Counter and Pre Scalar Register
    TIMER0 -> TCSR = (0x01UL << 26 );

    //Wait Till Clears
    while(TIMER0 -> TCSR & (0x01UL << 26));

    TIMER0 -> TCMPR = 1000UL;

    /*
     * 1. Prescaler = 47 -> 48 MHz / (47 + 1) = 1 MHz timer tick
     * 2. MODE[28:27] = 01 (Periodic Mode), IE (bit 29) = 1 (Interrupt Enable)
     */
    TIMER0 -> TCSR = ( 47UL << 0 ) | (0x01UL << 29) | (0x01UL << 27) ;

    NVIC_ClearPendingIRQ(TMR0_IRQn);
    NVIC_SetPriority(TMR0_IRQn,1);
    NVIC_EnableIRQ(TMR0_IRQn);

    TIMER0 -> TCSR |= (0x01UL << 30);
}


void HighPriorityTask(void *pvParameters)
{
    (void) pvParameters;

    //Start the Timer once the Task starts
    Timer0_Start_1ms();
    for(;;)
    {
        if(ulTaskNotifyTake(pdTRUE,pdMS_TO_TICKS(50)) > 0)
        {
            PC -> DOUT ^= (0x01UL << 13);
        }
    }
}

int main()
{
    SYS_Clock_Init();
    GPIO_Init();
    Timer0_Init();

    //Lets Create a Task
    xTaskCreate(HighPriorityTask,"HighPriorityTask",128,NULL,1,&xHighPriorityTaskHandle);
    
    //Start the RTOS and Handing over the Execution to the RTOS.
    vTaskStartScheduler();

    while(1)
    {

    }
}