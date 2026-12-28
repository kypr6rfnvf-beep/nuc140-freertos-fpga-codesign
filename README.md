# NUC140 FreeRTOS & FPGA Co-Design

Bare-metal and FreeRTOS firmware examples, oscilloscope tooling, and host telemetry scripts for the **Nuvoton NUC140** (ARM Cortex-M0 @ 48 MHz).

---

## Chunk 4.1 – 4.5: Structured Telemetry Pipeline

![Chunk 4.1 Telemetry Pipeline Architecture](docs/images/chunk_4_1_telemetry.png)

*(Editable source diagram: [docs/chunk_4_1_telemetry.drawio](docs/chunk_4_1_telemetry.drawio))*

### How It Works ([examples/Chunk_4.1.c](examples/Chunk_4.1.c))
1. **Startup (`main`):** Configures the 48 MHz PLL clock, `PC.12` LED GPIO, and `UART1` (`PB.4`/`PB.5` @ `115200` baud, 8N1), creates the `32`-frame `xTelemetryQueue` (`TelemetryFrame_t`) and `xTimerSem` binary semaphore, spawns `producerTask` and `consumerTask`, and starts the FreeRTOS scheduler.
2. **Timer Pacing (`TMR0_IRQHandler`):** Configured once by `producerTask` to fire every `500 ms` (`TIMER0->TCMPR = 500000UL` @ 1 MHz tick), releasing `xTimerSem` via `xSemaphoreGiveFromISR()`.
3. **Producer (`producerTask`):** Wakes on `xTimerSem`, reads the next value from the 16-sample 12-bit synthetic sine lookup table (`sine_lut`), packs `{ timestamp, sample, seq_id }`, and pushes it into `xTelemetryQueue`.
4. **Consumer (`consumerTask`):** Blocks on `xQueueReceive()`, formats each received frame as `seq=<seq_id>,ts=<timestamp>,val=<sample>\r\n`, streams it over `UART1`, and toggles `PC.12`.

### Build, Flash & Verify Zero Dropped Frames (`Chunk 4.5`)
```sh
# 1. Build and flash firmware to NUC140
make EXAMPLE=Chunk_4.1 flash

# 2. Run 2-minute host continuity check over USB-UART (115200 baud)
python3 host/check_telemetry.py
```
*(Pass `--port /dev/cu.usbserial-XXXX` if multiple USB-serial adapters are connected, or `-v` to print every frame live.)*

---

## Chunk 5.1 – 5.2: Priority Inversion & Mutex Priority Inheritance

![Chunk 5.2 Mutex Priority Inheritance Timeline](docs/images/chunk_5_2_mutex.png)

*(Editable source diagram: [docs/chunk_5_2_mutex.drawio](docs/chunk_5_2_mutex.drawio) · Before/after comparison: [docs/images/chunk_5_1_priority_inversion.png](docs/images/chunk_5_1_priority_inversion.png))*

### Why the Mutex Fixes Priority Inversion (5-Line Notes)
1. **Binary Semaphore bug ([examples/Chunk_5.1.c](examples/Chunk_5.1.c)):** `LowPriorityTask` (prio `1`) holds the binary semaphore while `HighPriorityTask` (prio `3`) blocks waiting on it at `5 ms`.
2. Because a binary semaphore has no owner, `MediumPriorityTask` (prio `2`) preempts `Low` at `10 ms` and hogs the CPU for `100 ms`, stalling `High` (`~105 ms` HIGH pulse on `PC.12`).
3. **Mutex fix ([examples/Chunk_5.2.c](examples/Chunk_5.2.c)):** Enabling `configUSE_MUTEXES 1` in [include/FreeRTOSConfig.h](include/FreeRTOSConfig.h) and swapping to `xSemaphoreCreateMutex()` tracks the lock's owning task.
4. The instant `High` blocks on `xLockMutex` at `5 ms`, FreeRTOS **temporarily boosts `Low` to priority `3`** (Priority Inheritance) so `Medium` (`2 < 3`) cannot preempt it.
5. `Low` finishes its `20 ms` work on time, releases `xLockMutex` (dropping back to prio `1`), and `High` runs immediately—cutting the blocking pulse from **`~105 ms` down to `~15 ms`**.

### Build, Flash & Probe (`PC.12` → `PA.6`)
```sh
# Before fix (Binary Semaphore, ~105 ms HIGH pulse)
make EXAMPLE=Chunk_5.1 flash

# After fix (Mutex with Priority Inheritance, ~15 ms HIGH pulse)
make EXAMPLE=Chunk_5.2 flash

# Open Web Serial Oscilloscope
make scope
```

---

## Other Tools & Examples

- **Web Serial Oscilloscope:** See [host/oscilloscope/README.md](host/oscilloscope/README.md) (`make scope`).
- **Examples in [`examples/`](examples/):**
  - `Chunk_2.1.c`, `Chunk_2.2.c`, `chunk_2.3.c` — FreeRTOS task scheduling, preemption, and `vTaskDelayUntil` jitter testing
  - `Chunk_3.1.c` — Timer0 1 kHz periodic ISR (`PC.12`)
  - `Chunk_3.2.c` — Deferred ISR processing & latency measurement with a Binary Semaphore (`PC.12` / `PC.13`)
  - `Chunk_3.4.c` — Deferred ISR processing & latency measurement with Direct Task Notifications (`vTaskNotifyGiveFromISR`)
  - `Chunk_4.1.c` — Structured 32-frame telemetry queue (`timestamp + sample + seq_id`) over `UART1`
  - `Chunk_5.1.c` — 3-task priority inversion demo with Binary Semaphore (`PC.12` scope pulse)
  - `Chunk_5.2.c` — Priority inheritance fix using FreeRTOS Mutex (`configUSE_MUTEXES 1`)
  - `oscilloscope.c` — ADC + PDMA ping-pong oscilloscope stream
