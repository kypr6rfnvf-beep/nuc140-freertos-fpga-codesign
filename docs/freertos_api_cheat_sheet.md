# FreeRTOS Zero-Memorization API & Command Cheat Sheet (NUC140 Cortex-M0)

> **Purpose:** Quick reference for every FreeRTOS command, type, header, and ISR pattern used in `nuc140-freertos-fpga-codesign` — organized by **"What am I trying to do?"** so you never have to guess `v` vs `x` vs `ul` or `BaseType_t`.

---

## 1. The 10-Second Decoder Key (Never Memorize Prefixes Again)

### A. Function Name First Letter = **Return Type**
Every FreeRTOS function tells you its return type in its **very first letter(s)**:

| Prefix | Return Type | What It Means | Examples |
| :--- | :--- | :--- | :--- |
| **`v`** | `void` | Returns nothing (cannot fail) | `vTaskDelay()`, `vTaskDelayUntil()`, `vTaskStartScheduler()`, `vTaskNotifyGiveFromISR()` |
| **`x`** | `BaseType_t` or Handle | Returns `pdPASS`/`pdFAIL` (`pdTRUE`/`pdFALSE`), or a Handle (`NULL` on fail) | `xTaskCreate()`, `xSemaphoreCreateBinary()`, `xSemaphoreTake()`, `xSemaphoreGiveFromISR()`, `xQueueSendFromISR()` |
| **`ul`** | `uint32_t` (`unsigned long`) | Returns an unsigned 32-bit integer | `ulTaskNotifyTake()` |
| **`ux`** | `UBaseType_t` | Returns an unsigned integer count | `uxTaskGetStackHighWaterMark()`, `uxQueueMessagesWaiting()` |
| **`pv`** | `void *` | Returns a generic pointer | `pvPortMalloc()` |
| **`pc`** | `char *` | Returns a string pointer | `pcTaskGetName()` |

**Why `vTaskNotifyGiveFromISR` starts with `v` while `xSemaphoreGiveFromISR` starts with `x`:**
- Incrementing a task's notification counter can **never fail** → returns `void` (`v`).
- Giving to a semaphore or queue **can fail** if it is already full → returns `BaseType_t` (`pdPASS` / `pdFAIL`) (`x`).

---

### B. Variable & Parameter Name Prefixes
| Prefix | Meaning | Example |
| :--- | :--- | :--- |
| `x` | Struct, Handle, or `BaseType_t` / `TickType_t` | `xTaskHandle`, `xHigherPriorityTaskWoken`, `xTicksToWait` |
| `px` | **Pointer** to `x` type | `pxHigherPriorityTaskWoken` (`&xWoken`), `pxPreviousWakeTime` |
| `ul` | `uint32_t` | `ulValue`, `ulNotifiedValue` |
| `ux` | `UBaseType_t` | `uxPriority`, `uxStackDepth` |
| `pv` | `void *` | `pvParameters`, `pvItemToQueue` |
| `pc` | `char *` | `pcName`, `pcTaskName` |

---

### C. Essential Types & Constants
| Name | What It Actually Is | Where You Use It |
| :--- | :--- | :--- |
| `BaseType_t` | Signed status / boolean (`int32_t` on Cortex-M0) | `BaseType_t xWoken = pdFALSE;`, return checks |
| `UBaseType_t` | Unsigned word (`uint32_t`) | Task priorities, stack depth, counts |
| `TickType_t` | Tick counter (`uint32_t` since `configUSE_16_BIT_TICKS == 0`) | `TickType_t lastWake = xTaskGetTickCount();` |
| `TaskHandle_t` | Pointer to a task's TCB | Passed to `xTaskCreate(..., &xHandle)` and `vTaskNotifyGiveFromISR(xHandle, ...)` |
| `SemaphoreHandle_t` | Handle to binary semaphore or mutex | Passed to `xSemaphoreTake()` / `xSemaphoreGive()` |
| `QueueHandle_t` | Handle to a FIFO queue | Passed to `xQueueSend()` / `xQueueReceive()` |
| `pdTRUE` / `pdFALSE` | `1` / `0` | Flags (`xWoken = pdFALSE`, `pdTRUE` to clear notification count) |
| `pdPASS` / `pdFAIL` | `1` / `0` | Checking `if (xTaskCreate(...) == pdPASS)` or `xQueueSend(...)` |
| `portMAX_DELAY` | `0xFFFFFFFF` (wait forever) | Blocking indefinitely in `ulTaskNotifyTake`, `xSemaphoreTake`, `xQueueReceive` |
| `pdMS_TO_TICKS(ms)` | Converts milliseconds → RTOS ticks (`1000 Hz` = `1 ms/tick` here) | `vTaskDelay(pdMS_TO_TICKS(500));` |

