# Stack & Heap Safety Study Guide: Stack Overflow, Heap Exhaustion & Hooks (NUC140 Cortex-M0)

> **Target Platform:** Nuvoton NUC140 (ARM Cortex-M0 @ 48 MHz PLL)  
> **RTOS Configuration (`include/FreeRTOSConfig.h`):** Preemptive scheduler, `1000 Hz` tick, `4096 B` total heap (`heap_4.c`), `configMINIMAL_STACK_SIZE = 64` words (`256 B`).

---

## 1. Why Stack & Heap Safety Matters

On a small microcontroller with **4 KB of FreeRTOS heap** and **no MMU (Memory Management Unit)**, two bugs can corrupt memory silently without crashing immediately:

1. **Stack Overflow:** A task uses more stack than it was given in `xTaskCreate()`, overwriting adjacent heap structures, other tasks' stacks, or global variables.
2. **Heap Exhaustion (Out of Memory / OOM):** `xTaskCreate()`, `xQueueCreate()`, or `pvPortMalloc()` fails to find a large enough free block in the `4096`-byte `heap_4` pool and returns `NULL`.

This module turns on FreeRTOS's built-in detection hooks and runtime headroom monitors so these failures are **caught loudly and deterministically** instead of turning into random crashes minutes later.

---

## 2. How Task Stacks Work on ARM Cortex-M0

### Two Stack Pointers: `PSP` vs `MSP`
ARM Cortex-M0 has two hardware stack pointers:
- **`MSP` (Main Stack Pointer):** Used during reset/startup and inside **all ISRs** (interrupt service routines).
- **`PSP` (Process Stack Pointer):** Used by **FreeRTOS tasks** while normal thread code executes.

### Stack Growth & Sizing Gotcha
- On ARM Cortex-M0, the stack grows **downward** (from **high memory address → low memory address**).
- **Critical `xTaskCreate()` gotcha:** The `usStackDepth` parameter is in **4-byte words**, NOT bytes!
  - `64` words = `64 × 4` = **`256` bytes**
  - `128` words = `128 × 4` = **`512` bytes**

---

## 3. How a Context Switch Causes a Stack Overflow

Think of a task's stack as a **256-byte suitcase**. Even if the task's own C functions stay inside those 256 bytes, **pausing the task during a context switch still consumes 68 bytes on that task's `PSP` stack**.

### What gets pushed during `PendSV_Handler`
Look at `rtos/FreeRTOS/portable/GCC/ARM_CM0/portasm.c` (`PendSV_Handler`):

1. **Hardware Exception Frame (`32 bytes`):**
   When an interrupt or `PendSV` preempts a running task, the Cortex-M0 CPU automatically pushes **8 registers** onto the task's `PSP` stack before switching to handler mode:
   - `R0, R1, R2, R3, R12, LR, PC, xPSR` (`8 × 4 = 32 bytes`)
2. **FreeRTOS Software Context Save (`36 bytes`):**
   Inside `PendSV_Handler`, FreeRTOS subtracts 36 bytes (`subs r0, r0, #36`) and saves **9 more registers** onto that same `PSP` stack:
   - `LR` (`EXC_RETURN`), `R4–R7`, and `R8–R11` (`9 × 4 = 36 bytes`)

**Total context-switch overhead on the outgoing task's stack = `32 + 36 = 68 bytes`.**  
*(Note: Even a normal hardware ISR like `TMR0_IRQHandler` pushes the 32-byte hardware frame onto the interrupted task's `PSP` stack first, while the ISR's own local variables go onto `MSP`.)*

### Step-by-Step Overflow Scenario (256-Byte Stack Example)

```text
High Address  +------------------------------------------+
              |  Task local variables & call frames      |
              |  (e.g., 216 bytes used -> 40 B left)     |
              +------------------------------------------+ <-- PSP before switch
              |  32 B: CPU hardware push (R0-R3, PC...)  |
              +------------------------------------------+
              |  [ 0xA5A5A5A5 Guard Strip (16 bytes) ]   | <-- Overwritten!
==============+==========================================+ <-- Stack Limit (256 B)
              |  36 B: PendSV push (EXC_RETURN, R4-R11)  | <-- SPILLS 28 B past end!
Low Address   |  (Neighboring Task Stack / Heap Block)   | <-- CORRUPTED!
              +------------------------------------------+ <-- PSP after switch
```

1. **Task is running:** Suppose `OverflowTask` has a `256`-byte (`64`-word) stack and uses `216` bytes for local buffers and nested calls. `40` bytes remain free—nothing has crashed yet.
2. **Tick / Preemption hits:** FreeRTOS triggers `PendSV_Handler` to switch to another task.
3. **Switch demands 68 bytes:** `40 B free − 68 B required = −28 B`. The register save pushes `PSP` **28 bytes past the stack boundary**, wiping out the `0xA5` canary strip and corrupting neighboring RAM.
4. **Detection during `vTaskSwitchContext()`:** Immediately after saving the context, `PendSV_Handler` calls `vTaskSwitchContext()`, which runs `taskCHECK_FOR_STACK_OVERFLOW()` on the outgoing task and immediately triggers `vApplicationStackOverflowHook()`.

