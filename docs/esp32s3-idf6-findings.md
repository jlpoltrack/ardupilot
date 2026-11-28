# ESP32-S3 on ESP-IDF 6.1.1: findings

Working notes for the `esp32s3-idf6` branch of jlpoltrack/ardupilot (personal use; not prepared for upstream).
Written for reviewers: each section states what was measured or read, and what is still open.

## Goal and constraints (owner, 2026-11-27)

- Move the ESP32 HAL to the latest ESP-IDF (v6.1.1; upstream pins v5.3).
- Only USB for MAVLink on SERIAL0; Wi-Fi disabled.
- Run the app from PSRAM (`CONFIG_SPIRAM_XIP_FROM_PSRAM`) and find out whether that costs performance.
- Test hardware: bare ESP32-S3FH4R2 (QFN56, rev v0.2), 4 MB embedded flash, 2 MB embedded quad PSRAM (AP_3v3),
  40 MHz crystal, connected through the built-in USB-Serial/JTAG. No sensors, so Copter runs as SIM-on-hardware.

## Build

- `Tools/scripts/esp32_idf6_build.sh <board> [--flash | --flash-only] [--port P] [waf targets]` sources
  `../../SDKs/esp-idf/export.sh` (or `$IDF_PATH`), runs `./waf configure --board <board>` then the targets
  (default `copter`) under a shared build lock, and optionally flashes with the build's own `flash_args`.
- The ESP-IDF Python env needs ArduPilot's build deps: `empy==3.3.4 pexpect future lxml`.
- First full build about 4 min per board on an Apple Silicon Mac; rebuilds after small edits well under a minute.

Scripts (all in `Tools/scripts/`; `ESP32_PORT` sets the default serial port):

| Script | Use |
|---|---|
| `esp32_idf6_build.sh` | build, flash |
| `esp32_bench.py run / cruise / compare` | MAVLink benchmark (disarmed, parameter rewrites, flight); steady cruise for JTAG work; flash + bench + perfmon over several boards |
| `esp32_jtag.py profile / perfmon` | S3 PC sampling and performance counters over the built-in USB JTAG (starts OpenOCD itself) |
| `esp32_iram_place.py` | build step: moves listed functions to IRAM and listed bss to PSRAM; `from-profile` makes a list |
| `esp32_callers.py callers / doubles` | offline ELF call graph (follows ROM calls); finds double-precision users |
| `esp32_env.py` | shared paths (toolchain, OpenOCD, build dirs) and the OpenOCD client |

Before 2026-11-27 evening these were split across `esp32_flash.sh`, `esp32_pc_profile.py` and `esp32_perfmon.py`
(mentioned in older sections below).

## Boards added

| Board | What differs |
|---|---|
| `esp32s3bare` | SIM-on-hardware Copter, `ESP32_SERIAL USB_SERIAL_JTAG`, no Wi-Fi, no I2C/SPI, real flash storage |
| `esp32s3barepsram` | `include`s esp32s3bare; its `sdkconfig.defaults` adds `CONFIG_SPIRAM_XIP_FROM_PSRAM=y` |

Both carry `sdkconfig.defaults` in their hwdef folder (4 MB flash, quad PSRAM at 80 MHz, `SPIRAM_USE_CAPS_ALLOC` so
ArduPilot's heap stays internal, IDF console on UART0 with no secondary console so logs never mix into MAVLink) and
`defaults.parm` copied from `Tools/scripts/sitl-on-hardware/default.param`.

## Changes made

| Area | Change | Why |
|---|---|---|
| `targets/esp32s3/esp-idf/CMakeLists.txt` | CMake 3.22; add `esp_driver_uart/rmt/gpio/spi/usb_serial_jtag`, `esp_pm`, `esp_ringbuf`; orphan-section option renamed | IDF 6 split `driver`; nothing else pulls these in |
| same | `SDKCONFIG_DEFAULTS` = shared file + optional `hwdef/<board>/sdkconfig.defaults` | per-board flash size, PSRAM, console |
| `Tools/ardupilotwaf/esp32.py` | pass the board's sdkconfig file to CMake; regenerate sdkconfig when it changes | as above |
| `Tools/ardupilotwaf/boards.py` | SIM-on-hardware also when hwdef sets `env SIM_ENABLED 1` (read from `cfg.env`) | board names need not end in "empty" |
| `sdkconfig.defaults` (S3) | drop options IDF 6 removed; add `FREERTOS_IN_IRAM`, `LIBC_NEWLIB`, `I2C_SUPPRESS_DEPRECATE_WARN` | `SPI_MASTER_IN_IRAM` now depends on FreeRTOS in IRAM; waf objects use newlib headers |
| `RmtSigReader` | rewritten for `driver/rmt_rx.h`; ISR callback copies symbols into a FreeRTOS ring buffer and restarts `rmt_receive` | legacy RMT driver removed in IDF 6. **Not bench-tested with a real RC signal** |
| `SoftSigReaderRMT.*` | deleted | unused, legacy RMT API |
| `i2c_sw.c` | drop stale includes; `htons` -> `__builtin_bswap16` | headers moved/removed; lwip no longer needed |
| `RCOutput.cpp` | map `SOC_MCPWM_*` to `MCPWM_LL_GET(...)` when missing | IDF 6 moved MCPWM caps out of `soc_caps.h` |
| `I2CDevice.cpp` | empty bus table when hwdef has no `ESP32_I2CBUS` | bare board has no I2C |
| `UARTDriver.*` | port `USB_SERIAL_JTAG` (= `UART_NUM_MAX`) routes through `usb_serial_jtag_*`; 200 KB/s bandwidth hint | MAVLink on SERIAL0 over USB |
| `Scheduler.*` | new `_hal_initialized`, set before `callbacks->setup()`; IO, storage and UART threads wait on it instead of `_initialized` | see finding 2 |

## Findings

### 1. Image size (esp32s3bare, Copter, -Os)

`.flash.text` 852 KB, `.flash.rodata` 179 KB (about 1.03 MB to copy into PSRAM for XIP), `.iram0.text` 67 KB,
`.dram0.data` 16 KB, `.dram0.bss` 55 KB. App binary about 1.2 MB in a 3 MB factory partition. So XIP from the
2 MB PSRAM fits with about 0.9 MB of PSRAM left (64 KB page rounding; not yet measured on target).

### 2. No MAVLink during first boot (fixed)

With fresh storage, setup queues parameter saves and calls `AP_Param::flush()` many times (parameter conversions).
The ESP32 HAL started its UART, IO and storage threads only after `set_system_initialized()`, so nothing drained the
save queue (each flush waits its 2 s timeout) and the 723 bytes of boot text never left the UART buffer: the board was
silent for minutes. ChibiOS starts those threads on `_hal_initialized` before setup; the ESP32 HAL now does the same.
Seen with gdb over the built-in JTAG (OpenOCD `board/esp32s3-builtin.cfg`).

### 3. Boot assert in ESP32::RCOutput (fixed; an ArduPilot bug, not an IDF 6 regression)

Symptom: `assert failed: xQueueSemaphoreTake queue.c:1718` (scheduler suspended and blocking wait) from
`mcpwm_new_operator -> mcpwm_acquire_group_handle -> _lock_acquire(&s_platform)` in `RCOutput::init`, seen when
esp32s3bare was accidentally built without SIM (the `boards.py` check read the wrong env).

Root cause (subagent analysis, from disassembly and the link map; the crash ELF was gone, so the exact layout is
reconstructed): a hwdef with no `ESP32_RCOUT` lines gives `MAX_CHANNELS == 0` and zero-length `pwm_group_list[]` /
`pwm_chan_list[]`, but `RCOutput::init()` still fills in group 0. Its writes land on the next `.bss` objects,
FreeRTOS's `ulTaskSwitchedInTime` and `uxSchedulerSuspended` (`current_mode = 1` at offset 20 made core 0 look
suspended). Every upstream hwdef defines `ESP32_RCOUT`, so upstream never hit it. Fix: return early from
`RCOutput::init()` when `MAX_CHANNELS == 0`. Also applies to classic ESP32. Not yet run as a non-SIM build.

