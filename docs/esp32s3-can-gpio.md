# ESP32-S3: CAN (DroneCAN) and GPIO interrupts

Notes for the `esp32s3-idf6` branch (ESP-IDF 6.1.1, Copter, ESP32-S3 with 4 MB flash and 2 MB quad PSRAM).
Board: `esp32s3can` (a copy of `esp32s3fullr3` with both features on).

**Status (2026-11-27): compiles and links (`BUILD OK`). Nothing here has run on hardware.** No board was
flashed; every statement about run-time behaviour below comes from reading the IDF 6.1.1 driver source, not
from a measurement. The bench test plan at the end is what turns this into a tested feature.

## What was added

| Feature | Summary |
|---|---|
| CAN | `ESP32::CANIface`, an `AP_HAL::CANIface` on the IDF node-based TWAI driver (`esp_twai.h`, `esp_twai_onchip.h`). Classic CAN 2.0, interrupt driven, no blocking calls. DroneCAN builds and is on by default on `esp32s3can` |
| GPIO interrupts | `attach_interrupt` (functor and plain-function forms), detach, `wait_pin`, interrupt-flood protection and its arming check, on the IDF GPIO interrupt service |
| Fix found on the way | `ESP32::BinarySemaphore::wait()` rounded timeouts below 1 ms down to "do not wait". The DroneCAN thread waits that way, so it would have spun instead of sleeping. Timeouts now round up to a tick |

## CAN design

The S3 has one TWAI controller (an SJA1000-style core): one transmit buffer, a 64-byte receive FIFO (four or
five frames), no CAN FD, no hardware timestamps.

Transmit:

- `send()` copies the frame into a 16-slot queue inside the driver (`HAL_ESP32_CAN_TX_QUEUE_SIZE`) and
  returns. It returns 0 when the queue is full, as the ChibiOS driver does when its mailboxes are full.
- The controller is handed one frame at a time: the highest bus priority first, oldest first among equal
  IDs (so multi-frame transfers stay in order). The next frame is chosen and started inside the
  transmit-done interrupt, so a burst drains without any thread running.
- The controller runs in single-shot mode (`fail_retry_cnt = 0`). A frame that loses arbitration comes back
  to the queue and competes again at once, so a higher-priority frame queued meanwhile goes first; the ChibiOS
  driver gets the same effect from its three mailboxes. A frame whose deadline has passed is dropped
  (`tx_timedout`) instead of being retried. The IDF driver has no abort call, so with hardware retransmission
  an expired or unacknowledged frame could not be removed; single-shot is what makes deadlines work.
- After a bus error (no acknowledge, bit error) the retry is not started from the interrupt. It waits for the
  next `select()` or `send()` from a thread. With no other node, or no transceiver, this caps the retry and
  interrupt rate at roughly the thread rate (about 1 kHz) instead of one interrupt per failed attempt
  (7 kHz and more at 1 Mbit/s).
- `AbortOnError` frames are dropped on a bus error; `Loopback` frames are put on the receive queue with the
  loopback flag when their transmission succeeds.
- Like the ChibiOS driver, while no frame has ever been acknowledged and the queue is full, `send()` still
  serves the frame callbacks (MAVLink CAN forwarding) and reports success.

Receive:

- The receive interrupt reads the frame, stamps it with `esp_timer_get_time()` (microseconds, taken at
  interrupt time, not at start of frame) and pushes it on a ring of 128 frames (`HAL_CAN_RX_QUEUE_SIZE`).
- The ring (4 KB) is allocated from PSRAM, falling back to internal RAM. This is safe because the TWAI
  interrupt never runs while the flash cache is disabled.
- `receive()` pops a frame and passes it to the base class for the frame callbacks.

Events and `select()`:

- A received frame and a completed transmission signal the protocol's `BinarySemaphore`
  (`set_event_handle`); `select()` has the ChibiOS semantics, including the blocking wait on that semaphore.
- Each `select()` also does the housekeeping: expired frames are dropped, a stalled queue is restarted and
  bus-off recovery is started.

Bus-off:

- The state-change interrupt sets the bus-off flag (`is_busoff()`, `num_busoff_err`). The next `select()` or
  `send()` calls `twai_node_recover()`; the controller rejoins after 128 runs of 11 recessive bits and the
  interrupt clears the flag. The frame that was in flight goes back to the queue.