---

## 4. FreeRTOS Hooks Explained

A **hook** is a callback function defined by your application that the FreeRTOS kernel calls automatically when a specific internal event occurs (once enabled in `include/FreeRTOSConfig.h`).

### A. `vApplicationStackOverflowHook(TaskHandle_t xTask, char *pcTaskName)`
- **Enable with:** `#define configCHECK_FOR_STACK_OVERFLOW 2`
- **When it runs:** Inside `vTaskSwitchContext()` during a context switch, checking the outgoing task.
- **Method 1 vs Method 2 (`rtos/FreeRTOS/include/stack_macros.h`):**
  - **Method `1`:** Only checks whether the saved stack pointer (`pxCurrentTCB->pxTopOfStack`) is currently at or past `pxCurrentTCB->pxStack`. **Weakness:** If a deep function call overflowed the stack, corrupted memory, and then *returned* before the context switch, `pxTopOfStack` moved back inside bounds and Method `1` misses it.
  - **Method `2` (Recommended):** When a task is created, FreeRTOS fills its entire stack with `0xA5` (`0xA5A5A5A5`). On every context switch, Method `2` checks **both** the stack pointer **and** the last 16 bytes at the bottom of the stack (`pulStack[0]` through `pulStack[3]` == `0xA5A5A5A5`). Even if the stack pointer returned back up, the wiped-out `0xA5` footprint exposes the overflow.
- **What to do inside the hook:**
  - Disable interrupts (`__disable_irq()`).
  - Light/toggle a fault LED (`PC.12`) and print `pcTaskName` over `UART1` (blocking polling TX—never call FreeRTOS blocking APIs inside a fault hook).
  - Halt cleanly (`for(;;);`) or trigger a controlled watchdog/system reset.

### B. `vApplicationMallocFailedHook(void)`
- **Enable with:** `#define configUSE_MALLOC_FAILED_HOOK 1`
- **When it runs:** Inside `pvPortMalloc()` (`rtos/FreeRTOS/portable/MemMang/heap_4.c`) the instant an allocation fails and is about to return `NULL`.
- **Why it is especially important on ARM Cortex-M0:**
  - Address `0x00000000` on Cortex-M0 is mapped to **valid Flash** (the vector table: initial MSP and Reset handler), NOT unmapped memory.
  - If a caller forgets to check for `NULL` and reads `*(ptr)`, the CPU does **not** raise a HardFault—it silently reads vector table bytes as garbage data.
  - Enabling `vApplicationMallocFailedHook()` catches OOM at the exact allocation that exhausted the `4096`-byte heap.

### C. Other Hooks in `FreeRTOSConfig.h` (for Reference)
| Macro | Callback | When It Runs | Typical Use |
| :--- | :--- | :--- | :--- |
| `configUSE_IDLE_HOOK` | `vApplicationIdleHook(void)` | Continuously in Idle task when no other task is ready | Enter low-power sleep (`__WFI()`) or count idle cycles for CPU load |
| `configUSE_TICK_HOOK` | `vApplicationTickHook(void)` | Inside every `1 ms` (`1000 Hz`) SysTick ISR | Ultra-short non-blocking periodic counters (keep `0` unless needed) |

### Why Use `__attribute__((weak))` Fallback Hooks?
Because `include/FreeRTOSConfig.h` is shared across **all** examples (`make all-examples`), enabling `configCHECK_FOR_STACK_OVERFLOW 2` and `configUSE_MALLOC_FAILED_HOOK 1` creates a link-time dependency for every earlier example (`rtos_blink.c` through `mutex_priority_inheritance.c`).
- Defining `__attribute__((weak))` default handlers in `rtos/freertos_support.c` lets every existing example compile and link safely.
- Defining normal (strong) versions of those functions in `examples/stack_heap_safety.c` automatically overrides the weak defaults.

---

## 5. Measuring Headroom Before Failure (Proactive Diagnostics)

Rather than waiting for an overflow or OOM crash, FreeRTOS lets you measure safety margins at runtime:

| API Function | Config Required | Return Units | What It Tells You |
| :--- | :--- | :--- | :--- |
| `uxTaskGetStackHighWaterMark(xTask)` | `INCLUDE_uxTaskGetStackHighWaterMark 1` | **4-byte words** (`× 4` = bytes) | Minimum unused stack that has *ever* remained since task creation (scans upward from `pxStack` counting intact `0xA5` bytes). Pass `NULL` for current task. |
| `xPortGetFreeHeapSize()` | Built into `heap_4.c` | **Bytes** | Current unallocated bytes remaining in the `4096`-byte heap. |
| `xPortGetMinimumEverFreeHeapSize()` | Built into `heap_4.c` | **Bytes** | Lowest free heap level ever reached since boot (worst-case heap watermark). |

**Rule of Thumb for Production Firmware:**
- Keep each task's stack high-water mark at least **`>= 20–25%` (or `>= 100 bytes`)** above `0` so normal interrupts (`32 B`) + context switches (`68 B`) + worst-case call paths never touch the `0xA5` guard band.
- If `uxTaskGetStackHighWaterMark()` returns `0` or near `0`, you are already on the edge of an overflow.