### 4. Loop rate: flash XIP baseline (esp32s3bare, 2026-11-27)

SIM-on-hardware Copter, `SCHED_LOOP_RATE 400`, `SIM_RATE_HZ 400`, `SCHED_DEBUG 2`, idle on the bench, MAVLink over USB.
PERF reports every 10 s (`long/loops [max:min] F sd Ex`):

| Phase | PERF |
|---|---|
| idle | `4001/4001 [7979:4985] F=162Hz sd=837 Ex=1900`, `4000/4000 [8000:4983] F=162Hz sd=830 Ex=1800` |
| param-save stress (a parameter rewritten every 0.5 s) | `4000/4000 [9000:4966] F=160Hz sd=944`, `4000/4000 [9000:4964] F=162Hz sd=1032` |

- Every loop overruns: the shortest loop is about 5.0 ms against a 2.5 ms budget, so it runs at about 162 Hz.
- `SYS_STATUS.load` reads 100 %. `MEMINFO.freemem` reports 2,064,384 bytes (includes PSRAM via heap_caps).
- Flash writes from parameter saves raise the worst loop from about 8 ms to 9 ms; the rate barely changes.
- `@SYS/tasks.txt` over MAVFTP returned only 8 bytes (`TasksV2`), so there is no per-task breakdown yet.
- Open question: how much of the 5 ms is the SIM physics/sensor model, how much the vehicle, and how much the
  1 ms FreeRTOS tick (`delay_microseconds(250)` in the main loop rounds up to a whole tick).

Repeat run (reflashed, same storage): idle `F=163Hz`, `F=162Hz` (min 4984 us, max 8000 us); stress `F=157Hz`
(max 9001 us). Run-to-run spread is about 1-2 Hz.

### 5. PSRAM XIP is faster, not slower (esp32s3barepsram, 2026-11-27)

Same firmware and parameters, plus `CONFIG_SPIRAM_XIP_FROM_PSRAM=y` (quad PSRAM at 80 MHz):

| | flash XIP | PSRAM XIP |
|---|---|---|
| idle loop rate | 162-163 Hz | 179-180 Hz |
| idle loop time (1/F) | about 6.15 ms | about 5.56 ms |
| idle max / sd | 8000 / about 830 us | 7027-7965 / 652 us |
| stress loop rate, max | 157-162 Hz, 9000 us | 172 Hz, 9973 us |
| free heap (`MEMINFO`) | 2,064,384 | 901,120 |

- About 11 % more loops per second idle and lower jitter. Not a regression.
- Free PSRAM after the copy is about 880 KB, matching the size estimate in finding 1.
- The worst loop during parameter saves is not better (9973 us, one window); IDF says flash writes no longer stall
  the cache with XIP from PSRAM, so this needs a longer stress run.
- Minimum loop time stays about 5.0 ms in both builds; only the average moves.
- Hypothesis (inferred): cache-miss refills are cheaper from PSRAM than from flash on this part (both quad, 80 MHz).

### 6. The loop is external-memory bound (esp32s3barepsram40, 2026-11-27)

Same PSRAM-XIP build with the PSRAM clock halved (`CONFIG_SPIRAM_SPEED_40M`):

| | PSRAM 80 MHz | PSRAM 40 MHz |
|---|---|---|
| idle loop rate | 179-180 Hz (about 5.56 ms) | 95 Hz (about 10.5 ms; one window, includes boot) |
| stress loop rate | 172 Hz | 89 Hz (about 11.2 ms) |
| minimum loop | about 4955 us | 5981-7978 us |

Model: loop time = CPU time + memory-stall time, where the stall time scales with 1/clock (the whole SPI
transaction is clocked). 5.56 = C + M and about 10.5-11.2 = C + 2M give M of about 5.0-5.6 ms and C of about 0-0.6 ms:
roughly 90 % of each loop waits on instruction/data cache refills from PSRAM. The 5 ms minimum loop is therefore
mostly cache misses, not the 1 ms FreeRTOS tick. Caveats: two points, one idle window at 40 MHz, linear model.

### 7. Estimate: octal (OPI) PSRAM instead of quad

Inferred, not measured. Octal PSRAM on the S3 runs 8 lines, double data rate: 16 bits per clock against 4 for quad.
A 32-byte cache line takes 16 data clocks instead of 64, but command, address and latency clocks shrink less, so a
refill is about 2-3x faster, not 4x. With C about 0.6 ms and M about 5 ms from finding 6:

| per-refill speed-up | loop time | loop rate |
|---|---|---|
| 2x | about 3.1 ms | about 320 Hz |
| 2.5x | about 2.6 ms | about 380 Hz |
| 3x | about 2.3 ms | about 430 Hz |

So an octal-PSRAM module (e.g. ESP32-S3 N8R8 / N16R8 with PSRAM XIP) should run this load about 1.8-2.4x faster than
the quad module, close to the 400 Hz target. Confirm on hardware before relying on it; cache size and line-size
changes (64 KB data cache, 64-byte lines) and IRAM placement of hot code attack the same stall time.

Superseded (2026-11-27): IRAM placement and libm got the quad module to 400 Hz with fetch stall down to 11-13.5 % of
busy cycles (section 15), so octal would now save at most a few percent of core 0. Octal is out of scope (section 15).

### 8. Memory budget (esp32s3barepsram40 after boot and a benchmark run, read over JTAG)

- `MEMINFO.freemem` is `heap_caps_get_largest_free_block(MALLOC_CAP_DEFAULT)` (`Util.cpp:48`), which here is the
  PSRAM block, so the benchmark's "free memory" figures are PSRAM, not internal RAM.
- Static internal RAM (esp_idf_size, flash-XIP build): DIRAM 187 KB of 342 KB (`.bss` 103 KB, IRAM `.text` 67 KB,
  `.data` 16 KB, vectors 1 KB).
- Runtime internal heap free (walk of `registered_heaps`): 129.6 KB in the main DRAM region (210.8 KB),
  32.0 KB in the 0x3fcf0000 region, 7.8 KB RTC fast RAM: about 160 KB usable plus RTC.
- Task stacks come from that heap, so the figure above is after all of them. Stack use since boot
  (0xa5 fill pattern), bytes used / allocated:

| Task | Core / prio | Used / size |
|---|---|---|
| APM_MAIN | 0 / 24 | 2644 / 5120 |
| APM_TIMER | 0 / 23 | 1204 / 3060 |
| APM_UART | 0 / 23 | 852 / 2300 |
| APM_RCIN | 1 / 5 | 580 / 3060 |
| APM_RCOUT | 1 / 10 | 580 / 1532 |
| SchedulerIO:APM | 1 / 5 | 1492 / 3572 |
| APM_STORAGE | 1 / 4 | 1412 / 2044 |
| log_io | any | 980 / 2596 |
| FTP | any | 2148 / 3572 |
| IDLE0 / IDLE1, ipc0 / ipc1 | | about 600-720 / about 1530 each |

  All stacks together are about 33 KB. Peaks are from a disarmed SIM-on-hardware run only (no arming, mode changes,
  real sensors or scripting), so treat them as lower bounds. ISR stack: `CONFIG_FREERTOS_ISR_STACKSIZE=2100` (static).

### 9. Where core 0 spends its time (PC sampling, esp32s3barepsram at 80 MHz, 2026-11-27)

`Tools/scripts/esp32_pc_profile.py` halts both cores through OpenOCD's Tcl port about 11 times a second, reads each
core's PC and current task, and maps PCs to functions with nm. 3000 samples over 270 s, disarmed SIM-on-hardware.
A sample on a stalled fetch lands on the stalled instruction, so XIP samples measure stall time per function.
Per-function data: `docs/esp32s3-idf6-profile-psram.csv`.

- Core 0: APM_MAIN 85.2 %, APM_TIMER 7.3 %, idle 5.1 %, APM_UART 2.3 %. By region: XIP 86.8 %, IRAM 9.4 %, ROM 3.9 %.
- Core 1: idle 86.6 %, SchedulerIO 8.7 %, APM_STORAGE 2.1 %, log_io 1.5 %, APM_RCIN 1.1 %. Nearly a whole core is free.
- Moving the densest XIP code to IRAM (by samples per byte) would cover this share of core-0 samples:

| IRAM added | 16 KB | 32 KB | 64 KB | 96 KB | 128 KB |
|---|---|---|---|---|---|
| core-0 samples covered | 31.8 % | 39.6 % | 70.4 % | 83.3 % | 86.8 % (all XIP) |

- By class: `NavEKF3_core` 33.7 % in 45.3 KB of sampled functions; SITL model 3.9 % (12.4 KB); AP_AHRS 2.9 %;
  Vector3/Quaternion/Matrix3 about 5 % in about 5 KB; AC_AttitudeControl 1.8 %; libm (`powf`, `asinf`, `atanf`,
  `cosf`, `atan2f`) about 4.5 % in about 3 KB.
- Single functions: `NavEKF3_core::CovariancePrediction` 18.0 % (21.9 KB, one straight-line function larger than the
  instruction cache can keep warm alongside the rest), `fuseEulerYaw` 1.7 %, `__ieee754_powf` 1.5 %,
  `AP_InertialSensor_SITL::timer_update` 1.2 %, `EKFGSF_yaw::update` 1.1 %, `calcOutputStates` 1.0 %,
  `AP_Scheduler::run` 1.0 %.
- These EKF3 cores are the two background instances (the bench uses `AHRS_EKF_TYPE 10`), but in real flight EKF3 is
  the primary estimator, so its cost is representative. `EK3_ENABLE 0` would inflate bench numbers for SIM only.
- Heap walking for `MEMINFO` (`tlsf_walk_pool`, `multi_heap_get_info_tlsf`) is about 0.8 %: small.
- Caveats: halting perturbs timing; nm sizes are 0 for a few assembly symbols (shown as raw addresses); one
  operating point (disarmed, idle).

### 10. Measured optimizations (2026-11-27)

Same SIM-on-hardware Copter, `SCHED_LOOP_RATE 400`, idle on the bench; PERF windows after the boot window.

| Build | Change | Idle rate | Overruns / 4000 | Min / max loop | sd | Stress rate |
|---|---|---|---|---|---|---|
| esp32s3barepsram (before) | PSRAM XIP, 80 MHz | 179-180 Hz | all | 4955 / 7027-7965 us | 652 us | 172 Hz |
| esp32s3barepsram120 | PSRAM 120 MHz, flash 40 MHz | 222-223 Hz | all | 3968 / 6000 us | about 585 us | 216-219 Hz |
| esp32s3barepsram | APM_UART on core 1 | 176-177 Hz | all | 4982 / 7968 us | about 735 us | 166-173 Hz |
| esp32s3barefast | APM_UART on core 1 + 96 KB profile list in IRAM | 332-334 Hz | 870-922 | 2556 / 4000 us | 88-110 us | 323-330 Hz |
| esp32s3barefast | + sub-tick main-thread sleep (one-shot `esp_timer`, ISR dispatch) | 386-391 Hz | 253-278 | 2267 / 3753-4190 us | 213-225 us | 380-387 Hz |

- 120 MHz PSRAM: about +23 %. Not a real solution (flash must drop to 40 MHz; IDF warns of temperature drift), but it
  confirms the bandwidth model.
- UART thread to core 1: no measurable change (within a few Hz; it was 2.3 % of core-0 samples).
- IRAM placement: 259 functions, 88 KB (`libArduCopter_libs.a` 240 / 85.8 KB, `libarducopter.a` 19 / 2.5 KB) via
  `Tools/scripts/esp32_iram_place.py` and `hwdef/esp32s3barefast/iram_functions.txt`. Loop rate x1.85, jitter /7.
  IRAM `.text` 67 KB to 161 KB; DIRAM 82 % used at link time (60 KB left). 49 + 270 list entries were not in these
  archives (libm, IDF and HAL functions); they need a different mechanism.
- Literal pools: C++ COMDAT groups name the literal section after the group (`C5`) while the code uses `C2`, which
  broke the link with "l32r: literal placed after use"; the tool now moves every literal and function in a chosen
  function's COMDAT group.
- The 1 ms tick was the next limit: about 2.0 ms of work plus `delay_microseconds(250)` rounded up to one tick gave
  3.0 ms, i.e. 333 Hz.
- Sub-tick sleep: main-thread sleeps of 100 us or more block on a binary semaphore given by a one-shot `esp_timer`
  in ISR dispatch mode (`CONFIG_ESP_TIMER_SUPPORTS_ISR_DISPATCH_METHOD=y`); shorter ones still busy-wait. This also
  shortens `AP_InertialSensor::wait_for_sample()` sleeps. Result 386-391 Hz, about 7 % of loops over budget.
  Jitter rose from about 100 to 220 us because loops now run close to the 2.5 ms budget. Not yet checked for
  timer-ISR cost or behaviour with real sensors.

### 11. Flight load (tier 1 of the tougher simulation, 2026-11-27)

- Bug (upstream too): ESP32 SIM-on-hardware used `Empty::RCOutput`, so `SIMState::pwm_output` was never written
  and the simulated motors saw zero; armed copters could not take off. `HAL_ESP32_Class.cpp` now uses a small
  `SimRCOutput` that stores outputs in `hal.simstate->pwm_output`, as `AP_HAL_ChibiOS` does.
- Bench without RC: `FS_THR_ENABLE 0` (set over MAVLink; `ARMING_CHECK` no longer exists, and the forced arm
  needs no arming-check change); wait for heartbeat status STANDBY before arming; bare boards default to `FRAME_CLASS 1`,
  `FRAME_TYPE 1`. `esp32_bench.py --fly N` arms in GUIDED, takes off to 20 m and flies a 50 m square (new corner
  every 8 s).
