# NUC140 Web Serial Oscilloscope

A lightweight, real-time oscilloscope built into your NUC140 microcontroller and browser — connect any `0–3.3 V` signal (such as a FreeRTOS LED pin) to **`PA.6`** and watch the live waveform in Chrome/Edge with **zero FreeRTOS heap overhead** and **no external scope hardware required**.

---

## 1. How Data Moves from Pin to Screen (Simplified)

![NUC140 Oscilloscope Data Transfer Pipeline](../../docs/images/scope_dataflow.jpg)

Think of it as a **6-step relay race** that runs automatically in hardware while your FreeRTOS tasks keep running normally:

1. **Signal Input (`PA.6` / `ADC6`):** You plug a jumper wire from any `0–3.3 V` pin (like `PC.12`) into `PA.6`.
2. **Steady Clock (`PWMA CH0`):** A hardware PWM timer ticks at **`1 kHz`** (once every `1 ms`, or any rate set with `Scope_InitRate()`), telling the ADC *"take a voltage snapshot now!"*
3. **Measure & Store (`ADC` + `PDMA0`):** The 12-bit ADC converts the voltage into a number from **`0` (`0 V`) to `4095` (`3.3 V`)**. **PDMA Channel 0** quietly copies 16 samples straight into SRAM without waking the CPU.
4. **Convert to Text (`ASCII Format`):** Once 16 samples are collected (~`16 ms`), `PDMA_IRQHandler` turns each number into readable text like `2048\r\n` (~`8–10 µs` of CPU time).
5. **Send to PC (`PDMA1` → `UART1`):** **PDMA Channel 1** streams those bytes out of **`PB.5` (`UART1_TX`)** at **`115,200` baud** over your USB-UART adapter — again without tying up the CPU.
6. **Draw the Wave (`Browser Scope`):** The Web Serial web app reads each line, plots it smoothly on an HTML5 `<canvas>`, and computes `Vpp`, `Vavg`, `Vrms`, `Freq`, and `Duty` live.

---

## 2. Why Samples Aren't Missed (Ping-Pong Double Buffering)

![NUC140 Oscilloscope Ping-Pong Double Buffering](../../docs/images/scope_pingpong.jpg)

If there were only one buffer, sending samples over UART could collide with new ADC samples arriving. Instead, [drivers/scope.c](../../drivers/scope.c) uses **two 16-sample buffers (`Buffer A` and `Buffer B`)**:

- While **`PDMA0`** fills **Buffer A** with fresh ADC readings (`0..15`), **`PDMA1`** is busy sending the finished **Buffer B** out through **`UART1`**.
- The instant Buffer A reaches 16 samples, they **swap roles**: `PDMA0` immediately starts filling Buffer B while Buffer A gets formatted and sent.
- Result: **continuous, zero-gap streaming** alongside your FreeRTOS tasks.

---

## 3. Oscilloscope Controls & Interface

![NUC140 Web Serial Oscilloscope UI](../../docs/images/scope_ui.png)

| Control | Shortcut | What it does |
| :--- | :---: | :--- |
| **`Connect Serial`** | — | Opens your USB-UART port (e.g. `usbserial-*` at `115200` baud). |
| **`Demo Signal`** | — | Built-in waveform simulator (`Sine`, `Square`, `PWM 25%`, `Triangle`, `Sawtooth`) — works offline with no board. |
| **`Freeze` / `Resume`** | `Space` | Pauses the moving trace (`FROZEN`) so you can inspect edges, then resumes live streaming. |
| **`Cursors`** | `C` | Turns on `T1`/`T2` & `V1`/`V2` lines. **Click anywhere** on the wave to place `T1`, click again to place `T2`, and read **Period (`Δt`)** and frequency directly (or drag lines). |
| **`Minimize` / `Maximize`** | `M` / `F` | **`Minimize`** shrinks the trace to a `96 px` strip and expands Raw UART; **`Maximize`** expands the trace full-window (`Esc` restores). |
| **`Mode`** | — | **`Roll (Live)`** scrolls continuously until `Freeze`; **`Auto` / `Normal` / `Single`** lock onto rising/falling trigger edges. |
| **`CSV` / `PNG`** | — | Downloads captured samples as `.csv` or a screenshot as `.png`. |

---

## 4. Quick Setup (1 Line in Firmware)

### Wiring
| NUC140 Pin | Function | Connect To |
| :--- | :--- | :--- |
| **`PA.6`** | `ADC6` Analog Input (`0–3.3 V`) | Pin you want to probe (e.g. jumper from `PC.12`) |
| **`PB.5`** | `UART1_TX` | USB-UART Adapter `RX` |
| **`PB.4`** | `UART1_RX` | USB-UART Adapter `TX` *(optional)* |
| **`GND`** | Common Ground | USB-UART Adapter `GND` |

### Firmware (`main.c`)
```c
#include "NUC100Series.h"
#include "scope.h"

int main(void)
{
    SYS_Clock_Init(); /* 48 MHz HCLK/PLL */
    GPIO_Init();
    Scope_Init();     /* 1 kHz probe on PA.6 -> UART1 @ 115200 baud */
    /* ...create FreeRTOS tasks & vTaskStartScheduler()... */
}
```
*(Tip: when probing `1 ms` toggles, call `Scope_InitRate(1500);` and set `Sample Rate = 1500` in the UI so sampling doesn't phase-lock to the `1 kHz` SysTick.)*

### Build, Flash & Open
```sh
make EXAMPLE=multitask_scheduling flash
make scope
```
Open **`http://127.0.0.1:8000/`** in Chrome or Edge, click **`Connect Serial`**, and select your `usbserial-*` port (close VS Code's Serial Monitor first if it says *"Failed to open serial port"*).
