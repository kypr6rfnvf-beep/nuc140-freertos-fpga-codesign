/**
 * Stack Overflow Detection, Malloc Failed Hook & Headroom Telemetry
 *
 * Uses FreeRTOSConfig.h safety settings:
 *   - configCHECK_FOR_STACK_OVERFLOW = 2 (0xA5A5A5A5 canary on bottom 16 bytes)
 *   - configUSE_MALLOC_FAILED_HOOK     = 1 (catches heap_4 OOM inside pvPortMalloc)
 *   - INCLUDE_uxTaskGetStackHighWaterMark = 1
 *
 * Select mode via DEMO_MODE (or pass OPT="-O0 -DDEMO_MODE=1" to make):
 *   - DEMO_MODE 0: Normal monitor. TIMER0 fires every 100 ms -> TMR0_IRQHandler wakes
 *                  MonitorTask via direct task notification (0 B extra heap) to stream
 *                  stack high-water mark, free heap, and minimum-ever heap over UART1
 *                  (PB.5 @ 115200 baud) while toggling LED PC.12.
 *   - DEMO_MODE 1: Stack overflow demo. OverflowTask (64 words = 256 B) recurses gently
 *                  with vTaskDelay() until context switch detects wiped 0xA5 canary
 *                  and triggers vApplicationStackOverflowHook().
 *   - DEMO_MODE 2: Heap exhaustion demo. MallocTestTask allocates 512 B chunks until the
 *                  4096 B heap_4 pool runs out and triggers vApplicationMallocFailedHook().
 */

#include "NUC100Series.h"
#include "system_NUC100Series.h"
#include "FreeRTOS.h"
#include "task.h"

/* 0 = Normal stack/heap monitor (Task 3)
 * 1 = Stack overflow hook demo (Task 4)
 * 2 = Malloc failed hook demo (Task 5) */
#ifndef DEMO_MODE
#define DEMO_MODE 0
#endif

#if (DEMO_MODE == 0)
static TaskHandle_t xMonitorTask = NULL;
#endif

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

    //Configure PLL Clock to 48 MHz
    CLK -> PLLCON = CLK_PLLCON_48MHz_HXT;

    //Wait till the clock is stable
    while(!(CLK -> CLKSTATUS & (0x01UL << 2)));

    //Select PLL Clock as Core Clock
    CLK -> CLKSEL0 = (CLK -> CLKSEL0 & ~(0x07UL << 0)) | (0x02UL << 0);

    SystemCoreClockUpdate();

    //Lock System Registers
    SYS -> REGWRPROT = 0x00;
}

void GPIO_Init()
{
    //Unlock System Registers
    SYS -> REGWRPROT = 0x59;
    SYS -> REGWRPROT = 0x16;
    SYS -> REGWRPROT = 0x88;

    //Configures PC.12 as GPIO_Pin
    SYS -> GPC_MFP &= ~(0x01UL << 12);

    //Configures PC.12 as Push Pull Output Mode
    PC -> PMD = (PC -> PMD & ~(0x03UL << 24)) | (0x01UL << 24);

    //Configure GPIO pin as Low
    PC -> DOUT &= ~(0x01UL << 12);

    SYS -> REGWRPROT = 0x00;

}

void UART1_Init()
{
    //Unlock System registers
    SYS -> REGWRPROT = 0x59;
    SYS -> REGWRPROT = 0x16;
    SYS -> REGWRPROT = 0x88;

    //Enable the UART1 Gate Clock
    CLK -> APBCLK |= (0x01UL << 17);

    //Select PLL as UART1 Clock Source
    CLK -> CLKSEL1 = (CLK -> CLKSEL1 & ~(0x03UL << 24)) | (0x01UL << 24);

    //Set Clock Divider as 1
    CLK -> CLKDIV &= ~(0x0FUL << 8);

    //Multiplex PB.4 (UART1_RXD) and PB.5 (UART1_TXD)
    SYS -> GPB_MFP |= (0x03UL << 4);

    //Lock System Registers
    SYS -> REGWRPROT = 0x00;

    //Reset the TX and RX FIFO Buffers
    UART1 ->FCR = (0x03UL << 1);

    //Configure LCR as 1 start + 8 data + 1 stop
    UART1 -> LCR = (0x03UL << 0);

    /* Mode 0 baud rate: 48 MHz / (16 * (24 + 2)) = 115,384 bps (~115200) */
    UART1 -> BAUD = 24UL;
}