---

### D. `#include` Order Rule (Always Do This!)
**`FreeRTOS.h` MUST ALWAYS come BEFORE `task.h`, `queue.h`, `semphr.h`, `timers.h`, or `event_groups.h`.**  
You do **not** need to include `portmacro.h` or `projdefs.h` manually — `FreeRTOS.h` includes them automatically after reading `FreeRTOSConfig.h`.

```c
#include "NUC100Series.h"
#include "system_NUC100Series.h"
#include "FreeRTOS.h"   /* MUST BE FIRST FreeRTOS header */
#include "task.h"       /* Tasks, delays, task notifications, stack HWM */
#include "queue.h"      /* Queues (only if passing data frames) */
#include "semphr.h"     /* Binary semaphores & Mutexes (only if used) */
```

---

## 2. "Which Mechanism Should I Use?" Decision Table

| Goal | Use This | Header | Initial Value | Extra Heap Cost (4 KB Pool) | Priority Inheritance? | Safe in ISR? |
| :--- | :--- | :--- | :--- | :--- | :--- | :--- |
| **Wake 1 task from ISR/task** (no data payload) | **Direct Task Notification** | `task.h` | `0` | **0 B** (built into TCB) | No | Yes (`vTaskNotifyGiveFromISR`) |
| **Signal an event** (wake task, multiple waiters/generic) | **Binary Semaphore** | `semphr.h` | **`0` (empty)** | ~80 B | **No** (can cause priority inversion!) | Yes (`xSemaphoreGiveFromISR`) |
| **Protect shared resource** (UART, SPI, shared struct) | **Mutex** | `semphr.h` | **`1` (unlocked)** | ~80 B | **Yes** (`configUSE_MUTEXES 1`) | **NO!** Tasks only |
| **Pass data items** (ISR/Producer → Consumer) | **Queue** | `queue.h` | Empty (`0` items) | ~80 B + `(len × itemSize)` | No | Yes (`xQueueSendFromISR`) |

---

## 3. Every Command by Category (When & How to Use)

### A. Creating Tasks, Starting Scheduler & Delays (`task.h`)

#### 1. `xTaskCreate()` — Create a task
- **When:** In `main()` before `vTaskStartScheduler()` (or from another running task).
- **Signature:**
  ```c
  BaseType_t xTaskCreate(TaskFunction_t pxTaskCode,
                         const char * const pcName,
                         const configSTACK_DEPTH_TYPE usStackDepth, /* WORDS, not bytes! */
                         void * const pvParameters,
                         UBaseType_t uxPriority,                  /* 0 .. configMAX_PRIORITIES-1 (0..4) */
                         TaskHandle_t * const pxCreatedTask);     /* NULL or &handle */
  ```
- **Critical Gotcha:** `usStackDepth` is in **4-byte words**:
  - `64` = `256 bytes` (`configMINIMAL_STACK_SIZE`)
  - `128` = `512 bytes`
- **Example:**
  ```c
  static TaskHandle_t xMonitorTask = NULL;
  xTaskCreate(MonitorTask, "MonitorTask", 128, NULL, 1, &xMonitorTask);
  ```

