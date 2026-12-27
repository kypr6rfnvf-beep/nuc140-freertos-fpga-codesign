#ifndef SCOPE_H
#define SCOPE_H

#include <stdint.h>

/*
 * Non-blocking Web Serial oscilloscope probe on PA.6 (ADC6) -> UART1 (PB.4/PB.5).
 * Call Scope_Init() once after SYS_Clock_Init() (expects 48 MHz HCLK/PLL).
 * Connect any signal (0 - 3.3 V, e.g., jumper from PC.12) to PA.6 and open
 * `make scope` at 115200 baud to view the live waveform.
 *
 * Uses PWMA CH0 (interrupt only, no pin output), ADC6, PDMA0, PDMA1, and UART1.
 * Safe to use with both bare-metal loops and FreeRTOS (0 bytes RTOS heap used).
 */
void Scope_Init(void);
void Scope_InitRate(uint32_t sample_rate_hz);

#endif /* SCOPE_H */
