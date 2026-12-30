#include "NUC100Series.h"
#include "FreeRTOS.h"
#include "portmacro.h"
#include "task.h"

static TaskHandle_t xStreamTask = NULL;

/* 16-sample synthetic sine wave (12-bit range: 1..4095, midpoint 2048) */
static const uint16_t sine_lut[16] = {
    2048, 2831, 3495, 3939, 4095, 3939, 3495, 2831,
    2048, 1265,  601,  157,    1,  157,  601, 1265
};

static uint8_t idx = 0;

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

    //Start active-low LED OFF
    PC -> DOUT |= (0x01UL << 12);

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
    CLK -> APBCLK |= (0x01UL << 17);

    //Set the Core Clock as the UART1 Clock Source
    CLK -> CLKSEL1 = (CLK -> CLKSEL1 & ~(0x03UL << 24)) | (0x01UL << 24);

    //Configure Clock Division as 1
    CLK -> CLKDIV &= ~(0x0FUL << 8);

    //Configure PB.4 and PB.5 as Alternate Function pin
    SYS -> GPB_MFP |= (0x03UL << 4);

    //Lock System Registers
    SYS -> REGWRPROT = 0x00;

    //Reset RX and TX Buffers
    UART1 -> FCR = (0x03UL << 1);

    //Configure LCR as 8 data bits, no parity, 1 stop bit (8N1)
    UART1 -> LCR = (0x03UL << 0);

    //Configure Baud Rate for 115200
    UART1 -> BAUD = 24UL;
}

//polling

void UART1_SendChar(uint8_t ch)
{
    while(UART1 -> FSR & (0x01UL << 23));
    UART1 -> THR = ch;
}


void UART1_SendString(const char *str)
{
    while(*str != '\0')
    {
        UART1_SendChar((uint8_t) *str);
        str ++;
    }
}

void FormatData(uint16_t val)
{
    char buf[12];
    uint8_t pos = 11;
    buf[pos] = '\0';
    if(val == 0)
    {
        UART1_SendString("0\r\n");
        return;
    }

    while(val > 0U && pos > 0U)
    {
        pos --;
        buf[pos] = (char)('0' + val % 10U);
        val = val / 10U;
    }
    UART1_SendString(&buf[pos]);
    UART1_SendString("\r\n");
}

void TMR0_IRQHandler()
{
    if(TIMER0 -> TISR & (0x01UL << 0))
    {
        BaseType_t xHigherPriorityTaskWoken = pdFALSE;

        // Clear Timer0 compare-match interrupt flag (write-1-to-clear)
        TIMER0 -> TISR = (0x01UL << 0);

        if(xStreamTask != NULL)
        {
            vTaskNotifyGiveFromISR(xStreamTask, &xHigherPriorityTaskWoken);
            portYIELD_FROM_ISR(xHigherPriorityTaskWoken);
        }
    }
}

void Timer0_Init()
{
    //Unlock System Registers
    SYS -> REGWRPROT = 0x59;
    SYS -> REGWRPROT = 0x16;
    SYS -> REGWRPROT = 0x88;

    //Enable Timer Gate Clock
    CLK -> APBCLK |= (0x01UL << 2);

    //Select HCLK (48 MHz PLL) as Timer0 clock source
    CLK -> CLKSEL1 = (CLK -> CLKSEL1 & ~(0x07UL << 8)) | (0x02UL << 8);

    //Lock System Registers
    SYS -> REGWRPROT = 0x00;

    //Clear the Stale Interrupt flag
    TIMER0 -> TISR = (0x01UL << 0);

    //Reset the counter register and Pre Scale register
    TIMER0 -> TCSR = (0x01UL << 26);
    while(TIMER0 -> TCSR & (0x01UL << 26));

    // Compare value = 100,000 ticks at 1 MHz -> interrupt every 100 ms (10 Hz)
    TIMER0 -> TCMPR = 100000UL;

    /*
     * 1. Prescaler = 47 -> 48 MHz / (47 + 1) = 1 MHz timer tick
     * 2. MODE[28:27] = 01 (Periodic Mode), IE (bit 29) = 1 (Interrupt Enable)
     */
    TIMER0 -> TCSR = (47UL << 0) | (0x01UL << 29) | (0x01UL << 27);

    // Enable Timer0 interrupt in NVIC and start counting (CEN, bit 30)
    NVIC_ClearPendingIRQ(TMR0_IRQn);
    NVIC_SetPriority(TMR0_IRQn, 1);
    NVIC_EnableIRQ(TMR0_IRQn);

    TIMER0 -> TCSR |= (0x01UL << 30);
}

void streamTask(void * pvParamters)
{
    Timer0_Init();
    (void) pvParamters;
    for(;;)
    {
        if(ulTaskNotifyTake(pdTRUE,portMAX_DELAY))
        {
            uint16_t val = sine_lut[idx];
            idx = (idx + 1U) % 16U;
            FormatData(val);
            PC -> DOUT ^= (0x01UL << 12);
        }
    }

}


int main()
{
    SYS_Clock_Init();
    GPIO_Init();
    UART1_Init();

    xTaskCreate(streamTask,"streamTask",128,NULL,1,&xStreamTask);
    vTaskStartScheduler();

    while(1)
    {

    }
}