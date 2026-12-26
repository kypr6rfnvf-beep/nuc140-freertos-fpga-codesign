#include "NUC100Series.h"
#include <stdint.h>
#include <stdbool.h>

#define SAMPLE_COUNT 32
#define UART_BYTES_PER_SAMPLE   6U   /* Max ASCII line: "4095\r\n" */
#define UART_TX_BUF_SIZE        (SAMPLE_COUNT * UART_BYTES_PER_SAMPLE)

//volatile forces the frontend to fetch fresh samples from the SRAM
_Alignas(4) static volatile uint16_t adc_buffer[2][SAMPLE_COUNT];
static volatile uint8_t  active_buf   = 0U;
static volatile uint8_t  ready_buf    = 0U;
static volatile bool     data_ready   = false;
static volatile uint32_t dma_overruns = 0U;
static volatile bool     uart_tx_busy = false;

//Here we put the values once and then its not modified
_Alignas(4) static uint8_t uart_tx_buffer[UART_TX_BUF_SIZE];


void SYS_Clock_Init()
{
    //Unlock system registers
    SYS -> REGWRPROT = 0x59;
    SYS -> REGWRPROT = 0x16;
    SYS -> REGWRPROT = 0x88;

    //Enable 12 MHz High Frequency External Crystal
    CLK -> PWRCON |= (0x01UL << 0);
    
    //Wait till Clock is stable
    while(!(CLK -> CLKSTATUS & (0x01UL << 0)));

    //Configure PLL to 48 MHz
    CLK -> PLLCON = CLK_PLLCON_48MHz_HXT;

    //Wait till Clock is Stable
    while(!(CLK -> CLKSTATUS & (0x01UL << 2)));

    //Select PLL Clock as System Core Clock
    CLK -> CLKSEL0 = (CLK -> CLKSEL0 & ~(0x07UL << 0)) | (0x02UL << 0);
    
    SystemCoreClockUpdate();

    //lock system registers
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

    //Configure PC.12 as Push Pull Output
    PC -> PMD &= ~(0x03UL << 24);
    PC -> PMD |= (0x01UL << 24);

    //lock system registers
    SYS -> REGWRPROT = 0x00;
}

void UART1_Init(void)
{
    // Unlock system registers
    SYS->REGWRPROT = 0x59;
    SYS->REGWRPROT = 0x16;
    SYS->REGWRPROT = 0x88;

    // Multiplex PB4 (UART1_RXD) and PB5 (UART1_TXD)
    SYS->GPB_MFP |= (1UL << 4) | (1UL << 5);

    // Enable UART1 gate clock
    CLK->APBCLK |= (0x01UL << 17);

    // Select PLL clock (48 MHz) as UART clock source
    CLK->CLKSEL1 = (CLK->CLKSEL1 & ~(0x03UL << 24)) | (0x01UL << 24);

    // Set UART clock divider to 1 (UART_N = 0 -> div by 0 + 1)
    CLK->CLKDIV &= ~(0x0FUL << 8);

    // Lock system registers
    SYS->REGWRPROT = 0x00;

    // Line Control: 8 data bits, no parity, 1 stop bit (8N1)
    UART1->LCR = (0x03UL << 0);

    // Flush RX and TX FIFOs (1-byte RX trigger level)
    UART1->FCR = (0x03UL << 1);

     // At the end of UART1_Init():
    UART1->IER |= (0x01UL << 14);  // Enable UART1 TX PDMA request (DMA_TX_EN)

    // Baud rate: 48 MHz / (16 * (24 + 2)) = 115,384 bps (Mode 0)
    UART1->BAUD = 24UL;
}

void PWMA_IRQHandler()
{
    if(PWMA ->PIIR & (0x01UL << 0))
    {
        PWMA -> PIIR = (0x01UL << 0);
        //Need to Implememt the ADC here.
        ADC->ADCR |= (0x01UL << 11); // ADST = 1 (Start ADC conversion) 
    }
}