- esp32s3barefast (IRAM list + sub-tick sleep), same firmware:

| Phase | Rate | Overruns / 4000 | Min / max loop | sd |
|---|---|---|---|---|
| disarmed, before the SimRCOutput fix | 386-391 Hz | 253-278 | 2267 / 4190 us | about 220 us |
| disarmed, motors live in the sim | 318-323 Hz | 2355-2470 | 2775 / 4704 us | about 260 us |
| param-save stress | 310-318 Hz | 2283-2456 | 2773 / 5265 us | 312-372 us |
| flying the square | 248-268 Hz | all | 3055-3121 / 5945-7306 us | 601-971 us |

  Flight adds about 1 ms per loop over disarmed; the next profile is taken in flight.

- In-flight profile (2000 samples, cruising at 10 m/s): core 0 53 % XIP, 38 % IRAM, 9 % ROM; core 1 83 % idle.
  Hottest XIP code: libm (powf, atanf, sinf/cosf, atan2f, asinf/acosf: about 8.5 % in about 4 KB), then position
  control, Guided, EKF3 flight logic, EKFGSF_yaw.
- Second placement round (esp32s3barefast): +40 KB of flight-profile functions; libm's hot functions placed too
  (a placed copy of the toolchain libm.a is linked ahead of -lm); 40 KB of zero-initialised data moved to PSRAM
  (`bss:` entries: SIM motor tables for unused frames, storageDriver, SIM SMBus battery;
  CONFIG_SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY). IRAM code is now 134 KB.
- Link gotcha: IDF places every `.iram1.*` input in link order, so our archives went ahead of IDF's own IRAM code
  and `_DebugExceptionVector`'s `j xt_debugexception` (+-128 KB reach) failed ("dangerous relocation: j: cannot
  encode"). Fix: the S3 target renames our code to `.ap_iram.*` and `ap_iram.ld` places it in its own output
  section with `INSERT AFTER .iram0.text`, keeping IDF's handlers next to the vectors.
- Result, same bench sequence:

| Phase | Before | After |
|---|---|---|
| disarmed | 318-323 Hz, load 100 % | 400 Hz, 0 overruns, load 31 % |
| param-save stress | 310-318 Hz | 400 Hz, 22-31 overruns / 4000, load 31 % |
| flying the square | 248-268 Hz, every loop over | 400 Hz, 0 overruns, load 42 % |

| Task average (end of flight run) | Before | After |
|---|---|---|
| Copter::read_AHRS (EKF3) | 916 us | 429 us |
| Copter::update_flight_mode | 706 us | 232 us |
| Copter::motors_output_main | 192 us | 64 us |

- Maths and doubles (Tools/scripts/esp32_callers.py, follows ROM calls made via l32r + callx):
  - The toolchain libm is classic fdlibm (`__ieee754_powf`, `__kernel_sinf`), not the table-based optimized
    routines. All powf callers are simulator code (SITL frame forces, simulated air density, AP_Baro_SITL), so
    that cost disappears on a real board. The main flight-code trig user is EKFGSF_yaw::predict.
  - 295 functions call soft double-precision helpers (ROM `__adddf3`, `__muldf3`...). Most are deliberate:
    `HAL_WITH_POSTYPE_DOUBLE` defaults on when the program-size limit is over 1 MB, so position control, Guided,
    waypoint nav and EKF GPS handling use double positions. Some are printf promotions in cold code. Turning
    postype to float on ESP32 is a candidate experiment (precision cost far from origin, as on 1 MB boards).
  - Every float division (748 sites) calls ROM `__divsf3` (no inline `div0.s` in the firmware). The ROM routine
    (esp-rom-elfs esp32s3_rev0_rom.elf, 0x40056124) is the FPU sequence div0.s / nexp01.s / maddn.s x9 / divn.s,
    reached through a `__call___divsf3` l32r+jx trampoline: about 35-40 cycles per divide, not soft-float.
