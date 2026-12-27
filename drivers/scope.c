#include "scope.h"
#include "NUC100Series.h"
#include <stdbool.h>
#include <stdint.h>

#define SCOPE_SAMPLE_COUNT      16U
#define SCOPE_BYTES_PER_SAMPLE  6U   /* Max ASCII line: "4095\r\n" */
#define SCOPE_TX_BUF_SIZE       (SCOPE_SAMPLE_COUNT * SCOPE_BYTES_PER_SAMPLE)

_Alignas(4) static volatile uint16_t adc_buffer[2][SCOPE_SAMPLE_COUNT];
_Alignas(4) static uint8_t uart_tx_buffer[SCOPE_TX_BUF_SIZE];

static volatile uint8_t  active_buf     = 0U;
static volatile bool     uart_tx_busy   = false;
static volatile uint32_t scope_overruns = 0U;

static uint32_t scope_format_buffer(const volatile uint16_t *src, uint8_t *dst, uint32_t count)
{
    uint32_t len = 0U;

    for (uint32_t i = 0U; i < count; i++)
    {
        uint16_t sample = src[i] & 0x0FFFU;
        uint8_t digits[4];
        uint8_t j = 4U;

        if (sample == 0U)
        {
            dst[len++] = (uint8_t)'0';
        }
        else
        {
            while (sample != 0U && j > 0U)
            {
                j--;
                digits[j] = (uint8_t)('0' + (sample % 10U));
                sample /= 10U;
            }
            for (uint32_t k = j; k < 4U; k++)
            {
                dst[len++] = digits[k];
            }
        }
        dst[len++] = (uint8_t)'\r';
        dst[len++] = (uint8_t)'\n';
    }

    return len;
}

static void scope_uart1_init(void)
{
    SYS->REGWRPROT = 0x59;
    SYS->REGWRPROT = 0x16;
    SYS->REGWRPROT = 0x88;

    /* PB.4 = UART1_RXD, PB.5 = UART1_TXD */
    SYS->GPB_MFP |= (1UL << 4) | (1UL << 5);

    /* Enable UART1 clock and select PLL (48 MHz) / 1 */
    CLK->APBCLK |= (0x01UL << 17);
    CLK->CLKSEL1 = (CLK->CLKSEL1 & ~(0x03UL << 24)) | (0x01UL << 24);
    CLK->CLKDIV &= ~(0x0FUL << 8);

    SYS->REGWRPROT = 0x00;

    UART1->LCR = (0x03UL << 0);   /* 8N1 */
    UART1->FCR = (0x03UL << 1);   /* Reset RX/TX FIFOs */
    UART1->IER |= (0x01UL << 14); /* DMA_TX_EN */
    UART1->BAUD = 24UL;           /* 48 MHz / (16 * (24 + 2)) = 115,384 bps */
}

static void scope_adc_init(void)
{
    SYS->REGWRPROT = 0x59;
    SYS->REGWRPROT = 0x16;
    SYS->REGWRPROT = 0x88;

    /* Enable ADC clock: PLL (48 MHz) / 24 = 2 MHz */
    CLK->APBCLK |= (0x01UL << 28);
    CLK->CLKSEL1 = (CLK->CLKSEL1 & ~(0x03UL << 2)) | (0x01UL << 2);
    CLK->CLKDIV = (CLK->CLKDIV & ~(0xFFUL << 16)) | (23UL << 16);

    /* PA.6 -> ADC6 analog input, disable digital input path */
    SYS->GPA_MFP |= (0x01UL << 6);
    PA->OFFD |= (0x01UL << 22);
    PA->PMD &= ~(0x03UL << 12);

    SYS->REGWRPROT = 0x00;

    ADC->ADSR = (0x01UL << 0);
    ADC->ADCHER = (0x01UL << 6);
    ADC->ADCR = (0x01UL << 0) | (0x01UL << 9); /* ADEN + PTEN (PDMA transfer enable) */

    for (volatile uint32_t i = 0; i < 1000UL; i++)
    {
        __NOP();
    }
}