---

## 6. Step-by-Step Architecture of `examples/stack_heap_safety.c`

### Task 1: Enable Config & Weak Fallbacks
1. Edit `include/FreeRTOSConfig.h`:
   - `#define configUSE_MALLOC_FAILED_HOOK 1`
   - `#define configCHECK_FOR_STACK_OVERFLOW 2`
   - `#define INCLUDE_uxTaskGetStackHighWaterMark 1`
2. Edit `rtos/freertos_support.c`:
   - Add `__attribute__((weak))` implementations of `vApplicationStackOverflowHook` and `vApplicationMallocFailedHook` (halt safely).
3. Run `make all-examples` to verify all Phases 1–5 examples still build with zero errors.

### Task 2: Minimal `examples/stack_heap_safety.c` Boot + UART1
- Reuse `SYS_Clock_Init()`, `GPIO_Init()` (`PC.12`), `UART1_Init()`, `UART1_SendChar()`, and `UART1_SendString()` from `examples/uart_telemetry_pipeline.c`.
- Add a tiny freestanding `UART1_SendUInt(uint32_t val)` helper (no `printf` needed).
- Print `"stack_heap_safety boot\r\n"` and verify over USB-UART (`115200` baud, 8N1).

### Task 3: Normal Mode (`DEMO_MODE == 0`) — Telemetry Watermarks
- Create `MonitorTask` (`128` words = `512 B` stack, priority `1`) waking every `1000 ms`.
- Print:
  - `stack_hwm_bytes = uxTaskGetStackHighWaterMark(NULL) * 4`
  - `heap_free = xPortGetFreeHeapSize()`
  - `heap_min = xPortGetMinimumEverFreeHeapSize()`
- Toggle `PC.12` each second.

### Task 4: Failure Mode 1 (`DEMO_MODE == 1`) — Stack Overflow Demo
- Implement strong `vApplicationStackOverflowHook(TaskHandle_t xTask, char *pcTaskName)` in `examples/stack_heap_safety.c`:
  - Call `taskDISABLE_INTERRUPTS()`, drive `PC.12` LOW (LED ON), print `"STACK OVERFLOW: <pcTaskName>\r\n"`, halt.
- Create `OverflowTask` with `64` words (`256 B`) stack that recurses gradually with `vTaskDelay(100 ms)` to trigger a context switch.
- Verify UART1 immediately prints `"STACK OVERFLOW: OverflowTask"`.

### Task 5: Failure Mode 2 (`DEMO_MODE == 2`) — Heap Exhaustion Demo
- Implement strong `vApplicationMallocFailedHook(void)` in `examples/stack_heap_safety.c`:
  - Call `taskDISABLE_INTERRUPTS()`, drive `PC.12` LOW, print `"MALLOC FAILED!\r\n"`, halt.
- In a loop inside a task, call `pvPortMalloc(512)` every `200 ms`, printing `xPortGetFreeHeapSize()` after each allocation until the `4096`-byte `heap_4` pool is exhausted and `vApplicationMallocFailedHook()` fires.

---

## 7. Common TI Embedded / RTOS Interview Questions (Stack & Heap Safety)

1. **Why is `configCHECK_FOR_STACK_OVERFLOW = 2` preferred over `1`?**  
   Method `1` only checks the current stack pointer during a context switch, so a temporary deep call that already returned before the switch goes undetected. Method `2` checks the `0xA5A5A5A5` fill pattern across the bottom 16 bytes, catching historical overflows too.
2. **Can an interrupt overflow a task's stack on Cortex-M0?**  
   Partially, yes: while the ISR body runs on `MSP`, the **32-byte hardware exception frame** (`R0–R3, R12, LR, PC, xPSR`) is pushed onto the **interrupted task's `PSP` stack** first. If `PendSV` also runs, another **36 bytes** are pushed (`68 B` total).
3. **Why does `xTaskCreate(..., 128, ...)` allocate 512 bytes instead of 128 bytes?**  
   FreeRTOS stack depth is specified in **`StackType_t` units** (`uint32_t` = 4 bytes on ARM Cortex-M), not bytes.
4. **Why should safety-critical / TI firmware avoid `pvPortMalloc()` after startup?**  
   Dynamic allocation risks fragmentation and OOM faults at runtime. Allocating all tasks/queues at boot (or using `configSUPPORT_STATIC_ALLOCATION`) guarantees deterministic RAM usage—which is why measuring `xPortGetMinimumEverFreeHeapSize()` and moving toward static allocation is standard practice.
5. **What can you NOT do inside `vApplicationStackOverflowHook()` or `vApplicationMallocFailedHook()`?**  
   Never call blocking FreeRTOS APIs (`vTaskDelay`, `xQueueSend`, `xSemaphoreTake`) or allocate memory—the scheduler may be mid-context-switch with interrupts masked and memory already corrupted or exhausted. Only use direct register I/O (LED, polling UART TX, or NVIC reset).