#### 2. `vTaskStartScheduler()` — Hand control to FreeRTOS
- **When:** Last line of setup in `main()` (after `SYS_Clock_Init()`, peripherals, and `xTaskCreate()`).
- **Note:** Never returns unless the 4 KB heap didn't have enough space for the Idle Task (~360 B).
  ```c
  vTaskStartScheduler();
  while (1) { } /* Reached only if scheduler failed to start (OOM) */
  ```

#### 3. `vTaskDelay()` vs `vTaskDelayUntil()` — Sleeping inside a task
| Function | How Timing Works | When to Use |
| :--- | :--- | :--- |
| `vTaskDelay(pdMS_TO_TICKS(ms))` | Relative sleep: *"sleep X ms from **now**"* (drifts if task takes variable time) | Simple LED blink, coarse delays (`rtos_blink.c`, `multitask_scheduling.c`) |
| `vTaskDelayUntil(&lastWake, pdMS_TO_TICKS(ms))` | Absolute periodic wake: *"wake every X ms on a locked grid"* (zero drift) | Control loops, fixed-rate sampling (`periodic_preemption.c`, `mutex_priority_inheritance.c`) |

- **Example (`vTaskDelayUntil`):**
  ```c
  TickType_t xLastWake = xTaskGetTickCount();
  for (;;)
  {
      /* Do periodic work here */
      vTaskDelayUntil(&xLastWake, pdMS_TO_TICKS(100));
  }
  ```

#### 4. `xTaskGetTickCount()` — Read current RTOS uptime in ticks
- **When:** Timestamping telemetry frames (`uart_telemetry_pipeline.c`) or busy-wait CPU load tests (`priority_inversion_demo.c`).
  ```c
  uint32_t now_ticks = (uint32_t)xTaskGetTickCount();
  ```

#### 5. `vTaskDelete(NULL)` — Delete self (or another task by handle)
- **When:** A one-shot startup task finishes its job and wants to free its TCB + stack back to `heap_4`.
- *(Requires `INCLUDE_vTaskDelete 1` in `FreeRTOSConfig.h` if ever enabled.)*

---

### B. The Golden ISR Rule (`...FromISR`)

Inside any hardware interrupt (like `TMR0_IRQHandler()`):
1. **NEVER** call normal APIs (`vTaskDelay`, `xSemaphoreTake`, `xSemaphoreGive`, `xQueueSend`).
2. **ALWAYS** use the `...FromISR` version.
3. **ALWAYS** pass `&xHigherPriorityTaskWoken` and end with `portYIELD_FROM_ISR(xHigherPriorityTaskWoken)`.

```c
void TMR0_IRQHandler(void)
{
    if (TIMER0->TISR & (0x01UL << 0))   /* 1. Confirm bit 0 (TIF) */
    {
        BaseType_t xHigherPriorityTaskWoken = pdFALSE;
        TIMER0->TISR = (0x01UL << 0);   /* 2. Write-1-to-clear TIF */

        if (xMonitorTask != NULL)
        {
            vTaskNotifyGiveFromISR(xMonitorTask, &xHigherPriorityTaskWoken);
            portYIELD_FROM_ISR(xHigherPriorityTaskWoken); /* 3. Switch immediately if needed */
        }
    }
}
```
*Why `portYIELD_FROM_ISR`?* If the woken task has higher priority than whatever task was interrupted, `PendSV` is triggered so the woken task runs **immediately** upon ISR exit instead of waiting up to 1 ms for the next SysTick.

---

### C. Direct Task Notification (`task.h` — Fastest, 0 B Extra Heap)

Used in `isr_task_notification.c` and `stack_heap_safety.c`:

- **Give from ISR:** `vTaskNotifyGiveFromISR(xTaskHandle, &xWoken);`
- **Give from Task:** `xTaskNotifyGive(xTaskHandle);` *(returns `BaseType_t`, always `pdPASS`)*
- **Wait in Task:**
  ```c
  /* pdTRUE = reset notification count to 0 on exit (acts like binary semaphore)
   * pdFALSE = decrement count by 1 on exit (acts like counting semaphore) */
  if (ulTaskNotifyTake(pdTRUE, portMAX_DELAY) > 0UL)
  {
      /* Woken up! */
  }
  ```

---