Statistics: the standard `bus_stats_t` (logged as CANS) plus bus errors, arbitration losses, the last error
flags, controller state and both error counters in `get_stats()` (`@SYS/can0_stats.txt`).

Bit timing: IDF computes it from the 80 MHz APB clock; the driver asks for an 87.5 % sample point. At
1 Mbit/s that gives 20 quanta with the sample point at 85 %. `init()` fails if a bit rate cannot be met.

Open for later: a second `ESP32_CAN` line gives a second interface on chips with two controllers (a compile
check rejects it on the S3). CAN FD is not implemented and the S3 cannot do it.

## GPIO interrupt design

- Handlers are registered with the IDF GPIO interrupt service, installed on first use. The dispatcher is in
  internal RAM; the handlers it calls (for example `AP_RPM_Pin::irq_handler`) are ordinary code.
- Semantics follow the ChibiOS HAL: falling, rising or both edges; a pin that already has a handler refuses a
  second one; a null handler detaches; the functor form gets pin, pin state and a microsecond timestamp
  (`esp_timer_get_time()`, low 32 bits).
- Up to 8 pins can have a handler at once (`HAL_ESP32_GPIO_IRQ_MAX`).
- Flood protection as in ChibiOS: more than 10 000 interrupts in 100 ms from one pin shuts that pin's
  interrupt off, and the arming check then reports "Pin N disabled (ISR flood)". Unlike ChibiOS there is no
  automatic retry after 10 s; detach and attach again, or reboot.
- `wait_pin()` blocks on a semaphore given by the interrupt. A timeout of 0 waits forever; other timeouts
  round up to a 1 ms tick (ChibiOS clamps to 30 ms instead).
- `pinMode()` keeps an attached interrupt when it reconfigures a pin.

Users that now build and work through this path on `esp32s3can`: RPM pin backend, wheel encoder, PWM range
finder (`AP_RANGEFINDER_PWM_ENABLED`, off elsewhere outside ChibiOS), HC-SR04, fuel flow and fuel level PWM
battery monitors, PWM RSSI, camera feedback pin, buttons (`AP_HAL::PWMSource`).

## Files

| File | Change |
|---|---|
| `libraries/AP_HAL_ESP32/CANIface.h`, `CANIface.cpp` | new driver |
| `libraries/AP_HAL_ESP32/HAL_ESP32_Class.cpp`, `.h`, `HAL_ESP32_Namespace.h` | `hal.can[]` array handed to the HAL (filled by `AP_CANManager`, as on ChibiOS); `HAL_CANIface` typedef |
| `libraries/AP_HAL_ESP32/GPIO.cpp`, `GPIO.h` | interrupts, `wait_pin`, flood protection, arming check |
| `libraries/AP_HAL_ESP32/Semaphores.cpp` | `BinarySemaphore::wait()` rounds its timeout up to a tick |
| `libraries/AP_HAL/board/esp32.h` | `HAL_NUM_CAN_IFACES`, `HAL_WITH_DRONECAN`, `HAL_WITH_UAVCAN` overridable; `HAL_MAX_CAN_PROTOCOL_DRIVERS 0` removed (the generic default follows the interface count) |
| `libraries/AP_CANManager/AP_CANManager.cpp` | includes the ESP32 driver header |
| `libraries/AP_HAL_ESP32/hwdef/scripts/esp32_hwdef.py` | new `ESP32_CAN TXPIN RXPIN` line |
| `Tools/ardupilotwaf/boards.py` | ESP32 boards with CAN get AP_DroneCAN, libcanard and the canard defines |
| `libraries/AP_HAL_ESP32/targets/esp32s3/esp-idf/CMakeLists.txt` | `esp_driver_twai` component |
| `libraries/AP_HAL_ESP32/hwdef/esp32s3can/` | new board: `esp32s3fullr3` plus the `ESP32_CAN` line, the PWM range finder, a 4 096-byte DroneCAN pool default, a 1 536-byte FreeRTOS timer task stack and `CAN_P1_DRIVER 1` |
| `Tools/scripts/esp32_mapdiff.py` | new: per-object internal RAM difference between two boards' map files |

