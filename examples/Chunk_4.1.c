/**
 * Chunk 4.1: Structured Telemetry Pipeline (Timer0 ISR -> Producer -> Queue -> Consumer -> UART1)
 *
 * Data flow:
 *   1. Timer0 fires every 500 ms -> TMR0_IRQHandler gives xTimerSem.
 *   2. producerTask wakes up, generates the next 12-bit synthetic sine sample,
 *      packs a TelemetryFrame_t { timestamp, sample, seq_id }, and pushes it
 *      into xTelemetryQueue (depth: 32 frames).
 *   3. consumerTask blocks on xQueueReceive(), wakes when a frame arrives,
 *      streams "seq=...,ts=...,val=...\r\n" over UART1 (PB.5 @ 115200 baud),
 *      and toggles LED PC.12.
 *
 * Verify zero dropped frames on PC with: python3 host/check_telemetry.py
 */

#include "NUC100Series.h"
#include "FreeRTOS.h"
#include "portmacro.h"
#include "projdefs.h"
#include "system_NUC100Series.h"
#include "task.h"
#include "queue.h"
#include "semphr.h"
#include "timer.h"

/* Queue of 32 telemetry frames decoupling producerTask from UART TX in consumerTask */
static QueueHandle_t xTelemetryQueue = NULL;
/* Binary semaphore used by TMR0_IRQHandler to pace producerTask every 500 ms */
static SemaphoreHandle_t xTimerSem = NULL;

/* 16-sample synthetic sine wave (12-bit range: 1..4095, midpoint 2048) */
static const uint16_t sine_lut[16] = {
    2048, 2831, 3495, 3939, 4095, 3939, 3495, 2831,
    2048, 1265,  601,  157,    1,  157,  601, 1265
};

typedef struct
{
    uint32_t timestamp;  // FreeRTOS tick count when sample was produced
    uint16_t sample;     // 12-bit synthetic sine sample (1..4095)
    uint16_t seq_id;     // Incrementing sequence number (wraps at 65535; detects drops)
} TelemetryFrame_t;

//Configured the clock for 48 MHz Clock Frequency
void SYS_Clock_Init()
{
    //Unlock System Registers
    SYS -> REGWRPROT = 0x59;
    SYS -> REGWRPROT = 0x16;
    SYS -> REGWRPROT = 0x88;

    //Enable the High Frequency 12 MHz External Crystal
    CLK -> PWRCON |= (0x01UL << 0);

    //Wait till Clock is stable
    while(!(CLK -> CLKSTATUS & (0x01UL << 0)));

    //Configure the PLL to produce 48 MHz clock
    CLK -> PLLCON = CLK_PLLCON_48MHz_HXT;

    while(!(CLK -> CLKSTATUS & (0x01UL << 2)));

    CLK -> CLKSEL0 = (CLK -> CLKSEL0 & ~(0x07UL << 0)) | (0x02UL << 0);

    SystemCoreClockUpdate();

    //lock System Registers
    SYS -> REGWRPROT = 0x00;
}

void GPIO_Init()
{
    //Unlock system registers
    SYS -> REGWRPROT = 0x59;
    SYS -> REGWRPROT = 0x16;
    SYS -> REGWRPROT = 0x88;

    //Configure PC.12 as GPIO pin
    SYS -> GPC_MFP &= ~(0x01UL << 12);

    //configure PC.12 as Push Pull Output mode
    PC -> PMD = ( PC -> PMD & ~(0x03UL << 24)) | (0x01UL << 24);

    //Set as High
    PC -> DOUT |= (0x01UL << 12);

    //Lock system registers
    SYS -> REGWRPROT = 0x00;
}

void TMR0_IRQHandler()
{
    // Confirm Timer0 compare-match flag (TIF, bit 0) triggered the IRQ
    if(TIMER0 -> TISR & (0x01UL << 0))
    {
        // Write-1-to-clear the interrupt flag
        TIMER0 -> TISR = (0x01UL << 0);

        BaseType_t xProducerTaskWoken = pdFALSE;

        if(xTimerSem != NULL)
        {
            // Wake producerTask; yield immediately on ISR exit if higher priority
            xSemaphoreGiveFromISR(xTimerSem,&xProducerTaskWoken);
            portYIELD_FROM_ISR(xProducerTaskWoken);
        }
    }
}

void UART1_Init()
{
    // Unlock system registers
    SYS -> REGWRPROT = 0x59;
    SYS -> REGWRPROT = 0x16;
    SYS -> REGWRPROT = 0x88;

    // Enable UART1 APB clock (bit 17)
    CLK -> APBCLK |= (0x01UL << 17);

    // Select PLL (48 MHz) as UART clock source (CLKSEL1[25:24] = 01)
    CLK -> CLKSEL1 = ( CLK -> CLKSEL1 & ~(0x03UL << 24)) | (0x01UL << 24);

    // Set UART clock divider to /1 (CLKDIV[11:8] = 0)
    CLK -> CLKDIV &= ~(0x0FUL << 8);

    // Multiplex PB.4 (UART1_RXD) and PB.5 (UART1_TXD)
    SYS -> GPB_MFP |= (0x03UL << 4);

    // Lock system registers
    SYS -> REGWRPROT = 0x00;

    // Reset RX and TX FIFOs (bits 1 and 2)
    UART1 -> FCR = (0x03UL << 1);

    // Configure LCR to 8 data bits, no parity, 1 stop bit (8N1)
    UART1 -> LCR = (0x03UL << 0);

    // Mode 0 baud rate: 48 MHz / (16 * (24 + 2)) = 115,384 bps (~115200)
    UART1 -> BAUD = 24UL;
}