static void scope_pdma_init(void)
{
    SYS->REGWRPROT = 0x59;
    SYS->REGWRPROT = 0x16;
    SYS->REGWRPROT = 0x88;

    CLK->AHBCLK |= (0x01UL << 1);

    SYS->REGWRPROT = 0x00;

    /* Enable PDMA CH0 and CH1 clocks without clobbering other channels */
    PDMA_GCR->GCRCSR |= (0x03UL << 8);

    /* Route ADC_RX -> CH0, UART1_TX -> CH1 */
    PDMA_GCR->PDSSR1 = (PDMA_GCR->PDSSR1 & ~((0x0FUL << 24) | (0x0FUL << 12)))
                     | ((0x00UL << 24) | (0x01UL << 12));

    /* CH0: ADC->ADPDMA -> adc_buffer[0] (16-bit, fixed src, inc dst) */
    PDMA0->SAR = (uint32_t)&(ADC->ADPDMA);
    PDMA0->DAR = (uint32_t)adc_buffer[active_buf];
    PDMA0->BCR = SCOPE_SAMPLE_COUNT * sizeof(uint16_t);
    PDMA0->CSR = (0x01UL << 0) | (0x02UL << 4) | (0x00UL << 6) | (0x01UL << 2) | (0x02UL << 19);
    PDMA0->ISR = (0x03UL << 0);
    PDMA0->IER = (0x01UL << 1);

    /* CH1: uart_tx_buffer -> UART1->THR (8-bit, inc src, fixed dst) */
    PDMA1->SAR = (uint32_t)uart_tx_buffer;
    PDMA1->DAR = (uint32_t)&(UART1->THR);
    PDMA1->CSR = (0x01UL << 0) | (0x00UL << 4) | (0x02UL << 6) | (0x02UL << 2) | (0x01UL << 19);
    PDMA1->ISR = (0x03UL << 0);
    PDMA1->IER = (0x01UL << 1);

    NVIC_SetPriority(PDMA_IRQn, 3);
    NVIC_ClearPendingIRQ(PDMA_IRQn);
    NVIC_EnableIRQ(PDMA_IRQn);

    /* Arm PDMA0 */
    PDMA0->CSR |= (0x01UL << 23);
}

static void scope_pwm0_init(uint32_t sample_rate_hz)
{
    if (sample_rate_hz < 10UL)
    {
        sample_rate_hz = 10UL;
    }
    if (sample_rate_hz > 2000UL)
    {
        sample_rate_hz = 2000UL;
    }

    uint32_t cnr = (1000000UL / sample_rate_hz);
    if (cnr < 2UL)
    {
        cnr = 2UL;
    }
    cnr -= 1UL;

    SYS->REGWRPROT = 0x59;
    SYS->REGWRPROT = 0x16;
    SYS->REGWRPROT = 0x88;

    CLK->APBCLK |= (0x01UL << 20);
    CLK->CLKSEL1 = (CLK->CLKSEL1 & ~(0x03UL << 28)) | (0x02UL << 28); /* HCLK */

    SYS->REGWRPROT = 0x00;

    /* 48 MHz / (47 + 1) = 1 MHz timer clock for CH0/CH1 */
    PWMA->PPR = (PWMA->PPR & ~0xFFUL) | 47UL;
    PWMA->CSR = (PWMA->CSR & ~0x07UL) | 0x04UL; /* CH0 divider = /1 */

    PWMA->PCR = (PWMA->PCR & ~(0x0FUL << 0)) | (0x01UL << 3); /* CH0 auto-reload */
    PWMA->CNR0 = cnr;
    PWMA->CMR0 = cnr / 2UL;

    PWMA->PIIR = (0x01UL << 0);
    PWMA->PIER |= (0x01UL << 0);

    NVIC_SetPriority(PWMA_IRQn, 3);
    NVIC_ClearPendingIRQ(PWMA_IRQn);
    NVIC_EnableIRQ(PWMA_IRQn);

    /* Start PWM0 internal timer (pin output on PA.12 intentionally left disabled) */
    PWMA->PCR |= (0x01UL << 0);
}

void PWMA_IRQHandler(void)
{
    if (PWMA->PIIR & (0x01UL << 0))
    {
        PWMA->PIIR = (0x01UL << 0);
        ADC->ADCR |= (0x01UL << 11); /* ADST = 1 */
    }
}

void PDMA_IRQHandler(void)
{
    if (PDMA0->ISR & (0x01UL << 1))
    {
        PDMA0->ISR = (0x01UL << 1);

        uint8_t finished_buf = active_buf;
        active_buf ^= 1U;

        PDMA0->DAR = (uint32_t)adc_buffer[active_buf];
        PDMA0->BCR = SCOPE_SAMPLE_COUNT * sizeof(uint16_t);
        PDMA0->CSR |= (0x01UL << 23);

        if (!uart_tx_busy)
        {
            uint32_t tx_len = scope_format_buffer(adc_buffer[finished_buf], uart_tx_buffer, SCOPE_SAMPLE_COUNT);
            uart_tx_busy = true;
            PDMA1->SAR = (uint32_t)uart_tx_buffer;
            PDMA1->BCR = tx_len;
            PDMA1->CSR |= (0x01UL << 23);
        }
        else
        {
            scope_overruns++;
        }
    }

    if (PDMA1->ISR & (0x01UL << 1))
    {
        PDMA1->ISR = (0x01UL << 1);
        uart_tx_busy = false;
    }
}

void Scope_InitRate(uint32_t sample_rate_hz)
{
    active_buf = 0U;
    uart_tx_busy = false;
    scope_overruns = 0U;

    scope_uart1_init();
    scope_pdma_init();
    scope_adc_init();
    scope_pwm0_init(sample_rate_hz);
}

void Scope_Init(void)
{
    Scope_InitRate(1000UL);
}