void UART1_SendChar(uint8_t ch)
{
    /* Wait while TX FIFO is full (TX_FULL = bit 23); polling works even with IRQs off */
    while(UART1 -> FSR & (0x01UL << 23));
    UART1 -> THR = ch;
}

void UART1_SendString(const char *str)
{
    while(*str != '\0')
    {
        UART1_SendChar((uint8_t)*str);
        str ++;
    }
}

void UART1_SendUInt(uint32_t val)
{
    char buf[12];
    uint8_t idx = 11;
    buf[idx] = '\0';
    if(val == 0)
    {
        UART1_SendChar('0');
        return;
    }
    else
    {
        while(val > 0 && idx > 0)
        {
            idx --;
            buf[idx] = (char)('0' + val % 10UL);
            val = val / 10UL;
        }
    }
    UART1_SendString(&buf[idx]);
}

/* Strong override of weak hook in rtos/freertos_support.c; called automatically
 * during vTaskSwitchContext() when the bottom 16 canary bytes (0xA5) are stomped. */
void vApplicationStackOverflowHook(TaskHandle_t xTask, char *pcTaskName)
{
    (void)xTask;
    taskDISABLE_INTERRUPTS();      /* Freeze scheduler/timers before logging fault */
    PC -> DOUT &= ~(0x01UL << 12); /* Solid LED ON (active-low) */
    UART1_SendString("\r\nSTACK OVERFLOW: ");
    UART1_SendString(pcTaskName);
    UART1_SendString("\r\n");
    for (;;)
    {
    }
}

/* Strong override of weak hook in rtos/freertos_support.c; called inside
 * pvPortMalloc() when the 4096 B heap_4 pool cannot satisfy an allocation. */
void vApplicationMallocFailedHook(void)
{
    taskDISABLE_INTERRUPTS();      /* Freeze scheduler/timers before logging fault */
    PC -> DOUT &= ~(0x01UL << 12); /* Solid LED ON (active-low) */
    UART1_SendString("\r\nMALLOC FAILED!\r\n");
    for (;;)
    {
    }
}

#if (DEMO_MODE == 0)
void TMR0_IRQHandler()
{
    BaseType_t xHighPriorityTaskWoken = pdFALSE;
    /* Confirm Timer0 compare-match interrupt flag (TIF, bit 0) */
    if(TIMER0 -> TISR & (0x01UL << 0))
    {
        TIMER0 -> TISR = (0x01UL << 0); /* Write-1-to-clear TIF */
        if(xMonitorTask != NULL)
        {
            /* Direct notification wakes MonitorTask with 0 B extra heap overhead */
            vTaskNotifyGiveFromISR(xMonitorTask , &xHighPriorityTaskWoken);
            portYIELD_FROM_ISR(xHighPriorityTaskWoken);
        }
    }
}

void Timer0_Init()
{
    //Unlock system Registers
    SYS -> REGWRPROT = 0x59;
    SYS -> REGWRPROT = 0x16;
    SYS -> REGWRPROT = 0x88;

    //Enable Timer Gate Clock
    CLK -> APBCLK |= (0x01UL << 2);

    //Configure Core clock as Timer Clock
    CLK -> CLKSEL1 = (CLK -> CLKSEL1 & ~(0x07UL << 8)) | (0x02UL << 8);

    //Lock System Registers
    SYS -> REGWRPROT = 0x00;

    //Clear Stale TISR register
    TIMER0 -> TISR = (0x01UL << 0);

    //Reset Prescale Counter and Counter Control Register
    TIMER0 -> TCSR = (0x01UL << 26);
    while(TIMER0 -> TCSR & (0x01UL << 26));

    /*
    1. Prescale as 47
    2. Mode as Periodic Mode
    3. Enable Timer Interrupt
    */
   TIMER0 -> TCSR = (47UL << 0) | (0x01UL << 27) | (0x01UL << 29);

    /* 100 ms period at 1 MHz timer tick (48 MHz / (47 + 1)) */
    TIMER0->TCMPR = 100000UL;

    NVIC_SetPriority(TMR0_IRQn, 1);
    NVIC_ClearPendingIRQ(TMR0_IRQn);
    NVIC_EnableIRQ(TMR0_IRQn);

    /* Start TIMER0 counting */
    TIMER0 -> TCSR |= (0x01UL << 30);

}


