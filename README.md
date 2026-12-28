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

## Other Tools & Examples

- **Web Serial Oscilloscope:** See [host/oscilloscope/README.md](host/oscilloscope/README.md) (`make scope`).
- **Examples in [`examples/`](examples/):**
  - `Chunk_2.1.c`, `Chunk_2.2.c`, `chunk_2.3.c` — FreeRTOS task scheduling, preemption, and `vTaskDelayUntil` jitter testing
  - `Chunk_3.1.c` — Timer0 1 kHz periodic ISR (`PC.12`)
  - `Chunk_3.2.c` — Deferred ISR processing & latency measurement with a Binary Semaphore (`PC.12` / `PC.13`)
  - `Chunk_3.4.c` — Deferred ISR processing & latency measurement with Direct Task Notifications (`vTaskNotifyGiveFromISR`)
  - `Chunk_4.1.c` — Structured 32-frame telemetry queue (`timestamp + sample + seq_id`) over `UART1`
  - `oscilloscope.c` — ADC + PDMA ping-pong oscilloscope stream