- Profiling in flight is unreliable: after MAVLink sessions plus OpenOCD halts, the board has wedged
  (main thread blocked in the sub-tick sleep's semaphore take, IDLE0 100 %). Under investigation (section 12).

`@SYS/tasks.txt` (120 MHz build, `docs/esp32s3-idf6-tasks-psram120.txt`): `Copter::read_AHRS` (EKF3 updates)
61.7 % of scheduler time at 1702 us average, `update_flight_mode` 11.1 % (307 us), `motors_output_main` 5.0 %
(138 us), `run_rate_controller_main` 3.5 % (97 us).

### 12. Wedges (esp32s3barefast, 2026-11-27; subagent investigation)

Outcome: every wedge seen was caused by attaching OpenOCD to a board that had booted without it. No wedge or
reboot was produced without a debugger. Fixed for this bench board by building without memory protection.

> **Rule for future boards: memory protection versus JTAG.** Any S3 board whose IRAM code reaches 0x4038C000
> (OpenOCD's work area, 0x3FC9C000 in the data alias), which happens once hot code is placed in IRAM, panics
> the first time OpenOCD halts it if it booted with memory protection on. With OpenOCD attached the panic does
> not reboot but stops the systimer, so the board looks hung. Before profiling, perfmon or gdb on such a board:
> - bench/debug boards: set `CONFIG_ESP_SYSTEM_MEMPROT=n` in the board's `sdkconfig.defaults` (done for
>   esp32s3barefast, esp32s3barefastsp, esp32s3fastmath, esp32s3fastfly, esp32s3fastr1), or boot the board through
>   OpenOCD (`reset run`), which leaves protection off;
> - flight builds: keep protection on and do not attach a debugger to a board that booted without one.
> Check the IRAM end with `nm ardupilot.elf | grep _iram_text_end`. Symptom to recognise: main thread stuck in
> the sub-tick sleep's `xSemaphoreTake`, IDLE0 at 100 %, MAVLink silent until a hard reset.

Mechanism (each step measured unless marked inferred):

1. IDF's memory protection (`CONFIG_ESP_SYSTEM_MEMPROT`, on by default, locked) makes IRAM text read/execute
   only. It is skipped when a debugger is attached at boot (`esp_mprot_set_prot`, `esp_memprot.c:893`).
2. On every halt OpenOCD saves the S3's 128-bit vector registers through a scratch store at its work area,
   0x3FC9C000 (`target/esp32s3.cfg`, `_WA_ADDR`; `esp32s3_tie_reg_access` then `xtensa_write_memory` in a `-d3` log).
   That address is the data-bus alias of IRAM 0x4038C000.
3. With the hot-function placement, IRAM text runs from 0x40378000 to 0x403AC000, so the scratch address is now
   inside protected text. Boards with the stock 67 KB of IRAM end below it (about 0x40389000), which is why
   esp32s3barepsram profiled without trouble (inferred: not re-run).
4. The blocked store latches a violation on both cores: `SENSITIVE_CORE_x_DRAM0_PMS_MONITOR_2` = 0x03C9C005
   (write, address 0x3FC9C000), read right after the first halt while the panic counters were still 0.
5. On resume the shared level-4 interrupt fires and both cores enter the panic handler (pseudo cause 7, printed
   as "Cache error" on the S3). Core 0 stalls core 1 through RTC_CNTL (`RTC_CNTL_SW_CPU_STALL` = 0x02100000).
6. Because OpenOCD is attached (`CONFIG_ESP_DEBUG_OCDAWARE`), the handler disables all watchdogs, sets a
   breakpoint and returns instead of rebooting. Both systimer counters are configured to stop while a core is
   stalled (`SYSTIMER_CONF` = 0xFFC00000), so the FreeRTOS tick and `esp_timer` stop: the main thread stays in
   the sub-tick sleep's semaphore take (its 2-tick timeout never expires), every other thread stays in
   `vTaskDelay`, core 0 idles and core 1's PC is frozen in `panic_handler`'s busy-wait (the "SchedulerIO 100 %").

Evidence:

| Boot | Split-line lock (0x600C10C0 bit 0) | First halt/resume |
|---|---|---|
| esptool reset, OpenOCD attached later (old firmware) | 1 | panic and stalled core, 3 of 3 runs |
| OpenOCD `reset run` (old firmware) | 0 | 10 cycles clean; about 80 more after an OpenOCD-initiated reset (lock bit not read then) |
| esptool reset, OpenOCD attached later (new firmware, `MEMPROT=n`) | 0 | 12 one-second halts clean |

Things that looked like causes and are not:

- Streams left running at a closed USB port: with no debugger, 2 Hz for 45 s and 10 Hz for 3 min while hovering,
  then 12 open/close cycles, all kept heartbeat, armed state, 20 m altitude and a continuous `time_boot_ms`.
  With the fix the old failing sequence (fly, streams left on, attach, 500 profiler samples) also runs.
- The sub-tick sleep: it only hung because the tick had stopped. A debug halt does not stop the systimer
  (it advanced 1.013 s over a 1.0 s halt); only an RTC_CNTL core stall does, and on the S3 only the panic,
  brownout and restart paths do that (from reading IDF; `esp_cache_utils.c` stalls only on other chips).
- Halt length: 37 one-second halts and one 40 s halt were survived; ticks catch up afterwards.

Side findings:

- Attaching gdb used to reset the board ("Memory protection is enabled. Reset target to disable it..." in the
  OpenOCD log, `esp_common.cfg`), so earlier backtraces of a wedged board were read from RAM after a reset.
  That reset is also why a later profile run sometimes worked: the board had then booted under the debugger.
  Without memory protection gdb attaches without a reset (tick count and uptime continuous).
- "takeoff failed" right after a reset is a race with boot, not a wedge: the heartbeat still reports BOOT, the
  arm is refused ("Arm: System not initialised", ACK 4) and so is the takeoff. Waiting for STANDBY
  (about 12 s after the first heartbeat here) made the same commands work.
- "expected 100000, got 5228" for `@SYS/tasks.txt` is harmless: ArduPilot reports a placeholder size for those
  files (`AP_Filesystem_Sys.cpp:312`) and the 5228-byte file is complete.
- `ARMING_CHECK` no longer exists in this tree (it is `ARMING_SKIPCHK` in `AP_Arming.cpp`; a read returns
  nothing), so the bench note in section 11 that sets it is stale. The forced arm does not need it.

Changes:

- `hwdef/esp32s3barefast/sdkconfig.defaults`: `CONFIG_ESP_SYSTEM_MEMPROT=n`. Scope: this bench board only; the
  shared defaults keep protection on. Reason: the scratch address conflict above. OpenOCD restores its scratch
  area: the 32 bytes at 0x4038C000 matched the ELF after 12 halts and a gdb attach.
- `Tools/scripts/esp32_pc_profile.py`: stops with a message when a core is stalled (checked on the first three
  samples and every 100th; tested by forcing a panic), and always resumes the target on exit or SIGTERM.

Open:

- Any panic while OpenOCD is attached still leaves the board dead until reset, by IDF design. Turning
  `CONFIG_ESP_DEBUG_OCDAWARE` off would make it reboot as in the field; not changed.
- Nothing independent of the systimer watches the system: the task watchdog runs on `esp_timer` and
  `CONFIG_ESP_INT_WDT` is off in the shared defaults. Not a cause here; a flight-safety choice for the owner.
- Any other board whose IRAM text reaches 0x4038C000 needs the same option or must boot under OpenOCD.
- PC samples are taken while the firmware catches up on time that passed during each halt, which may bias them.

### 13. Change-by-change results, ESP32 and ESP32-S3 (2026-11-27)

SIM-on-hardware Copter, `SCHED_LOOP_RATE 400`, after the SimRCOutput fix (motors live in the simulation).
"Flight" is the 50 m square in GUIDED at 20 m. S3 = S3FH4R2 (quad PSRAM 80 MHz, code from PSRAM); ESP32 =
ESP32-D0WD (no PSRAM, code from flash). ESP32 numbers: docs/esp32-plain-bench.md. Changes are cumulative.

| Change | ESP32 disarmed | ESP32 flight | S3 disarmed | S3 flight |
|---|---|---|---|---|
| Code from flash (baseline) | 151-152 Hz | 131-132 Hz | 162 Hz [a] | not measured |
| Code from PSRAM instead of flash (S3 only) | n/a | n/a | 180 Hz [a] | not measured |
| + hot code in IRAM, round 1 (from a disarmed profile) | 306-315 Hz | 235-241 Hz | 333 Hz [a] | not measured |
| + sub-tick sleep | 341-352 Hz | 258-271 Hz | 380-386 Hz | 264-272 Hz, load 100 % |
| + libm hot functions in IRAM (S3) | not tried | not tried | 394-399 Hz | 330-337 Hz, load 100 % |
| + flight-profile functions in IRAM, no libm (S3) | not tried | not tried | 400 Hz, load 36 % | 384-390 Hz, load 52 % |
| + both (S3: 134 KB IRAM code; 40 KB bss moved to PSRAM to make room) | not tried | not tried | 400 Hz, load 31 % | 400 Hz, 0 overruns, load 42 % |
| + single-precision positions (`HAL_WITH_POSTYPE_DOUBLE 0`) | not tried | not tried | 400 Hz, load 31 % | 395-400 Hz, load 40 % |

[a] measured before the SimRCOutput fix (motors not driven in the simulation), so not directly comparable.
The round-1 S3 build re-measured after the fix idles at 380-386 Hz, against 318-323 Hz measured right after the
fix earlier in the day; the difference is not explained (this build also moves 40 KB of bss to PSRAM and has
memory protection off, neither expected to speed it up).

S3 core 0 in flight, Xtensa performance counters (Tools/scripts/esp32_jtag.py perfmon, 2 x 20 s):

| S3 build | Core-0 idle | Instructions per busy cycle | Fetch stall, % of busy | Data stall, % of busy |
|---|---|---|---|---|
| Round 1 + sub-tick sleep | 2.1 % | 0.24 | 62 % | 9 % |
| + libm only | 0.6 % | 0.27 | 58 % | 9 % |
| + flight functions only | 21.6 % | 0.43 | 31 % | 6 % |
| + both | 33.4 % | 0.54 | 18 % | 4 % |
| + single-precision positions | 34.6 % | 0.52 | 19 % | 4 % |

Reading: the win is fewer instruction-fetch stalls on code running from PSRAM. Each change alone helps less than
the two together (cache working-set effect: once the remaining XIP code mostly fits the cache, misses fall
steeply). Single-precision positions are worth about 1 point of core-0 time on the S3.
Suggested loop rate with headroom: ESP32 200 Hz (flown: held 200 Hz, load 58-60 %); S3 FH4R2 with the full
placement 400 Hz (load 42 % in flight). The ESP32 has not had the flight-profile round; it has 14 KB of IRAM
code space left (its IRAM and DRAM are separate, so moving data out does not free code space).

### 14. Realistic flight load, flight loops only (2026-11-27 evening)

Bench changes (all bench boards from here on): one simulated IMU (`SIM_IMU_COUNT 1`, one EKF3 core); logging on,
over MAVLink (`HAL_LOGGING_BACKENDS_DEFAULT 2`; `esp32_bench.py` acts as the log client and acknowledges every
block, about 16 KB/s on the S3; the ESP32 is limited by its 115200-baud UART); RC protocols compiled in; S3 also has
all motor frames. Kept: `AHRS_EKF_TYPE 10` (simulator attitude for control) because with no compass EKF3 has no
position on the ground and GUIDED cannot arm; EKF3 still runs in full and fuses GPS in flight. Lua stays off.
Flight = 150 s around the 50 m square; `SCHED_LOOP_RATE 400`. Changes are cumulative per chip.

| Change | ESP32 flight | S3 flight | S3 core 0 in flight (idle / IPC / fetch stall) |
|---|---|---|---|
| Previous best, old (lighter) bench | 265-269 Hz (esp32bare) | 400 Hz, load 42 % | 33 % / 0.54 / 18 % |
| + libm in IRAM (ESP32), old bench | 294-304 Hz | (already in) | |
| Realistic bench, same builds | 282-289 Hz, load 100 % (esp32baremath) | 394-396 Hz, load 49 % | 31 % / 0.45 / 29 % |
| + single-precision positions | 292-296 Hz (+3 %, not kept) | (+1 point earlier, not kept) | |
| + 64-byte I-cache lines (S3) | n/a | 394-397 Hz, load 49 % (no change, not kept) | 31 % / 0.45 / 29 % |
| + ESP32 swap round: 108 KB list ranked by the S3 flight profile, topped up from the old list; heap code to flash; libgcc plain .text placed | 326-330 Hz | n/a | |
| + `Util::available_memory()` O(1) (HAL fix, both chips) | 335-339 Hz, load 100 % (esp32barefly) | 397-399 Hz, load 44 % | 34 % / 0.47 / 27 % |
| + S3 round 3: 101 more functions (11.8 KB) from the realistic profile (logging, GCS receive, PID filters) | n/a | 399-400 Hz, load 33 % (esp32s3fastr3) | 47 % / 0.57 / 11 % |

Findings behind the rows:
- `ESP32::Util::available_memory()` returned `heap_caps_get_largest_free_block()`, which walks the TLSF heap, and
  `AP_DAL::start_frame()` reads it every EKF frame: 3.6 % of S3 core 0 in flight. Now `heap_caps_get_free_size()`
  (a sum of per-heap counters), which is also what ChibiOS reports (total free, not the largest block).
- `sqrtf` lands in libgcc's `__ieee754_sqrtf` (ieee754-sf.S): plain `.text`, symbol without size, so the profiler
  could not name it and name-based placement missed it. `esp32_iram_place.py --whole-text` moves a placed
  libgcc's plain `.text` (only about 215 bytes of it is linked).
- Float division is ROM `__divsf3` (FPU sequence, section 11) and is about 5-7 % of S3 core 0 in flight; the
  profiler shows its body as unnamed ROM addresses 0x40056124-0x40056178 (the ELF names only the trampoline).
  The toolchain cannot inline it (no option; `-ffast-math` still calls `__divsf3`, and `sqrtf` stays a call).
  `esp32_jtag.py profile` now attributes ROM samples to their caller (from `a0`): on esp32s3fastr3 in flight
  ROM code is 9.6 % of core 0, and its biggest callers are the simulator (AP_InertialSensor_SITL gyro noise,
  `rand_float`, SITL motor/frame forces, `fill_fdm`). Flight-code divides (`Vector3 /=`, EKF output states,
  low-pass alphas, position shaping) are about 0.1-0.25 % each, about 1-1.5 % together. Not worth changing
  shared maths code; on a real board the simulator's share disappears.
- Free memory in flight: ESP32 67 KB heap; S3 about 1 MB (mostly PSRAM). Worst loop: ESP32 5.1 ms, S3 3.2 ms.

Suggested loop rates with about 25 % headroom, realistic bench (no real sensor drivers yet: tier 2 adds SPI IMU
FIFO at 1 kHz, I2C baro, CRSF and GPS UARTs):
- ESP32 (esp32barefly): flown at `SCHED_LOOP_RATE 250`: 247-248 Hz in all 16 windows, 1-2 % of loops late,
  longest loop 6.1 ms, load 56-58 % (about 2.3 ms of work per loop). 250 Hz has ample headroom; 300 Hz would be
  about 70 % (not flown).
- ESP32-S3 FH4R2 (esp32s3fastr3): 400 Hz at 33 % load in flight.

### 15. Scope from 2026-11-27 evening: ESP32-S3 only, with PSRAM

Board clean-up (2026-11-27, owner's decision: Plane only from here): every experiment board named in this doc
and in `esp32s3-bench-report.md` (esp32bare*, esp32s3bare*, esp32s3fast*, esp32s3full*, esp32s3sim*, esp32s3can*,
esp32s3dshot) has been deleted; their results stay here as a record. The one board is `esp32s3plane`: the owner's
peripheral set (one SPI IMU, I2C baro, ELRS with passthrough telemetry, MSP OSD, telemetry radio, DroneCAN for GPS,
compass and battery, 10 servos + 2 bidirectional-DShot motors), with simulated sensors until hardware is wired.

Owner's decision: further work targets the ESP32-S3 only, on N4R2-class silicon: 4 MB flash, 2 MB quad PSRAM (the
bench ESP32-S3FH4R2). Octal PSRAM is out of scope: internal SRAM is the limit and octal does not change it, it would
cost GPIO 33-37, and octal-PSRAM modules carry a lower ambient rating (to check per module datasheet).
The classic ESP32 boards and results above stay as a record; the classic target still builds but is not tuned.

Quick fixes (both targets, in `AP_HAL_ESP32` / `esp32.h` / target sdkconfig):
- `AP_SCHEDULER_OVERTIME_MARGIN_US 50000` override removed (upstream 10 ms). It only filters which long loops count in
  the filtered loop time, which feeds the attitude controller's average dt and the arming loop-rate check.
- Interrupt watchdog on (`CONFIG_ESP_INT_WDT`, 300 ms, both cores): a timer-group watchdog independent of the
  systimer. Measured cost on the classic ESP32: none (317-329 Hz off vs 319-330 Hz on, same session).
- Task watchdog (3 s) now watches the main thread only, not IDLE0, which a saturated loop can starve.
- Main loop: the unconditional 250 us sleep after every loop is now the ChibiOS rule: 50 us (a real blocking sleep,
  `sleep_blocking`; `delay_microseconds` spins below 100 us) only if the INS wait did not call
  `delay_microseconds_boost()`. On the saturated classic ESP32 this did not help (flight 319-330 Hz against 335-339 Hz
  in an earlier session; task times identical, GCS/logger overruns up, inferred: core-0 low-priority threads got
  less time); not pursued after the scope change. On the S3 the INS wait yields every loop, so no extra sleep runs.
- `Util::available_memory()` now counts internal RAM only (`MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT`): `malloc()` never
  uses PSRAM, and `MALLOC_CAP_DEFAULT` included the PSRAM heap (the S3 reported about 1 MB free).

1 MB-class feature set (fence, avoidance, follow, OA path planner, camera, mount, RPM, landing gear, button, gripper,
gyro FFT, IMU temperature calibration, ADS-B, compass drivers, airspeed; `esp32.h` disables are now `#ifndef`):

| Build | Static .bss | Free internal RAM in flight | Flight | Core 0 idle in flight |
|---|---|---|---|---|
| esp32s3fastr3 | 62.0 KB | 43.8 KB | 396-399 Hz, load 33 % | 45.7 % |
| esp32s3fullr3 (features on) | 67.3 KB | 33.4 KB | 395-397 Hz, load 37 % | 38.7 % |
| esp32barefly (classic, for the record) | 102.2 KB | 67 KB | 335-339 Hz, load 100 % | n/a |
| esp32barefull (classic, features on) | 107.5 KB | 49 KB | 273-285 Hz, load 100 % | n/a |

Only about 1.1 % of S3 core 0 is in the features' own functions (IMU temperature calibration 0.6 %, mostly its
simulator path; airspeed 0.2 %; mount, gyro FFT, follow, compass 0.1 % or less). The rest is cache pressure from new
code on hot paths running from PSRAM (fetch stall 10.8 % to 13.5 % of busy cycles). Internal RAM is the scarce resource
on the S3: about 44 KB free with 150 KB of hot code in IRAM; every KB moved out of internal RAM can hold hot code.

