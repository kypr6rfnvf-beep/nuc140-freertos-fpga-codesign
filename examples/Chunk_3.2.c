/**
 * Chunk 3.2: Deferred Interrupt Processing with a FreeRTOS Binary Semaphore
 *
 * Timer0 fires an interrupt every 1 ms:
 *   - TMR0_IRQHandler toggles PC.12 inside the ISR and gives xTimerSem.
 *   - HighPriorityTask stays Blocked on xSemaphoreTake() until the ISR gives
 *     the semaphore, then wakes up and toggles PC.13.
 * Probing PC.12 and PC.13 on a scope shows the ISR-to-task wakeup latency.
 */

#include "NUC100Series.h"
#include "FreeRTOS.h"
#include "portmacro.h"
#include "projdefs.h"
#include "system_NUC100Series.h"
#include "task.h"
#include "semphr.h"

/* Binary semaphore used by TMR0_IRQHandler to wake HighPriorityTask. */
static SemaphoreHandle_t xTimerSem = NULL;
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

// Configures PC.12 (ISR pin) and PC.13 (Task pin) as push-pull outputs.
void GPIO_Init()
{
    // Unlock System Registers
    SYS -> REGWRPROT = 0x59;
    SYS -> REGWRPROT = 0x16;
    SYS -> REGWRPROT = 0x88;

    // Configure PC.12 and PC.13 as GPIO pins (clear multi-function bits)
    SYS -> GPC_MFP &= ~((0x01UL << 12) | (0x01UL << 13));

    // Configure PC.12 (bits 25:24 = 01) and PC.13 (bits 27:26 = 01) as Push-Pull Output
    PC -> PMD = (PC -> PMD & ~(0x0FUL << 24)) | (0x05UL << 24);

    // Set PC.12 initially High
    PC -> DOUT |= (0x01UL << 12);

    // Lock System Registers
    SYS -> REGWRPROT = 0x00;
}

void TMR0_IRQHandler()
{
    // Verify Timer0 compare-match flag (TIF, bit 0) triggered this interrupt
    if(TIMER0 -> TISR & (0x01UL << 0))
    {
        // Local flag: FreeRTOS sets this to pdTRUE only if the woken task has
        // strictly higher priority than the task that was interrupted.
        BaseType_t xHigherPriorityTaskWoken = pdFALSE;

        // Clear Timer0 interrupt flag (write-1-to-clear) and toggle ISR marker pin PC.12
        TIMER0 -> TISR = (0x01UL << 0);
        PC -> DOUT ^= (0x01UL << 12);

        if(xTimerSem != NULL)
        {
            // Give the semaphore (0 -> 1) and move HighPriorityTask from Blocked -> Ready.
            // Must use the FromISR variant inside an interrupt handler.
            xSemaphoreGiveFromISR(xTimerSem, &xHigherPriorityTaskWoken);

            // If xHigherPriorityTaskWoken == pdTRUE, request PendSV so the CPU
            // switches directly to HighPriorityTask as soon as this ISR exits.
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

    // Compare value = 1000 ticks at 1 MHz -> interrupt every 1 ms (500 Hz toggle)
    TIMER0 -> TCMPR = 1000UL;

    /*
     * 1. Prescaler = 47 -> 48 MHz / (47 + 1) = 1 MHz timer tick
     * 2. MODE[28:27] = 01 (Periodic Mode), IE (bit 29) = 1 (Interrupt Enable)
     */
    TIMER0 -> TCSR = ( 47UL << 0 ) | (0x01UL << 29) | (0x01UL << 27) ;

    // Enable Timer0 interrupt in NVIC and start counting (CEN, bit 30)
    NVIC_ClearPendingIRQ(TMR0_IRQn);
    NVIC_SetPriority(TMR0_IRQn, 1);
    NVIC_EnableIRQ(TMR0_IRQn);

    TIMER0 -> TCSR |= (0x01UL << 30);
}

static void HighPriorityTask(void *pvParameters)
{
    (void) pvParameters;

    // Start Timer0 here (after vTaskStartScheduler()) so interrupts never fire
    // before the FreeRTOS scheduler and Idle task are initialized.
    Timer0_Init();

    for(;;)
    {
        // Sleep in the Blocked state (up to 50 ms) until TMR0_IRQHandler gives xTimerSem.
        // Taking the semaphore consumes it (1 -> 0); execution resumes on the next line.
        if(xSemaphoreTake(xTimerSem, pdMS_TO_TICKS(50)) == pdTRUE)
        {
            // Toggle PC.13 to mark the moment the task runs after waking from the ISR
            PC -> DOUT ^= (0x01UL << 13);
        }
    }
}

int main()
{
    SYS_Clock_Init();
    GPIO_Init();

    // Create the binary semaphore (starts empty = 0) before creating tasks
    xTimerSem = xSemaphoreCreateBinary();
    if(xTimerSem != NULL)
    {
        // Create HighPriorityTask at priority 1 (above the Idle task at priority 0)
        xTaskCreate(HighPriorityTask,"HighPriorityTask", 128, NULL , 1 , NULL );

        // Hand control to FreeRTOS; when all tasks block, FreeRTOS runs the Idle task.
        // Normal execution never returns past this line.
        vTaskStartScheduler();
    }

    // Safety trap: reached only if semaphore creation or scheduler startup failed (e.g. out of heap)
    while(1)
    {

    }
}