### D. Binary Semaphore (`semphr.h` — Starts at `0`)

Used in `isr_binary_semaphore.c`, `uart_telemetry_pipeline.c`, and `priority_inversion_demo.c` (note: do **not** use for mutual exclusion—use a Mutex instead!):

```c
static SemaphoreHandle_t xTimerSem = NULL;

/* In main(): starts EMPTY (0) */
xTimerSem = xSemaphoreCreateBinary();

/* In ISR: sets to 1 */
BaseType_t xWoken = pdFALSE;
xSemaphoreGiveFromISR(xTimerSem, &xWoken);
portYIELD_FROM_ISR(xWoken);

/* In Task: sleeps until 1, then consumes back to 0 */
if (xSemaphoreTake(xTimerSem, portMAX_DELAY) == pdTRUE)
{
    /* Run deferred work */
}
```

---

### E. Mutex (`semphr.h` — Starts at `1`, Priority Inheritance)

Used in `mutex_priority_inheritance.c` (`configUSE_MUTEXES` is `1` in `include/FreeRTOSConfig.h`):

```c
static SemaphoreHandle_t xLockMutex = NULL;

/* In main(): starts UNLOCKED (1) — do NOT call xSemaphoreGive() after creating! */
xLockMutex = xSemaphoreCreateMutex();

/* In Task A or Task B (NEVER inside an ISR!): */
if (xSemaphoreTake(xLockMutex, portMAX_DELAY) == pdTRUE)
{
    /* Safe access to shared UART / peripheral / global data */
    xSemaphoreGive(xLockMutex); /* Same task MUST give it back */
}
```
*Priority inheritance:* If a Low-priority task holds `xLockMutex` and a High-priority task blocks in `xSemaphoreTake()`, FreeRTOS temporarily boosts Low up to High's priority so Medium-priority tasks cannot preempt Low.

---

### F. Queues (`queue.h` — Passing Data Between Tasks / ISRs)

Used in `uart_telemetry_pipeline.c`:

```c
static QueueHandle_t xTelemetryQueue = NULL;

/* In main(): queue holding 32 structs of TelemetryFrame_t */
xTelemetryQueue = xQueueCreate(32, sizeof(TelemetryFrame_t));

/* Push from Task (wait up to 10 ms if full, or 0 to drop immediately): */
xQueueSend(xTelemetryQueue, &frame, pdMS_TO_TICKS(10));

/* Push from ISR: */
BaseType_t xWoken = pdFALSE;
xQueueSendFromISR(xTelemetryQueue, &frame, &xWoken);
portYIELD_FROM_ISR(xWoken);

/* Receive in Consumer Task (copies bytes into &rxFrame): */
TelemetryFrame_t rxFrame;
if (xQueueReceive(xTelemetryQueue, &rxFrame, portMAX_DELAY) == pdPASS)
{
    /* Process rxFrame */
}
```
*Bonus check:* `uxQueueMessagesWaiting(xTelemetryQueue)` tells you how many items are currently sitting in the queue.

---

### G. Stack, Heap, Critical Sections & Fault Hooks (`stack_heap_safety.c`)

| API / Hook | Header | Purpose & Units |
| :--- | :--- | :--- |
| `uxTaskGetStackHighWaterMark(NULL)` | `task.h` | Minimum unused stack ever remaining for current task (**words** → multiply by **`4`** for bytes!). Requires `INCLUDE_uxTaskGetStackHighWaterMark 1`. |
| `xPortGetFreeHeapSize()` | `portable.h` (via `FreeRTOS.h`) | Current free bytes left in the `4096`-byte `heap_4` pool. |
| `xPortGetMinimumEverFreeHeapSize()` | `portable.h` (via `FreeRTOS.h`) | Lowest free heap bytes ever reached since boot. |
| `pvPortMalloc(bytes)` / `vPortFree(ptr)` | `portable.h` (via `FreeRTOS.h`) | Thread-safe heap allocation/free using `heap_4` (coalesces adjacent free blocks). |
| `taskENTER_CRITICAL()` / `taskEXIT_CRITICAL()` | `task.h` | Disables interrupts around a **very short** shared-variable read/write in a task (never block inside!). |
| `taskDISABLE_INTERRUPTS()` | `task.h` | Masks interrupts globally (used inside fatal fault hooks before halting). |
| `vApplicationStackOverflowHook(xTask, pcTaskName)` | `task.h` | Called automatically during context switch if `0xA5A5A5A5` bottom 16 bytes were stomped (`configCHECK_FOR_STACK_OVERFLOW 2`). |
| `vApplicationMallocFailedHook(void)` | `portable.h` | Called automatically inside `pvPortMalloc()` when `4096`-byte heap runs out (`configUSE_MALLOC_FAILED_HOOK 1`). |