The classic ESP32 target was not built. Its `CMakeLists.txt` was left alone, so a classic board that adds an
`ESP32_CAN` line also needs `esp_driver_twai` added there. Boards without `ESP32_CAN` compile no CAN code.

## Enabling on a board

```
# hwdef.dat: on-chip TWAI controller to a 3.3 V transceiver
#          TXPIN       RXPIN
ESP32_CAN  GPIO_NUM_5  GPIO_NUM_4
```

This one line defines `HAL_NUM_CAN_IFACES 1`, `HAL_ESP32_CAN1_TX_PIN`, `HAL_ESP32_CAN1_RX_PIN` and tells waf to
build DroneCAN. Parameters: `CAN_P1_DRIVER 1` (in `esp32s3can/defaults.parm`), `CAN_P1_BITRATE 1000000`,
`CAN_D1_PROTOCOL 1` (DroneCAN, the default). `esp32s3can` also sets `DRONECAN_NODE_POOL_SIZE 4096`, the
default of `CAN_D1_UC_POOL`, to save internal RAM; raise the parameter if DroneCAN reports pool exhaustion
on a busy bus.

Pins: TX GPIO 5, RX GPIO 4 on `esp32s3can`. Any pair works (the signals go through the GPIO matrix). On the
quad-PSRAM S3 keep off GPIO 0, 3, 45, 46 (strapping), 19 and 20 (USB), 26 to 32 (flash and PSRAM), 43 and 44
(IDF console UART). GPIO 33 to 37 are free on this class of chip.

GPIO interrupts need no hwdef line: any valid GPIO number can be used as a pin parameter (`RPM1_PIN`, ...).
`pinMode(input)` enables the pull-down, as before.

## RAM cost

Static RAM, from `build/<board>/esp-idf_build/ardupilot.map`:

| Section | esp32s3fullr3 | esp32s3can | Difference |
|---|---|---|---|
| `.dram0.data` | 16 454 | 16 518 | +64 |
| `.dram0.bss` | 68 952 | 72 616 | +3 664 |
| code in internal RAM (`.iram0.text`) | 69 695 | 74 131 | +4 436 |
| `.ext_ram.bss` (PSRAM) | 41 184 | 41 184 | 0 |
| start of the internal heap | 0x3FCD40A0 | 0x3FCD6130 | 8 336 bytes less heap |

Where it goes (`Tools/scripts/esp32_mapdiff.py esp32s3fullr3 esp32s3can` prints this per object file):

- `.dram0.bss`: 2 472 in the `copter` object (CAN manager, DroneCAN members of the sensor libraries), 312
  FreeRTOS timer queue, 232 GPIO interrupt slots and the `hal.can[]` array, about 300 DroneCAN statics.
- Code in internal RAM: 3 245 is FreeRTOS code (timers, event groups, parts of tasks and queue). The IDF TWAI
  driver uses event groups and the timer task, and the shared `CONFIG_FREERTOS_IN_IRAM=y` puts all linked
  FreeRTOS code in internal RAM. 568 is the GPIO interrupt dispatcher (IDF service and the HAL handler), 215
  the IDF frame queue, the rest allocator and atomics helpers.