void MonitorTask(void * pvParameters)
{
    (void) pvParameters;
    /* Start TIMER0 inside the task so xMonitorTask and scheduler are ready */
    Timer0_Init();
    for(;;)
    {
        if(ulTaskNotifyTake(pdTRUE, portMAX_DELAY) > 0UL)
        {
            /* uxTaskGetStackHighWaterMark returns 4-byte words on Cortex-M0 */
            uint32_t stackFreeBytes = (uint32_t)uxTaskGetStackHighWaterMark(NULL) * 4UL;
            uint32_t heapFree = (uint32_t)xPortGetFreeHeapSize();
            uint32_t heapMin = (uint32_t)xPortGetMinimumEverFreeHeapSize();

            UART1_SendString("stack_hwm=");
            UART1_SendUInt(stackFreeBytes);
            UART1_SendString(" B, heap_free=");
            UART1_SendUInt(heapFree);
            UART1_SendString(" B, heap_min=");
            UART1_SendUInt(heapMin);
            UART1_SendString(" B\r\n");

            PC -> DOUT ^= (0x01UL << 12);
        }
    }
}
#elif (DEMO_MODE == 1)
/* Step down the 256 B stack gradually and yield each frame so PendSV catches the
 * overwritten 0xA5 canary cleanly before distant heap/TCB memory is corrupted. */
static void RecurseAndSwitch(uint32_t depth)
{
    volatile uint8_t pad[32];
    pad[0] = (uint8_t)depth;
    pad[31] = (uint8_t)depth;

    UART1_SendString("overflow depth=");
    UART1_SendUInt(depth);
    UART1_SendString("\r\n");

    vTaskDelay(pdMS_TO_TICKS(100)); /* Context switch checks 0xA5 guard strip */
    if (depth < 20UL)
    {
        RecurseAndSwitch(depth + 1UL);
    }
}

void OverflowTask(void *pvParameters)
{
    (void)pvParameters;
    RecurseAndSwitch(1UL);
    for (;;)
    {
    }
}
#elif (DEMO_MODE == 2)
/* Repeatedly leak 512 B heap blocks until the 4096 B heap_4 pool runs dry. */
void MallocTestTask(void *pvParameters)
{
    (void)pvParameters;
    uint32_t block = 1UL;
    for (;;)
    {
        UART1_SendString("alloc #");
        UART1_SendUInt(block);
        UART1_SendString(" free_before=");
        UART1_SendUInt((uint32_t)xPortGetFreeHeapSize());
        UART1_SendString(" B\r\n");
        block++;

        void *p = pvPortMalloc(512U); /* Triggers vApplicationMallocFailedHook on OOM */
        (void)p;
        vTaskDelay(pdMS_TO_TICKS(200));
    }
}
#endif


int main()
{
    SYS_Clock_Init();
    GPIO_Init();
    UART1_Init();

#if (DEMO_MODE == 0)
    UART1_SendString("stack_heap_safety boot (DEMO_MODE=0 monitor)\r\n");
    xTaskCreate(MonitorTask, "MonitorTask", 128, NULL, 1, &xMonitorTask);
#elif (DEMO_MODE == 1)
    UART1_SendString("stack_heap_safety boot (DEMO_MODE=1 stack overflow)\r\n");
    xTaskCreate(OverflowTask, "OverflowTask", 64, NULL, 2, NULL); /* 64 words = 256 B */
#elif (DEMO_MODE == 2)
    UART1_SendString("stack_heap_safety boot (DEMO_MODE=2 malloc fail)\r\n");
    xTaskCreate(MallocTestTask, "MallocTest", 128, NULL, 2, NULL);
#endif
    
    //Start Scheduler
    vTaskStartScheduler();
    while(1)
    {
        
    }
}