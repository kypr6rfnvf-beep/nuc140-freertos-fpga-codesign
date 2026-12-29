# NUC140 FreeRTOS Firmware & Zero-Heap DMA Oscilloscope

Bare-metal and deterministic FreeRTOS firmware examples, a zero-heap ADC+PDMA Web Serial oscilloscope driver, and host verification tooling for the **Nuvoton NUC140** (ARM Cortex-M0 @ 48 MHz PLL from 12 MHz HXT).

---

## Quick Start & Build System

The [Makefile](Makefile) compiles with `clang` (`--target=arm-none-eabi -mcpu=cortex-m0 -mthumb`), links with `arm-none-eabi-ld`, and flashes via `openocd` (`interface/nulink.cfg`, `target/numicro.cfg`). It automatically links FreeRTOS when an example includes `FreeRTOS.h` (`RTOS=1`) and the oscilloscope driver when it includes `scope.h` (`SCOPE=1`).

```sh
# Build and flash any example (defaults to EXAMPLE=baremetal_blink)
make EXAMPLE=mutex_priority_inheritance flash

# Compile every example in examples/*.c in parallel
make all-examples

# Launch the Web Serial Oscilloscope (http://127.0.0.1:8000/)
make scope

# Other useful targets
make compile_commands   # Generate compile_commands.json for clangd/IDE
make reset              # Reset and run MCU via OpenOCD
make debug-server       # Start OpenOCD GDB server on :3333
make clean              # Remove build/
```

FreeRTOS is configured in [include/FreeRTOSConfig.h](include/FreeRTOSConfig.h) (`configCPU_CLOCK_HZ` = 48 MHz, `configTICK_RATE_HZ` = 1000, `configMAX_PRIORITIES` = 5, `configTOTAL_HEAP_SIZE` = 4096 B with `heap_4.c`, `configUSE_MUTEXES` = 1, `configUSE_MALLOC_FAILED_HOOK` = 1, `configCHECK_FOR_STACK_OVERFLOW` = 2).

---

## What's Covered So Far

### Phase 1 – 2: Bare-Metal, FreeRTOS Bring-Up & Deterministic Timing

| Example | Topic | Pins / Peripherals | Key Takeaways |
| :--- | :--- | :--- | :--- |
| [examples/baremetal_blink.c](examples/baremetal_blink.c) | Bare-metal GPIO blink | `PC.12` (active-low LED) | Direct `GPC_MFP` / `PMD` / `DOUT` register control with a busy-wait loop. |
| [examples/rtos_blink.c](examples/rtos_blink.c) | First FreeRTOS task | `PC.12`, 48 MHz PLL | Initializes the 12 MHz HXT → 48 MHz PLL clock and runs `vBlinkTask` with `vTaskDelay(1000 ms)`. |
| [examples/multitask_scheduling.c](examples/multitask_scheduling.c) | Multi-task scheduling & scope | `PC.12`, `PC.13`, `PA.6` | Two tasks at priorities `1` (`1000 ms`) and `2` (`500 ms`) with `Scope_Init()` enabled. |
| [examples/periodic_preemption.c](examples/periodic_preemption.c) | Periodic control & preemption | `PC.12`, `PC.13` | `ControlTask` (prio `2`) uses `vTaskDelayUntil()` for a locked 1 kHz / ~100 µs pulse on `PC.12`, preempting `BackgroundTask` (prio `1`, 5 ms on `PC.13`). |
| [examples/jitter_load_test.c](examples/jitter_load_test.c) | Jitter test under CPU load | `PC.12`, `TIMER0` | `BlinkingTask1` (prio `2`, 1 ms `vTaskDelayUntil`) maintains low jitter despite `DummyLoadTask` (prio `1`) running 2 ms `TIMER0` busy delays. |

---

### Phase 3: Hardware Timer Interrupts & Deferred ISR Processing

| Example | Topic | Pins / Mechanism | Key Takeaways |
| :--- | :--- | :--- | :--- |
| [examples/timer0_periodic_isr.c](examples/timer0_periodic_isr.c) | Periodic `TIMER0` ISR | `PC.12`, `TMR0_IRQHandler` | Bare-metal `TIMER0` configured at 1 MHz tick (`PRESCALE = 47`), `TCMPR = 1000` (1 kHz) toggling `PC.12` inside the ISR. |
| [examples/isr_binary_semaphore.c](examples/isr_binary_semaphore.c) | Deferred ISR via Binary Semaphore | `PC.12` (ISR), `PC.13` (Task) | `TMR0_IRQHandler` toggles `PC.12` and wakes `HighPriorityTask` via `xSemaphoreGiveFromISR()` + `portYIELD_FROM_ISR()`; probing `PC.12` vs. `PC.13` reveals ISR-to-task wakeup latency. |
| [examples/isr_task_notification.c](examples/isr_task_notification.c) | Deferred ISR via Task Notification | `PC.12` (ISR), `PC.13` (Task) | Replaces the binary semaphore with `vTaskNotifyGiveFromISR()` / `ulTaskNotifyTake()`, eliminating `Queue_t` heap allocation and reducing dispatch latency. |