PSRAM for large heap blocks (`esp32s3fullpsram` = `esp32s3fullr3` plus `CONFIG_SPIRAM_USE_MALLOC=y`,
`SPIRAM_MALLOC_ALWAYSINTERNAL=2048`, `SPIRAM_MALLOC_RESERVE_INTERNAL=32768`; `malloc_type(MEM_FAST)` forced internal,
which the EKF cores use; `available_memory()` counts PSRAM only when malloc can use it):

| Build | Flight | Load | Internal free in flight (JTAG) | PSRAM heap used |
|---|---|---|---|---|
| esp32s3fullr3 | 396-400 Hz | 36.4 % | 31.4 KB | baseline |
| esp32s3fullpsram | 395-400 Hz | 35.8 % | 47.4 KB | +17 KB |

- Read with `scratchpad`-style gdb walk of `registered_heaps` (GDB cannot call `heap_caps_*` on the target: its
  return breakpoint lands in flash-mapped code). Fields by offset: `free_bytes` at +4, `minimum_free_bytes` at +8.
- The main internal heap (0x3FCD40A0-0x3FCEEE34) is full in both builds; that is where allocations land first. The
  free internal RAM is the 32 KB ROM-reclaimed region at 0x3FCF0000 (priority-1 caps, so used only once priority-0
  internal is full) plus, with PSRAM malloc, 15 KB left in the 32 KB internal reserve pool.