---

## 4. NUC140 Hardware & Makefile Quick Commands

### Build, Flash & Scope Commands (Terminal)
| Command | What It Does |
| :--- | :--- |
| `make EXAMPLE=stack_heap_safety all` | Compiles + links `.elf`, `.bin`, `.hex` (auto-enables `RTOS=1` if `FreeRTOS.h` is included, `SCOPE=1` if `scope.h` is included) |
| `make EXAMPLE=stack_heap_safety flash` | Builds and flashes to NUC140 via OpenOCD (`Nu-Link`) and verifies image |
| `make all-examples` | Compiles every `examples/*.c` in parallel to catch regressions |
| `make scope` | Starts Web Serial Oscilloscope server at `http://127.0.0.1:8000/` (`PA.6` → `UART1` `PB.5` @ `115200`) |
| `python3 host/check_telemetry.py` | Verifies `uart_telemetry_pipeline` `seq_id` continuity over USB-UART (`115200` baud) |
| `make compile_commands` | Regenerates `compile_commands.json` for IDE/clangd autocomplete |

### NUC140 Key Pins & Peripherals in This Repo
- **`PC.12`:** On-board active-low LED (`0` = ON, `1` = OFF) + primary scope marker pin
- **`PC.13`:** Secondary scope probe pin (used for ISR-to-task wakeup latency in Phase 3)
- **`PA.6` (`ADC6`):** Built-in scope analog input (`Scope_Init()`)
- **`PB.4` / `PB.5`:** `UART1_RXD` / `UART1_TXD` (`115200` baud, 8N1, `UART1->BAUD = 24UL` at `48 MHz`)
- **`TIMER0` (`1 MHz` tick with `Prescale = 47`):** `TCMPR = 1000UL` (`1 ms`), `100000UL` (`100 ms`), `500000UL` (`500 ms`)

---

## 5. Top 8 Mistakes to Check When Debugging

1. **Wrong `#include` order:** Always put `#include "FreeRTOS.h"` *before* `task.h` / `queue.h` / `semphr.h`.
2. **Bytes vs. Words in `xTaskCreate()`:** Passing `128` allocates **`512` bytes**, not `128` bytes (`× 4` on Cortex-M0).
3. **Forgetting `SYS_Clock_Init()` before `vTaskStartScheduler()`:** CPU stays on ~22.1 MHz HIRC while FreeRTOS SysTick and UART math assume `48 MHz`.
4. **Checking the wrong `TIMER0->TISR` bit:** Compare-match interrupt flag `TIF` is **bit `0`** (`0x01UL << 0`), NOT bit `1` (`TWF`).
5. **Forgetting `SYS->GPB_MFP |= (0x03UL << 4);` in `UART1_Init()`:** Pins stay GPIO and UART TX stays silent.
6. **Using normal API inside an ISR:** Always use `...FromISR` + `portYIELD_FROM_ISR(xWoken)` in `TMR0_IRQHandler`.
7. **Using a Mutex inside an ISR or forgetting who owns it:** Mutexes are task-only (ownership + priority inheritance); ISRs must use Binary Semaphores or Direct Task Notifications.
8. **Ignoring the Idle Task in heap math:** `vTaskStartScheduler()` secretly allocates `IdleTask` (`64` words = `256 B` + TCB ≈ `~360 B`) out of your shared `4096`-byte heap!