void PWM0_Init(void)
{
    // Unlock system registers
    SYS->REGWRPROT = 0x59;
    SYS->REGWRPROT = 0x16;
    SYS->REGWRPROT = 0x88;

    // Enable the PWM0/1 Gate Clock source
    CLK->APBCLK |= (0x01UL << 20);

    // Select HCLK (48 MHz) as PWM0/1 clock source
    CLK->CLKSEL1 = (CLK->CLKSEL1 & ~(0x03UL << 28)) | (0x02UL << 28);

    // Configure PA.12 as PWM0 alternate function pin
    SYS->GPA_MFP |= (0x01UL << 12);

    // Lock system registers
    SYS->REGWRPROT = 0x00;

    PA->PMD = (PA->PMD & ~(0x03UL << 24)) | (0x01UL << 24); // PA.12 Push-Pull Output

    // Prescaler = 47 (divides by 48 -> 1 MHz timer clock)
    PWMA->PPR = (47UL << 0);

    // Divider = 1 (0x04 selects /1)
    PWMA->CSR = (0x04UL << 0);

    //Enable the Auto Reload Mode
    PWMA -> PCR = (0x01UL << 3);

    // 1 kHz period, 50% duty cycle
    PWMA->CNR0 = 999UL;
    PWMA->CMR0 = 499UL;

    // Clear stale PWM0 interrupt flag (write-1-to-clear)
    PWMA->PIIR = (0x01UL << 0);

    // Enable Period Interrupt for PWM0
    PWMA->PIER |= (0x01UL << 0);

    NVIC_ClearPendingIRQ(PWMA_IRQn);
    NVIC_EnableIRQ(PWMA_IRQn);

    // Enable PWM0 timer (bit 0)
    PWMA->PCR |= (0x01UL << 0);

    // Enable PWM0 output to pin PA.12
    PWMA->POE |= (0x01UL << 0);
    
}


void ADC_Init()
{
    //Unlock  system registers
    SYS -> REGWRPROT = 0x59;
    SYS -> REGWRPROT = 0x16;
    SYS -> REGWRPROT = 0x88;

    //Enabling the ADC Gate Clock Source
    CLK -> APBCLK |= (0x01UL << 28);

    // Select PLL Clock (01) as ADC Clock Source (bits [3:2])
    CLK->CLKSEL1 = (CLK->CLKSEL1 & ~(0x03UL << 2)) | (0x01UL << 2);

    CLK->CLKDIV = (CLK->CLKDIV & ~(0xFFUL << 16)) | (23UL << 16);

    //Configure ADC.6 (PA.6) as Alternate function pin
    SYS -> GPA_MFP |= (0x01UL << 6);

    // 2. Disable the digital input path on PA.6 to prevent leakage current & noise
    // OFFD bits [22:16] correspond to PA.6:PA.0 -> bit (16 + 6) = 22
    PA->OFFD |= (0x01UL << 22);

    // 3. Ensure PA.6 is in Input mode (00) so the GPIO driver doesn't interfere
    //    PMD bits [13:12] control PA.6
    PA->PMD &= ~(0x03UL << 12);

    //Lock system registers
    SYS -> REGWRPROT = 0x00;

    ADC -> ADSR = ( 0x01UL << 0 );

    //Enable the ADC6 Channel
    ADC -> ADCHER = (0x01UL << 6);

    ADC -> ADCR = ( 0x01UL << 0 ) | (0x01UL << 9);
    // ~20 us+ delay for analog circuitry to stabilize
    for (volatile uint32_t i = 0; i < 1000; i++)
    {

    }
}