---

### Phase 4: Structured Telemetry Pipeline

![Telemetry Pipeline Architecture](docs/images/uart_telemetry_pipeline.png)

*(Editable source diagram: [docs/uart_telemetry_pipeline.drawio](docs/uart_telemetry_pipeline.drawio))*

#### How It Works ([examples/uart_telemetry_pipeline.c](examples/uart_telemetry_pipeline.c))
1. **Startup (`main`):** Configures the 48 MHz PLL clock, `PC.12` LED GPIO, and `UART1` (`PB.4`/`PB.5` @ `115200` baud, 8N1), creates the `32`-frame `xTelemetryQueue` (`TelemetryFrame_t`) and `xTimerSem` binary semaphore, spawns `producerTask` and `consumerTask`, and starts the FreeRTOS scheduler.
2. **Timer Pacing (`TMR0_IRQHandler`):** Configured once by `producerTask` to fire every `500 ms` (`TIMER0->TCMPR = 500000UL` @ 1 MHz tick), releasing `xTimerSem` via `xSemaphoreGiveFromISR()`.
3. **Producer (`producerTask`):** Wakes on `xTimerSem`, reads the next value from the 16-sample 12-bit synthetic sine lookup table (`sine_lut`), packs `{ timestamp, sample, seq_id }`, and pushes it into `xTelemetryQueue`.
4. **Consumer (`consumerTask`):** Blocks on `xQueueReceive()`, formats each received frame as `seq=<seq_id>,ts=<timestamp>,val=<sample>\r\n`, streams it over `UART1`, and toggles `PC.12`.

#### Build, Flash & Verify Zero Dropped Frames
```sh
# 1. Build and flash firmware to NUC140
make EXAMPLE=uart_telemetry_pipeline flash

# 2. Run 2-minute host continuity check over USB-UART (115200 baud)
python3 host/check_telemetry.py
```
*(Pass `--port /dev/cu.usbserial-XXXX` if multiple USB-serial adapters are connected, or `-v` to print every frame live.)*

---

### Phase 5: Priority Inversion & Mutex Priority Inheritance

![Mutex Priority Inheritance Timeline](docs/images/mutex_priority_inheritance.png)

*(Editable source diagram: [docs/mutex_priority_inheritance.drawio](docs/mutex_priority_inheritance.drawio) · Before/after comparison: [docs/images/priority_inversion_demo.png](docs/images/priority_inversion_demo.png))*

#### Why the Mutex Fixes Priority Inversion
1. **Binary Semaphore bug ([examples/priority_inversion_demo.c](examples/priority_inversion_demo.c)):** `LowPriorityTask` (prio `1`) holds the binary semaphore while `HighPriorityTask` (prio `3`) blocks waiting on it at `5 ms`.
2. Because a binary semaphore has no owner, `MediumPriorityTask` (prio `2`) preempts `Low` at `10 ms` and hogs the CPU for `100 ms`, stalling `High` (`~105 ms` HIGH pulse on `PC.12`).
3. **Mutex fix ([examples/mutex_priority_inheritance.c](examples/mutex_priority_inheritance.c)):** Enabling `configUSE_MUTEXES 1` in [include/FreeRTOSConfig.h](include/FreeRTOSConfig.h) and swapping to `xSemaphoreCreateMutex()` tracks the lock's owning task.
4. The instant `High` blocks on `xLockMutex` at `5 ms`, FreeRTOS **temporarily boosts `Low` to priority `3`** (Priority Inheritance) so `Medium` (`2 < 3`) cannot preempt it.
5. `Low` finishes its `20 ms` work on time, releases `xLockMutex` (dropping back to prio `1`), and `High` runs immediately—cutting the blocking pulse from **`~105 ms` down to `~15 ms`**.

#### Build, Flash & Probe (`PC.12` → `PA.6`)
```sh
# Before fix (Binary Semaphore, ~105 ms HIGH pulse)
make EXAMPLE=priority_inversion_demo flash

# After fix (Mutex with Priority Inheritance, ~15 ms HIGH pulse)
make EXAMPLE=mutex_priority_inheritance flash

# Open Web Serial Oscilloscope
make scope
```

---

### Phase 6: Stack Overflow Detection, Heap Hooks & Headroom Telemetry