- Only about 17 KB of allocations exceed 2 KB; the internal heap is mostly many small objects. Hot objects are small
  (sizeof: NavEKF3_core 4888, SITL::MultiCopter 2064, AC_AttitudeControl_Multi 1200, AC_PosControl 976).

Watchdog-reset persistence (both targets; `Util.cpp`, `Scheduler.cpp`): `was_watchdog_reset()` used to return
false unconditionally. It now reports panic, interrupt, task and other watchdog resets and CPU lock-up, and
`AP_HAL::Util::persistent_data` is kept in `RTC_NOINIT_ATTR` memory: saved at 10 Hz from the storage thread (core 1,
so it still runs while the main loop is stuck), loaded in `Scheduler::init` before any driver asks.
Test (`esp32_bench.py lockup`, no debugger attached): in GUIDED flight the MAVLink crash trigger 42/24/71/93 hung the
main loop; the task watchdog (3 s) rebooted the board; first heartbeat 11.2 s after the command; then
`WDG: T43 ... MC246` every 10 s (task 43 running, last command 246), as on ChibiOS. Copter comes back disarmed (neither vehicle re-arms itself;
Plane instead skips its pre-arm checks after a watchdog reset, so the operator can re-arm in flight). Open item: about 8 s from reset to heartbeat, against 1-2 s on ChibiOS.

## Review: S3 performance plan (Fable subagent, 2026-11-27; analysis only, nothing built)

Corrections to the notes above:
- A PERF report covers 4000 loops, not 10 s (`update_logging` is a 0.1 Hz task counted in ticks,
  `ArduCopter/Copter.cpp:223`). At 180 Hz a window is about 22 s, and the SIM clock runs at about 0.45x real time.
- `@SYS/tasks.txt` returns 8 bytes on the first read by design: that read switches collection on
  (`AP_Scheduler.cpp:491-494`) and needs `SCHED_OPTIONS` bit 0. Read it again one PERF window later.
- Two EKF3 cores run beside `AHRS_EKF_TYPE 10` ("EKF3 IMU0/IMU1 origin set"). The boot window before EKF start
  showed a 3983 us minimum loop against 4953 us after.

Why PSRAM XIP beats flash XIP (inferred): a 32-byte refill is about 78 clocks from quad PSRAM against about 84 from
quad flash (shorter command phase). At 80 MHz that is about 30 KB/ms, so 5 ms of stall is about 150 KB fetched per loop.

Ranked changes:

| # | Change | Expected | Risk |
|---|---|---|---|
| 1 | PSRAM 120 MHz, flash 40 MHz (PSRAM-XIP build; 80/120 fails IDF's timing static assert) | 180 to about 250 Hz | timing drift with temperature; F4R2 assumed to follow the F4R4 table |
| 2 | `EK3_IMU_MASK 1` or `EK3_ENABLE 0` for SIM-only runs | at least 1 ms per loop | none for bench |
| 3 | Fast path in IRAM via an ldgen linker fragment over `libArduCopter_libs.a` (`add_prebuilt_library` so ldgen sees it) | removes most of the stall; the only route to 400 Hz | RAM headroom |
| 4 | Sub-tick main-loop sleep (one-shot esp_timer + semaphore) and APM_UART on core 1 | 0.25-0.5 ms; needed for 400 Hz since 2.5 ms cannot be made from 1 ms ticks | UART buffers get real concurrency |
| 5 | 64 KB data cache / 64-byte lines | unknown; costs 32 KB of the RAM item 3 needs | check miss counters first |
| 6 | Keep `-Os` / `-fno-inline-functions`; `-O2` only for code already in IRAM | smaller code is faster here | - |
| 7 | Double-math cleanup, PIE/esp-dsp, unicore | negligible (double math about 0.1-0.3 ms, mostly SIM) | - |

Dual-core layout (owner's direction): core 0 keeps APM_MAIN, APM_TIMER, DeviceBus sensor threads (pin them; today
unpinned, `DeviceBus.cpp:124`) and the esp_timer task; core 1 takes APM_UART (today core 0, `Scheduler.cpp:111`),
RCOUT, RCIN, IO, STORAGE, `thread_create()` threads (pin by priority; today unpinned, `Scheduler.cpp:197`) and the
FreeRTOS timer task. Slow scheduler tasks share the main thread and semaphore with the fast loop
(`AP_Scheduler.cpp:352-354`) and GCS is not thread-safe, so stage 1 leaves them in the main thread running XIP after
the fast tasks; stage 2, only if needed, enables Copter's rate thread (`rate_thread.cpp`) so gyro, rate PID and motors
run alone on core 0 from RAM while EKF3, GCS and slow tasks move to core 1.

Hot-path code by object (map file): EKF3 93 KB, SIM model 27 KB, AP_Math and filters 20 KB, AHRS 20 KB, INS 19 KB,
attitude control and PID 15 KB, Copter glue 13 KB, motors 9 KB, scheduler 3 KB: about 218 KB against about 130 KB free
in the main region. First cut about 95 KB (everything but EKF3 and SIM); EKF3 needs function-level selection from a
profile. RAM that could be freed: `storageDriver` 16.7 KB of bss to PSRAM, unused SIM frame tables about 20 KB.

Cache-miss counters to read with OpenOCD `mdw` (not yet checked whether they need enabling): instruction-bus misses
0x600C40C8, accesses 0x600C40CC; data-bus accesses 0x600C40D8 (`soc/esp32s3/register/soc/extmem_reg.h`).

## Plain ESP32 (no PSRAM) estimate (Fable subagent, 2026-11-27; built, not run)

The classic target (`targets/esp32/esp-idf/`) was ported to IDF 6.1.1 the same way as the S3 and a new board
`hwdef/esp32bare` (SIM-on-hardware, MAVLink on UART0, IDF log on UART1 GPIO17/16, no Wi-Fi, no PSRAM) builds.

| Step | S3 measured | Classic ESP32 estimate | Binding constraint on classic |
|---|---|---|---|
| flash XIP | 162 Hz | about 130 Hz (115-150) | flash refills through one 32 KB cache shared by code and data |
| + hot list in IRAM | 333 Hz | about 300 Hz (250-333) | LX6 compute (about 1.2x slower per MHz) + residual flash misses |
| + sub-tick sleep | 386-391 Hz | about 330 Hz (280-385) | about 3.0 ms of work against the 2.5 ms budget |

- Sizes (measured): IRAM 64 KB of 128 KB; static DRAM 117 KB of 181 KB; flash `.text` 918 KB.
- The 259-function hot list (93.6 KB with literals) overflows 128 KB IRAM by 26.6 KB;
  `CONFIG_ESP_SYSTEM_ESP32_SRAM1_REGION_AS_IRAM=y` makes it link with 14 KB spare. Without it about 63 KB fits
  (about 70 % of core-0 samples instead of 83 %).
- DRAM fits without PSRAM: about 105 KB heap left after runtime allocations (inferred from the map and S3 use).
- Every flash write stalls both cores on the classic (no XIP-from-PSRAM escape), so parameter saves add jitter.
- Unverified figures (2-way cache, 32-byte lines, CoreMark/MHz) need the ESP32 TRM and the ESP32/ESP32-S3 datasheets.
- Verdict: viable for Copter at `SCHED_LOOP_RATE` 250-300; 400 Hz marginal. The owner has plain ESP32 boards to
  measure this.

Bench plan for a plain ESP32 dev board (WROOM-32 type with 4 MB flash; not WROVER or PICO-D4, whose GPIO16/17 are
taken by PSRAM or flash):
- MAVLink on UART0 (GPIO1/3, the board's USB-UART bridge) at 115200; IDF log and panics on UART1 TX GPIO17.
- Build `Tools/scripts/esp32_idf6_build.sh esp32bare copter`, flash `Tools/scripts/esp32_flash.sh esp32bare <port>`
  (bootloader 0x1000, partition table 0x8000, app 0x10000; the bootloader must come from the same build because of
  the SRAM1-as-IRAM option).
- Runs (`esp32_bench.py --idle 150 --stress 90`; a PERF window is about 31 s at 130 Hz):

| Run | Board folder | Predicted idle |
|---|---|---|
| flash XIP | `esp32bareflash` (to create: include esp32bare, no `iram_functions.txt`, no SRAM1 option, ISR dispatch off) | about 130 Hz |
| + hot list in IRAM | `esp32baretick` (to create: esp32bare with ISR dispatch off) | about 300 Hz |
| + sub-tick sleep | `esp32bare` | about 330 Hz |

- Compare idle PERF, the worst stress loop (flash writes stall both cores here), `Copter::read_AHRS` average in
  `tasks.txt` against 1702 us on the S3, and `MEMINFO.freemem` (largest internal block, predicted about 87 KB at
  most). Optional: `EK3_IMU_MASK 1` to see whether one EKF3 core reaches 400 Hz.

## Review: vabe7's open upstream ESP32 PRs (Fable subagent, 2026-11-27; read-only)

| PR | What | Verdict for this branch |
|---|---|---|
| [#35348](https://github.com/ArduPilot/ardupilot/pull/35348) | RCOutput allocates MCPWM resources dynamically until the driver runs out; channel assert `< 12` to `<= 12`; CI green | adopt: applies cleanly and replaces our `MCPWM_LL_GET` shim and `MAX_CHANNELS == 0` guard |
| [#34393](https://github.com/ArduPilot/ardupilot/pull/34393) | RmtSigReader on `driver/rmt_rx.h` with two 128-symbol buffers; fixes `#if HAL_ESP32_RCIN`; PPM and SBUS tested by the author | adopt instead of our untested rewrite (ours receives 64 symbols; a dense SBUS frame may need about 125) |
| [#35304](https://github.com/ArduPilot/ardupilot/pull/35304) | I2C moved to the `i2c_master` API; fixed StampFly watchdog resets | adopt when the first I2C sensor goes on; `i2c_sw.c` and CMake need hand merging; it caps transfer timeouts at 20 ms |
| [#35208](https://github.com/ArduPilot/ardupilot/pull/35208) | per-board `hwdef/<board>/sdkconfig.defaults` | duplicates ours; reshape ours to its variable name and `EXISTS` check to ease rebases |
| [#35401](https://github.com/ArduPilot/ardupilot/pull/35401) (draft) | ESP-IDF 6.1 update; same sdkconfig choices as ours, fewer components, SPI host renames in classic hwdefs | skip; ours is a superset (take the SPI renames only if classic boards are built) |
| [#35402](https://github.com/ArduPilot/ardupilot/pull/35402) (draft) | ESP32-S31 target with 200 MHz octal PSRAM XIP; author reports 400 Hz | skip (other chip) |

Data points from those PRs: #35208's author measured 150 to 270 Hz on an octal-PSRAM N16R8 with XIP (Wi-Fi on, no IRAM
placement), below the 320-430 Hz octal estimate in finding 7. #35402 reports 400 Hz on the S31 without IRAM placement.

## Open questions for review

1. Root cause and fix for finding 3.
2. Why the minimum loop time is about 5 ms, and the best way to reach 400 Hz (or the right `SCHED_LOOP_RATE`).
3. Whether the `_hal_initialized` change (finding 2) is safe for the other ESP32 boards and threads.
4. ~~Why MAVFTP reads of `@SYS/tasks.txt` stop after 8 bytes~~ answered above (first read only enables collection).
5. Whether the RMT RX rewrite keeps the old frame-end and glitch-filter behaviour.