void UART1_SendChar(uint8_t ch)
{
    // Wait while UART1 TX FIFO is full (TX_FULL, bit 23 of FSR)
    while(UART1 -> FSR & (0x01UL << 23));
    UART1 -> THR = ch;
}

void UART1_SendString(const char * str)
{
    while(*str != '\0')
    {
        UART1_SendChar((uint8_t)*str);
        str ++;
    }
}

void timer0_Init()
{
    //Unlock system registers
    SYS -> REGWRPROT = 0x59;
    SYS -> REGWRPROT = 0x16;
    SYS -> REGWRPROT = 0x88;

    //Enabling Timer Gate Clock
    CLK -> APBCLK |= (0x01UL << 2);

    //Select the core clock as Timer clock source
    CLK -> CLKSEL1 = (CLK -> CLKSEL1 & ~(0x07UL << 8)) | (0x02UL << 8);

    //lock system registers
    SYS -> REGWRPROT = 0x00;

    //Clearing Stale Timer Interrupt Value
    TIMER0 -> TISR = (0x01UL << 0);

    //Reset Timer Counter and Pre Scale Register value
    TIMER0 -> TCSR = (0x01UL << 26);
    while(TIMER0 -> TCSR & (0x01UL << 26));

    // Compare value = 500,000 ticks at 1 MHz -> interrupt every 500 ms (2 Hz sample rate)
    TIMER0 -> TCMPR = 500000UL;

    /*
     * 1. Prescaler = 47 -> 48 MHz / (47 + 1) = 1 MHz timer tick
     * 2. MODE[28:27] = 01 (Periodic Mode), IE (bit 29) = 1 (Interrupt Enable)
     */
    TIMER0 -> TCSR = ( 47UL << 0 ) | (0x01UL << 29) | (0x01UL << 27) ;

    // Enable Timer0 interrupt in NVIC and start counting (CEN, bit 30)
    NVIC_ClearPendingIRQ(TMR0_IRQn);
    NVIC_SetPriority(TMR0_IRQn,1);
    NVIC_EnableIRQ(TMR0_IRQn);

    TIMER0 -> TCSR |= (0x01UL << 30);
}

void producerTask(void *pvParameters)
{
    (void) pvParameters;
    uint8_t  lut_idx = 0;
    uint32_t seq     = 0;
    TelemetryFrame_t txFrame;

    // Start Timer0 once after the FreeRTOS scheduler is running
    timer0_Init();

    for(;;)
    {
        // Sleep in Blocked state until TMR0_IRQHandler gives xTimerSem (every 500 ms)
        if(xSemaphoreTake(xTimerSem,portMAX_DELAY) == pdTRUE)
        {
            // Populate telemetry frame with sequence ID, sine LUT value, and RTOS tick
            txFrame.seq_id = seq ++;
            txFrame.sample = sine_lut[lut_idx];
            txFrame.timestamp = xTaskGetTickCount();

            // Advance and wrap index 0..15 across the 16-sample sine table
            lut_idx = (lut_idx + 1U) % 16UL;

            // Push a copy of txFrame into the 32-slot queue for consumerTask
            if(xTelemetryQueue != NULL)
            {
                xQueueSend(xTelemetryQueue,&txFrame,pdMS_TO_TICKS(10));
            }
        }
    }
}

/* Convert an unsigned 32-bit integer to ASCII decimal and send over UART1 (no libc/printf) */
void UART1_SendUint(uint32_t val)
{
     char buf[11]; // Max 10 digits for uint32_t + '\0'
     int idx = 10;
     buf[idx] = '\0';
     if(val == 0)
     {
        UART1_SendChar('0');
        return;
     }

     while(val > 0U && idx > 0)
     {
        idx --;
        buf[idx] = (char)('0' + (val % 10U));
        val = val / 10U;
     }
     UART1_SendString(&buf[idx]);
}

void consumerTask(void *pvParameters)
{
    TelemetryFrame_t rxFrame;
    (void) pvParameters;
    for(;;)
    {
        // Block until producerTask pushes a frame into xTelemetryQueue
        if(xQueueReceive(xTelemetryQueue,&rxFrame,portMAX_DELAY) == pdTRUE)
        {
            // Format and stream frame over UART1: "seq=<id>,ts=<ticks>,val=<sample>\r\n"
            UART1_SendString("seq=");
            UART1_SendUint(rxFrame.seq_id);
            UART1_SendString(",ts=");
            UART1_SendUint(rxFrame.timestamp);
            UART1_SendString(",val=");
            UART1_SendUint(rxFrame.sample);
            UART1_SendString("\r\n");

            // Toggle PC.12 LED once per received frame (every 500 ms)
            PC->DOUT ^= (0x01UL << 12);
        }
    }
}

int main()
{
    // 1. Hardware initialization (48 MHz PLL clock, PC.12 LED, UART1 @ 115200 baud)
    SYS_Clock_Init();
    GPIO_Init();
    UART1_Init();

    // 2. Create RTOS objects (32-frame queue + binary semaphore for 500 ms pacing)
    xTelemetryQueue = xQueueCreate(32,sizeof(TelemetryFrame_t));
    xTimerSem = xSemaphoreCreateBinary();

    if(xTelemetryQueue != NULL && xTimerSem != NULL)
    {
        // 3. Create producer & consumer tasks and hand control to FreeRTOS
        xTaskCreate(producerTask,"Producer_Task",128,NULL,1,NULL);
        xTaskCreate(consumerTask,"Consumer_Task",128,NULL,1,NULL);
        vTaskStartScheduler();
    }

    // Safety trap: reached only if heap allocation or scheduler startup fails
    while(1)
    {

    }
}