*(Reference notes: [docs/stack_heap_safety.md](docs/stack_heap_safety.md) · [docs/freertos_api_cheat_sheet.md](docs/freertos_api_cheat_sheet.md))*

#### What [examples/stack_heap_safety.c](examples/stack_heap_safety.c) Covers
1. **Runtime Safety Config ([include/FreeRTOSConfig.h](include/FreeRTOSConfig.h) & [rtos/freertos_support.c](rtos/freertos_support.c)):** Enables `configCHECK_FOR_STACK_OVERFLOW = 2` (16-byte `0xA5A5A5A5` stack canary checked on context switch), `configUSE_MALLOC_FAILED_HOOK = 1`, and `INCLUDE_uxTaskGetStackHighWaterMark = 1`, with `__attribute__((weak))` default fault hooks so earlier examples keep linking cleanly.
2. **Normal Headroom Monitor (`DEMO_MODE 0`):** `TIMER0` fires every `100 ms` and wakes `MonitorTask` via direct task notification (`0 B` extra heap) to stream `stack_hwm` (bytes), `heap_free`, and `heap_min` over `UART1` (`115200` baud) while toggling `PC.12`.
3. **Stack Overflow Demo (`DEMO_MODE 1`):** `OverflowTask` (`64` words = `256 B` stack) steps recursively with `vTaskDelay()` until the overwritten `0xA5` canary triggers `vApplicationStackOverflowHook()`, freezing interrupts, lighting `PC.12`, and printing `STACK OVERFLOW: OverflowTask`.
4. **Heap Exhaustion Demo (`DEMO_MODE 2`):** `MallocTestTask` allocates `512 B` blocks via `pvPortMalloc()` until the shared `4096 B` `heap_4` pool runs out and triggers `vApplicationMallocFailedHook()` (`MALLOC FAILED!`).

```sh
# Normal monitor (DEMO_MODE 0)
make EXAMPLE=stack_heap_safety flash

# Stack overflow hook demo (DEMO_MODE 1)
rm -f build/examples/stack_heap_safety.o && make EXAMPLE=stack_heap_safety OPT="-O0 -DDEMO_MODE=1" flash

# Heap exhaustion hook demo (DEMO_MODE 2)
rm -f build/examples/stack_heap_safety.o && make EXAMPLE=stack_heap_safety OPT="-O0 -DDEMO_MODE=2" flash
```

---

## Built-In Web Serial Oscilloscope & Host Tools

- **Reusable Scope Driver ([include/scope.h](include/scope.h), [drivers/scope.c](drivers/scope.c)):** Call `Scope_Init()` (1 kHz default) or `Scope_InitRate(hz)` to stream `PA.6` (`ADC6`) over `UART1` (`PB.5` @ `115200` baud) using `PWMA CH0` + `PDMA0`/`PDMA1` ping-pong double buffering with **0 bytes of FreeRTOS heap**.
- **Standalone Scope Firmware ([examples/oscilloscope.c](examples/oscilloscope.c)):** Dedicated 32-sample ping-pong ADC + PDMA oscilloscope demo.
- **Browser UI ([host/oscilloscope/](host/oscilloscope/)):** Web Serial oscilloscope with `Roll`/`Auto`/`Normal`/`Single` trigger modes, `Freeze`/`Resume`, `T1`/`T2` & `V1`/`V2` cursors, live `Vpp`/`Vavg`/`Vrms`/`Freq`/`Duty` readouts, offline demo waveforms, and CSV/PNG export. See [host/oscilloscope/README.md](host/oscilloscope/README.md).
- **Telemetry Verifier ([host/check_telemetry.py](host/check_telemetry.py)):** Checks `seq_id` continuity, dropped frames, malformed lines, and timing over USB-UART.

---

## Repository Structure

```text
.
├── Makefile                    # Clang + arm-none-eabi-ld + OpenOCD build/flash rules
├── include/                    # FreeRTOSConfig.h, scope.h, bit_ops.h, freestanding headers
├── drivers/                    # Reusable NUC140 peripheral drivers (scope.c)
├── examples/                   # Progressive bare-metal & FreeRTOS firmware examples
├── rtos/                       # FreeRTOS kernel (ARM_CM0 port, heap_4) + C runtime helpers
├── startup/                    # Startup support code
├── host/
│   ├── check_telemetry.py      # UART1 telemetry continuity checker
│   └── oscilloscope/           # Web Serial Oscilloscope web app + README
├── docs/                       # Architecture diagrams (.drawio/.png) + RTOS study guides & cheat sheet
└── BSP/NUC100BSP/              # Nuvoton NUC100/NUC140 CMSIS & StdDriver BSP
```