//helpers for Sending String Data
void UART1_SendChar(uint8_t ch)
{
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

void PDMA_IRQHandler()
{
    if(PDMA0 -> ISR & (0x01UL << 1))
    {
        PDMA0 -> ISR = 0x01UL << 1;

        if(data_ready)
        {
            dma_overruns ++;
        }

        ready_buf = active_buf;
        active_buf ^= 1U;
        data_ready = true;

        PDMA0 -> DAR = (uint32_t)adc_buffer[active_buf];
        PDMA0 -> BCR = SAMPLE_COUNT * sizeof(uint16_t);
        PDMA0->CSR |= (0x01UL << 23);
    }

    if(PDMA1 -> ISR & (0x01UL << 1))
    {
        PDMA1 -> ISR = (0x01UL << 1);
        uart_tx_busy = false;
    }
}

void PDMA_Init(void)
{
    // Unlock system registers
    SYS->REGWRPROT = 0x59;
    SYS->REGWRPROT = 0x16;
    SYS->REGWRPROT = 0x88;

    // Enable PDMA AHB clock
    CLK->AHBCLK |= (0x01UL << 1);

    // Lock system registers
    SYS->REGWRPROT = 0x00;

    // Enable PDMA Channel 0 (ADC) and Channel 1 (UART1 TX) clocks
    PDMA_GCR->GCRCSR |= (0x03UL << 8);

    // Route ADC_RX -> CH0 and UART1_TX -> CH1
    PDMA_GCR->PDSSR1 = (PDMA_GCR->PDSSR1 & ~((0x0FUL << 24) | (0x0FUL << 12)))
                     | ((0x00UL << 24) | (0x01UL << 12));

    // --- Channel 0: ADC -> SRAM (16-bit, Peripheral-to-Memory) ---
    PDMA0->SAR = (uint32_t)&(ADC->ADPDMA);
    PDMA0->DAR = (uint32_t)adc_buffer[active_buf];
    PDMA0->BCR = SAMPLE_COUNT * sizeof(uint16_t);
    PDMA0->CSR = (0x01UL << 0) | (0x02UL << 4) | (0x00UL << 6) | (0x01UL << 2) | (0x02UL << 19);
    PDMA0->ISR = (0x03UL << 0);   // Clear stale flags
    PDMA0->IER = (0x01UL << 1);   // Enable BLKD_IE

    // --- Channel 1: SRAM -> UART1->THR (8-bit, Memory-to-Peripheral) ---
    PDMA1->SAR = (uint32_t)uart_tx_buffer;
    PDMA1->DAR = (uint32_t)&(UART1->THR);
    PDMA1->CSR = (0x01UL << 0) | (0x00UL << 4) | (0x02UL << 6) | (0x02UL << 2) | (0x01UL << 19);
    PDMA1->ISR = (0x03UL << 0);   // Clear stale flags
    PDMA1->IER = (0x01UL << 1);   // Enable BLKD_IE (do NOT trigger PDMA1 yet!)

    NVIC_ClearPendingIRQ(PDMA_IRQn);
    NVIC_EnableIRQ(PDMA_IRQn);

    // Arm PDMA0 only; PDMA1 is triggered from main() when tx_buffer is ready
    PDMA0->CSR |= (0x01UL << 23);
}

uint32_t format_buffer(const volatile uint16_t *val, uint8_t *dst, uint32_t count)
{
    uint32_t buffer_len = 0;
    for(uint32_t i = 0 ; i < count ; i++ )
    {
        uint16_t sample = val[i] & 0xFFFU;   // Don't destroy the source buffer
        uint8_t stringData[4];
        uint8_t j = 4;

        if(sample == 0U)
        {
            dst[buffer_len++] = (uint8_t)'0';
        }
        else{
            while (sample != 0U && j > 0U)
            {
                j--;
                stringData[j] = (uint8_t)('0' + (sample % 10U));
                sample /= 10U;
            }
            for (uint32_t k = j; k < 4U; k++)
            {
                dst[buffer_len++] = stringData[k];
            }
        }
        dst[buffer_len++] = '\r';
        dst[buffer_len++] = '\n';
    }

    return buffer_len;
}

int main()
{
    SYS_Clock_Init();
    GPIO_Init();
    UART1_Init();
    PDMA_Init();
    ADC_Init();
    PWM0_Init();
    while(1)
    {
        if(data_ready && !uart_tx_busy)
        {
            NVIC_DisableIRQ(PDMA_IRQn);
            uint8_t buf_idx = ready_buf;
            data_ready = false;
            NVIC_EnableIRQ(PDMA_IRQn);

            uint32_t tx_len = format_buffer(adc_buffer[buf_idx], uart_tx_buffer, SAMPLE_COUNT);

            uart_tx_busy = true;
            PDMA1->SAR = (uint32_t)uart_tx_buffer;
            PDMA1->BCR = tx_len;
            PDMA1->CSR |= (0x01UL << 23);
        }
    }
}