- The CAN driver itself and the IDF TWAI interrupt path run from PSRAM. Putting them in internal RAM
  (`CONFIG_TWAI_ISR_IN_IRAM=y` plus `IRAM_ATTR` on the driver's interrupt functions) was built and measured:
  3 324 bytes more code, 12 128 bytes less heap in total. Left out because RAM is the tighter budget; the board's
  `iram_functions.txt` is the place to add `ESP32::CANIface::handle_rx()` and friends if profiling asks for it.

Every ESP32 board pays for the GPIO part whether it uses interrupts or not: about 570 bytes of code in
internal RAM and 228 bytes of `.bss`.

Run-time allocations from the internal heap (**estimates, not measured**; object sizes are from the ELF debug
info, the rest from reading the code):

| Item | Bytes | Note |
|---|---|---|
| FreeRTOS timer task (stack 1 536, set in this board's sdkconfig, plus task block) | about 1 900 | created at boot once the TWAI driver is linked, even with `CAN_P1_DRIVER 0` |
| DroneCAN memory pool | 4 096 | `CAN_D1_UC_POOL`; this board's default, the usual default is 8 192 |
| DroneCAN thread stack (4 096 + 1 024 HAL margin) and task block | about 5 500 | |
| `AP_DroneCAN` object | 4 464 | |
| `ESP32::CANIface` object (16 transmit slots, statistics) | 704 | |
| IDF TWAI node, its queue, semaphore and event group | about 500 | |
| HAL semaphores, DroneCAN subscriber and publisher objects | 2 000 to 3 000 | rough |
| Receive ring, 128 x 32 | 4 096 | in PSRAM, not internal |

Internal total with DroneCAN running: 8.1 KB static plus about 20 KB heap, **about 28 KB**.
`esp32s3fullr3` had 33.4 KB of internal RAM free in flight (findings doc, section 15), so this board is
expected to have **about 5 KB free, give or take a few KB**. That is too little margin to fly on and may not
be enough to boot cleanly; measuring it is step 1 of the test plan. With the usual 8 192-byte pool it would be
about 1 KB.

Ways to get the margin back, largest first (none done here: the first two need `Util.cpp` or
`Scheduler.cpp`, which another session owns; the third changes this board's performance baseline):

- Move the DroneCAN pool, the DroneCAN thread stack and the `AP_DroneCAN` object to PSRAM (about 14 KB). The
  pool and object are allocated with plain `new` in `AP_DroneCAN.cpp`, internal-only on this build; they need
  an allocation type in `Util::malloc_type()` that prefers PSRAM, and the stack needs
  `Scheduler::thread_create()` to create the task with a PSRAM stack.
- Shrink the IRAM function list of this board (`iram_functions.txt`) by 10 KB or so.
- `CONFIG_FREERTOS_IN_IRAM=n` would return the 3.2 KB of FreeRTOS code and more, but the shared sdkconfig
  sets it because `SPI_MASTER_IN_IRAM` depends on it.

Already in PSRAM: the receive ring. Must stay internal: the driver object (interrupt state) and the IDF node.

## Hardware needed for testing

- The bench ESP32-S3 board.
- A 3.3 V CAN transceiver: SN65HVD230 (or TJA1051T/3, MCP2562FD with VIO at 3.3 V). TX to GPIO 5, RX to
  GPIO 4, 3.3 V and ground. Most SN65HVD230 breakouts carry a 120 ohm terminator.
- A DroneCAN node (GPS/compass module, or an AP_Periph board) and a second 120 ohm terminator at its end.
- Optional but useful: a USB CAN adapter (SLCAN, CANable) with DroneCAN GUI Tool to watch and load the bus.
- For GPIO: a signal generator or a second board's PWM output, 3.3 V logic.

## Bench test plan

CAN:

1. Flash `esp32s3can` with nothing on GPIO 4/5. Check that it boots, MAVLink is normal and the loop rate
   matches `esp32s3fullr3`. Read free internal RAM (`MEMINFO`) and compare with the estimate above. Check
   the task list: the DroneCAN thread must not sit near 100 % (the semaphore fix), and the interrupt load
   stays low although every transmission fails (no transceiver, so the controller cycles through bus-off).
2. Still without a transceiver, leave it for several minutes: no reboot, no watchdog, `@SYS/can0_stats.txt`
   (or the CANS log message) shows `num_busoff_err` rising and `tx_timedout` rising, nothing else stuck.
   This exercises bus-off entry and recovery hundreds of times.
3. Connect the transceiver only (no other node). Expect error-passive, no bus-off, `bus_errors` rising at
   about the thread rate, `tx_timedout` rising, loop rate unaffected.
4. Connect the DroneCAN node with both terminators. Expect: node appears in the DroneCAN node list
   (dynamic node allocation works), `tx_success` and `rx_received` rise, `bus_errors` stays flat. With a GPS
   node set `GPS1_TYPE 9` and check position data.
5. Scope TX: bit time 1 us at 1 Mbit/s; check the frame is acknowledged. Repeat at 500 kbit/s
   (`CAN_P1_BITRATE 500000` on both ends).
6. Load: with the USB adapter, flood the bus (for example 3000 frames/s of a subscribed message). Watch
   `rx_overflow` (should stay 0), the loop rate and core 0 idle time. Then write parameters while flooding,
   so flash writes happen: no frame loss expected on this build (code runs from PSRAM, so interrupts stay on).
7. Priority and order: request a long multi-frame transfer (parameter list, or a firmware update of the
   node through the autopilot) while ESC commands are being sent; the transfer must complete without CRC
   errors and the ESC command rate must hold.
8. Bus-off under traffic: short CANH to CANL for a second while traffic flows, release. Expect
   `num_busoff_err` to rise, traffic to resume within milliseconds, and no reboot (an assert in the IDF
   interrupt handler is the risk to watch for, see below).
9. Unplug and replug the node in flight-like conditions (armed, SIM flying): no reboot, traffic resumes.
10. Timestamps: compare DroneCAN time-synchronised data or log `CAN` frames and check monotonic
    timestamps.

GPIO:

1. Feed a 100 Hz square wave into a free pin, set `RPM1_TYPE 2`, `RPM1_PIN <gpio>`: `RPM1` reads 6000
   (scaling 1). Sweep to 5 kHz and check the reading follows and the loop rate holds.
2. PWM measurement: set `RSSI_TYPE 4`, `RSSI_ANA_PIN <gpio>` (or a PWM range finder) and feed 1000 to 2000 us
   pulses; check the measured width to within a few microseconds and note the jitter.
3. Flood: feed 200 kHz. Expect the pin to shut off within 100 ms, the board to stay responsive, and arming
   to fail with "Pin N disabled (ISR flood)".
4. Detach: change `RPM1_PIN` to another pin at run time; the old pin stops counting, the new one starts.
5. Camera feedback or a button on a second pin at the same time as RPM, to check two handlers together.

## Known gaps and risks

- Not run on hardware (see the top).
- Internal RAM: about 5 KB expected free with DroneCAN running, by estimate (RAM cost section). Treat the
  board as bench-only until that is measured and the margin restored.
- IDF driver behaviour relied on but only read, not seen: single-shot failures are reported through the
  transmit-done callback; `twai_node_transmit()` may be called from that callback; bus-off recovery leaves
  the driver idle. If the first is wrong, transmission stops after the first failed frame (`tx_requests`
  rises, `tx_success` and `tx_timedout` do not); tests 2 and 3 show it. The IDF interrupt handler asserts
  that a frame is registered when a transmit-done interrupt arrives, and assertions are enabled in this
  build: a spurious transmit interrupt around bus-off would reboot the board. Tests 2 and 8 look for this.
- Every ESP32 board now waits properly in `BinarySemaphore::wait()` for timeouts below 1 ms (up to one
  tick instead of not at all). Nothing else in the current ESP32 builds uses that call.
- The TWAI interrupt and the GPIO interrupt are served on the core that first initialises them, which is
  core 0, the main loop's core. Under heavy bus load this costs main-loop time; moving them to core 1 needs
  the init call to run in a thread pinned there.
- The DroneCAN thread runs at the HAL's IO priority (5), below UART and timer threads (`Scheduler.cpp` maps
  `PRIORITY_CAN` there). ESC commands are sent from the main thread, so they are not affected; node
  housekeeping can lag under load.
- Receive timestamps are taken in the interrupt, so they include interrupt latency (tens of microseconds).
- No acceptance filter: every frame on the bus raises an interrupt.
- `Scheduler::disable_interrupts_save()` is a no-op on this HAL, so `AP_HAL::PWMSource` reads its values
  without a lock. The single values are atomic; the average (sum and count) can be off by one sample.
- `GPIO::timer_tick()` is not called by this HAL's scheduler, hence no automatic retry after a flood.
- One interrupt per GPIO edge: fine for RPM and PWM inputs up to a few kHz, not for fast encoders.
- SLCAN (`AP_CAN_SLCAN_ENABLED`) stays ChibiOS-only.
- The build prints "CONFIG_SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY redefined" for every file. It is older than
  this work (`esp32.h` defines it to 0, the board's sdkconfig to 1) and was left for the session that owns
  those boards.

## RAM and core placement (round 2)

Goal: DroneCAN cheap enough to stay on (the owner needs GPS, compass and battery monitor on DroneCAN, Plane).
Board: `esp32s3canloop2` (`esp32s3canloop` plus the changes below). **Compile only: `BUILD OK` for copter and
plane; nothing here has run on the board.** IDF references are to ESP-IDF 6.1.1 under `SDKs/esp-idf/components`.

### What moved

| Item | Before | Now | Scope |
|---|---|---|---|
| TWAI interrupt | core 0 (the core that called `init()`: the main thread) | core 1 | driver default, every ESP32 CAN board |
| CAN protocol threads (`dronecan_0`, and any `PRIORITY_CAN` thread) | no core affinity | pinned to core 1, priority unchanged (5) | every ESP32 board |
| DroneCAN thread stack, 5 120 bytes (4 096 + 1 024 HAL margin) | internal heap | PSRAM | board opt-in `HAL_ESP32_CAN_THREAD_PSRAM_STACK 1` |
| FreeRTOS timer task | no core affinity | core 1 (`CONFIG_FREERTOS_TIMER_TASK_AFFINITY_CPU1=y`) | this board's `sdkconfig.defaults` |
| DroneCAN GPS, compass, battery monitor backends | on through defaults | also set explicitly in `hwdef.dat` | this board |

TWAI interrupt: `twai_onchip_node_config_t` has no core field, only `intr_priority`
(`esp_driver_twai/include/esp_twai_onchip.h`). `twai_new_node_onchip()` calls `esp_intr_alloc()`
(`esp_driver_twai/esp_twai_onchip.c:735`), which binds the interrupt to the calling core. After that the
node is core-independent: a peripheral interrupt is enabled and disabled through the interrupt matrix from
any core (`esp_hw_support/intr_alloc.c:1058-1060`, `1099-1102`) and `esp_intr_free()` forwards to the owning
core by IPC (`intr_alloc.c:940`). So only node creation moves: `CANIface::init()` runs
`twai_new_node_onchip()` in a short-lived helper task pinned to core 1 (4 KB internal stack, freed when it
ends, caller's priority) and waits on a semaphore for it. Node creation does not wait on the bus, so boot
only waits for the helper to be scheduled. `HAL_ESP32_CAN_ISR_CORE` selects the core (default 1, -1 for the
old behaviour); if the helper cannot be created, the node is created on the calling core as before. Driver
semantics are otherwise unchanged; the lock in `CANIface` was already a cross-core spinlock.

Timer task: the IDF driver calls `xEventGroupSetBitsFromISR()` whenever the transmit queue runs empty
(`esp_twai_onchip.c:265`, `317`), which defers to the FreeRTOS timer task. With one frame handed to the
driver at a time, that is once per transmit burst. Nothing in ArduPilot uses FreeRTOS software timers, so
pinning the task to core 1 only moves this work. Its stack (1 536 bytes) stays internal: the IDF allocates it
with `pvPortMalloc()` (`freertos/port_common.c:91`) and has no option for PSRAM.

### Correction to the RAM cost table above

That table counted the `AP_DroneCAN` object (4 464 bytes) and the DroneCAN pool (4 096) as internal. They are
not, on boards with `CONFIG_SPIRAM_USE_MALLOC` (all the CAN boards): `new` is `calloc()`
(`libraries/AP_Common/c++.cpp`), and IDF's default allocator puts blocks above
`CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL` (2 048) in PSRAM first (`heap/heap_caps.c:117-124`). So of the "about
14 KB" listed above for moving to PSRAM, only the thread stack was left. No `Util::malloc_type()` change
was needed.

### Expected internal RAM saved (estimate)

| | Bytes | Evidence |
|---|---|---|
| DroneCAN thread stack moved to PSRAM | +5 120 | `xTaskCreatePinnedToCoreWithCaps()` takes the stack from the given caps; the TCB stays internal in both paths (`freertos/esp_additions/idf_additions.c:46-50`) |
| Code now linked into internal RAM | -504 | `esp32_mapdiff.py esp32s3canloop esp32s3canloop2`: `.iram0.text` +504, of which +451 is FreeRTOS `tasks.c` (`xTaskCreateStaticPinnedToCore`, which `CONFIG_FREERTOS_IN_IRAM=y` places there). `.dram0.data`, `.dram0.bss` and `.ext_ram.bss` unchanged |
| **Net** | **about +4.6 KB** | `esp32s3can` measured 25.3 KB free in flight (bench report), so about 30 KB is expected; the 47 KB of the no-CAN baseline is not reached |

Still internal on the CAN path (estimates from the table above): 8.1 KB static, timer task about 1.9 KB,
`CANIface` object 704 (allocated with `new`, under 2 KB), IDF node, queue and event group about 500, task
blocks, and the DroneCAN subscriber, publisher and semaphore objects (2 to 3 KB, each under 2 KB, so they
stay internal). Moving those would need `AP_DroneCAN` to allocate through a PSRAM-preferring type, which
was not done.

### Is a PSRAM task stack safe here?

Yes for this configuration (`CONFIG_SPIRAM_XIP_FROM_PSRAM=y`), and the mechanism refuses it otherwise.

- IDF allows it for "tasks where the stack is never accessed while the cache is disabled"
  (`freertos/Kconfig:573-594`, `CONFIG_FREERTOS_TASK_CREATE_ALLOW_EXT_MEM`, on by default on the S3 and on in
  this build).
- With code and read-only data in PSRAM, `MMAP_EXECUTABLES_FROM_FLASH` is 0
  (`spi_flash/include/esp_private/flash_mmap.h:17`), and `spi1_start()` keeps the cache **on** for flash
  reads, and for writes and erases unless a flash mmap is still open (`spi_flash/spi_flash_os_func_app.c:237-249`).
  ArduPilot's Storage only calls `esp_partition_write()` and `esp_partition_erase_range()`
  (`libraries/AP_HAL_ESP32/Storage.cpp:151`, `192`) and maps nothing, so the storage thread's flash writes
  do not disable the cache.
- If the cache is disabled anyway, `spi_flash_disable_interrupts_caches_and_other_cpu()`
  (`spi_flash/cache_utils.c:122`) asserts that the *calling* task's stack is internal (line 125), stops
  scheduling on its core and parks the other core in its IPC task; only IRAM interrupts run, on top of
  those two internal stacks. A task with a PSRAM stack is not running then, so its stack is not touched.
- The DroneCAN thread does not write flash itself: parameter saves and node allocations go to the Storage
  RAM buffer, and the storage thread (internal stack, not opted in) writes them. If it ever did a
  cache-disabling flash operation, the assertion above would reboot the board: a loud failure, not a
  silent one.
- `thread_create()` uses the PSRAM stack only when the board sets `HAL_ESP32_CAN_THREAD_PSRAM_STACK`, code
  runs from PSRAM and `CONFIG_FREERTOS_TASK_CREATE_ALLOW_EXT_MEM` is on; otherwise, or if the PSRAM
  allocation fails, it creates the task as before. A thread that returns is deleted with
  `vTaskDeleteWithCaps()`, which frees the PSRAM stack (`idf_additions.c:152`).

Cost to watch: stack accesses go through the data cache to PSRAM, over the same quad SPI bus that serves
instruction-cache misses. The data cache is separate from the 32 KB instruction cache, so the stack does not
evict code, but its misses compete with code fetches for the bus.

### What to measure on the board

1. Internal free RAM in flight (`heap_caps_get_free_size(MALLOC_CAP_INTERNAL)` over JTAG, as for the bench
   report), `esp32s3canloop` against `esp32s3canloop2`: expect about +4.6 KB.
2. Placement: the task list shows `dronecan_0` and `Tmr Svc` on core 1; `esp_intr_dump()` shows the TWAI
   source on CPU 1; the PSRAM stack address of `dronecan_0` (`pxTaskGetStackStart()`) is in 0x3C000000 to
   0x3DFFFFFF.
3. The `esp32_bench.py compare` flight on both boards: loop rate, load, core 0 idle and fetch stall.
   Expected: the 4.8 % of core 0 spent in the CAN driver and the IDF TWAI interrupt moves to core 1, and the
   timer task's wake-ups leave core 0. Fetch stalls may not improve much: the instruction cache is shared,
   so core 1 code still evicts core 0 code.
4. `dronecan_0` stack high-water mark (`uxTaskGetStackHighWaterMark()`), and core 1 load with the
   interrupt added (UART thread latency, `rx_overflow` stays 0).
5. Parameter writes while the bus carries traffic: no assertion, no reboot, no frame loss.
6. Plane with real nodes: `GPS1_TYPE 9`, a DroneCAN compass, `BATT_MONITOR 8`; position, heading and
   battery data arrive.

Not moved in this round: the GPIO interrupt service still starts on core 0 (`GPIO.cpp`, outside this
round's scope); the `CANIface` object and the IDF node stay internal.
