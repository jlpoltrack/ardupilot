# ESP32-S3 bench report: features, real drivers, CAN (2026-11-27)

Target: ESP32-S3FH4R2 (N4R2 class: 4 MB flash, 2 MB quad PSRAM), ESP-IDF 6.1.1, Copter, simulation on the chip
(the simulator flies the vehicle; drivers and flight code run for real). Background and earlier results:
`esp32s3-idf6-findings.md` (sections 14-15).

## Outcome

- The S3 holds 400 Hz in simulated flight with the 1 MB-class feature set, large heap blocks in PSRAM, and each new
  real driver on its own. Every configuration except CAN with traffic stayed at 394-400 Hz.
- Real drivers cost core-0 time mainly through the shared instruction cache, not in their own code: their own
  functions are a few percent of core 0, but each one adds PSRAM-resident code that raises instruction-fetch stalls.
- A second IMU costs about 9 points of load (mostly the second EKF core). Same bus and separate buses measured the
  same here, because the simulated bus has no wire time; on hardware the shared bus will be worse.
- CAN with traffic is the most expensive feature (384-394 Hz, 61 % load, 22 KB internal RAM). The owner rates CAN a
  nice-to-have, so it stays off by default.
- All new features compile; DShot, CAN and GPIO interrupts still need hardware tests (plans in their docs).

## Method

- `esp32_bench.py compare <board>`: flash, 20 s disarmed, then 150 s GUIDED flight round a 50 m square at 20 m with
  MAVLink logging acknowledged by the bench (the realistic load from findings section 14); then a cruise with a
  10 s perfmon window (hardware counters on core 0; the cores are not halted).
- `esp32_jtag.py profile`: PC sampling over JTAG (halts the cores about 11 times a second), taken after the bench
  disconnects, with the copter still cruising.
- Flight rate and load are ArduPilot's own PERF figures. "Core 0 idle" and "fetch stall" are perfmon.

## Flight results (perfmon window while connected and logging)

| Board | What it adds over the baseline | Flight | Load | Core 0 idle | Fetch stall | Static internal RAM |
|---|---|---|---|---|---|---|
| esp32s3fullpsram | baseline: 1 MB-class features, PSRAM malloc | 394-398 Hz | 36.1 % | 44.3 % | 13.9 % | 304.0 KB |
| esp32s3simbaro | real MS5611 driver, simulated I2C | 400 Hz | 38.2 % | 38.0 % | 16.9 % | 306.0 KB |
| esp32s3simserial | real u-blox GPS + CRSF parsers, virtual UARTs | 394-399 Hz | 47.2 % | 32.2 % | 25.8 % | 304.2 KB |
| esp32s3simimu | real ICM-42688 driver, simulated SPI | 397-399 Hz | 40.8 % | 43.0 % | 20.2 % | 297.6 KB |
| esp32s3simimu2same | two IMUs, one SPI bus | 394-399 Hz | 49.6 % | 33.3 % | 19.1 % | 300.8 KB |
| esp32s3simimu2diff | two IMUs, two SPI buses | 397-400 Hz | 50.3 % | 33.0 % | 19.0 % | 300.8 KB |
| esp32s3can | DroneCAN, nothing on the pins (bus errors) | 393-399 Hz | 46.6 % | 32.0 % | 27.0 % | 311.2 KB |
| esp32s3canloop | DroneCAN, controller self-test loopback, ESC commands for 4 motors | 384-394 Hz | 61.2 % | 21.0 % | 35.9 % | 311.2 KB |

Static internal RAM is `.dram0.data + .dram0.bss + .iram0.text + .iram0.ap_text` from the map file. The IMU boards
are lower than the baseline because the shortcut IMU backend is compiled out. Run-time internal free RAM was read
over JTAG on two boards only: baseline 47.4 KB, `esp32s3can` 25.3 KB (its 32 KB internal reserve also hit 0 once).

## Where the time goes (JTAG profiles, after disconnect)

Disconnected, the baseline itself has only 21.7 % of core 0 idle (against 44 % connected), so profiles are compared
with that disconnected baseline, not with the connected numbers above. Cause of the difference not yet known.

| Board | Core 0 idle | Own code of the new feature (share of core 0) | Notes |
|---|---|---|---|
| esp32s3fullpsram | 21.7 % | n/a | PSRAM-resident code 10.4 % of core 0 |
| esp32s3simserial | 8.9 % | GPS parser 2.1 %, virtual UART 0.3 %; GPS model 1.3 %, CRSF model 0.3 % | CRSF parser runs on core 1; timer thread 3 % to 11 %; PSRAM code 26 % |
| esp32s3canloop | 15.5 % | CAN driver + IDF TWAI 4.8 %, DroneCAN 1.8 % | scheduler/timer overhead 11.8 % to 16.4 %; PSRAM code 28 %; DroneCAN thread 11.5 % of core 1 |
| esp32s3simimu | 0.4 % | driver 1.9 %, INS front end 8.6 %, chip model 12.3 % | SPI bus thread 62 % of core 0: disagrees with perfmon (43 % idle), see below |

- The pattern in every profile: the new feature's own code is small, but the share of core 0 running from PSRAM rises
  (10 % to 25-28 %) and fetch stalls rise with it. The S3's 32 KB instruction cache (already at its maximum) is
  shared by both cores, so code on core 1 (DroneCAN, CRSF) also evicts core 0's cached code.
- IMU profile anomaly: the bus thread is not spinning (it sleeps until the next callback, at least one tick). The
  likely cause, not verified, is the profiler: its halts leave the simulated FIFO, which runs on its own clock, with
  a backlog the driver then reads in a burst. Trust the perfmon numbers for the IMU boards.

## Caveats

- Simulated buses have no wire time and no IDF driver cost (SPI DMA, I2C transactions, UART interrupts), so SPI and
  I2C costs are lower bounds and the same-bus penalty for two IMUs is understated.
- The simulated chips' own work (12 % of core 0 for the IMU model) is part of the measured load; a real board does
  not pay it, but pays the wire and interrupt costs above instead.
- New driver code runs from PSRAM: no board's IRAM list was regenerated from a profile with the new drivers.
- One flight per board; earlier runs varied by about +/-5 Hz and a few points of load.
- The baseline run logged `Internal Errors 0x100` (`logger_blockcount_mismatch`); probably the bench starting and
  stopping its log client, not yet checked.

## Other work in this session

- 1 MB-class features re-enabled (`esp32.h` disables are now `#ifndef`); large heap blocks in PSRAM
  (`CONFIG_SPIRAM_USE_MALLOC`, threshold 2 KB, fast memory forced internal): internal free in flight 31 to 47 KB.
- Scheduler: upstream overtime margin, interrupt watchdog on, task watchdog on the main thread, ChibiOS-style yield.
- Watchdog resets now detected, with persistent data in RTC memory; tested in flight with the MAVLink lockup
  trigger (`esp32_bench.py lockup`): reboot, first heartbeat 11.2 s later, `WDG:` reports as on ChibiOS. Copter
  comes back disarmed; Plane skips its pre-arm checks so the operator can re-arm in flight (Plane test, 2026-11-27: watchdog reset reported, reboot to heartbeat 10.5 s). Boot takes about 8 s, against 1-2 s on ChibiOS.
- Built by subagents, compile-only so far: CAN driver on IDF 6.1's TWAI API (`esp32s3-can-gpio.md`), GPIO
  interrupts, DShot150/300/600 and bidirectional DShot (`esp32s3-dshot.md`), simulated SPI/I2C/UART sensors
  (`esp32s3-sim-sensors.md`). The CAN driver gained a test-only self-test option (`HAL_ESP32_CAN_SELF_TEST`).
- Build warnings fixed at the cause: the `CONFIG_SPIRAM_ALLOW_BSS_SEG_EXTERNAL_MEMORY` redefinition (about 1085 per
  build) and a zero-length I2C bus table. Open: the linker's `iram0_0_seg` notice from `ap_iram.ld` (moving the
  script after the IDF libraries breaks the link) and `-Walloc-size-larger-than` from `AP_Common.h:249`.
- Scope set by the owner: S3 N4R2 only (octal PSRAM dropped), no SD hardware (SD logging parked), CAN optional.

## Plane (esp32s3plane), 2026-11-27 evening

The owner flies Plane; target loop rate 200 Hz (Plane's own default is 50). Board: the owner's peripheral set,
simulated sensors (SPI IMU, I2C baro, UBX GPS standing in for the DroneCAN GPS, CRSF with passthrough telemetry),
real UARTs for MSP OSD and a telemetry radio, 10 servos + 2 bidirectional-DShot motors, DroneCAN in self-test.
Bench flight: TAKEOFF mode, then LOITER (`esp32_bench.py compare --rates`).

Loop-rate sweep with the Copter-derived IRAM list (115 KB placed):

| Rate | Flight | Load | Core 0 idle | Fetch stall |
|---|---|---|---|---|
| 50 Hz | 50 Hz | 21.8 % | 62.0 % | 49.2 % |
| 100 Hz | 100 Hz | 32.4 % | 46.7 % | 55.5 % |
| 200 Hz | 198-200 Hz | 54.3 % | 17.6 % | 60.9 % |
| 300 Hz | 269-275 Hz | 100 % | 0.7 % | 62.8 % |

IRAM list for Plane (profile: 3000 samples in a 300 Hz loiter; simulator code, 20.6 % of core 0, excluded):

| IRAM list | Placed | 200 Hz: flight, load, core 0 idle, stall | 300 Hz flight | Internal free in flight |
|---|---|---|---|---|
| Copter-derived | 115.4 KB | 198-200 Hz, 54.3 %, 17.6 %, 60.9 % | 269-275 Hz | 34.6 KB |
| Plane profile only (>= 1 sample) | 97.4 KB | 190-192 Hz, 65.0 %, 3.3 %, 65.0 % | 215-219 Hz | 53 KB |
| Copter-derived + densest 16 KB of Plane code | 127.1 KB | **200 Hz, 40.0 %, 32.1 %, 52.2 %** | **294-298 Hz** | 22.9 KB |

- Lesson: a sampling profile undercounts small, very frequently called functions (accessors, vector maths, libm,
  `micros()`). Rebuilding the list from one Plane profile dropped them and lost 8-20 % of rate; keep an existing
  list and add to it. Of the 16 KB picked, 4.3 KB were IDF functions already in IRAM (the CSV has no region column).
- The bench is pessimistic for a real board: simulator code is about 20 % of core 0 and stays in PSRAM, and the
  real SPI/I2C/UART driver paths are not exercised. Regenerate additions from a real-board profile.
- Internal RAM margin: 22.9 KB free in flight, all in the 32 KB ROM-reclaimed region; the 32 KB internal reserve
  pool reached 0 at some point in every PSRAM-malloc build. More placement should wait for real hardware numbers.

## Recommendations

1. Regenerate the IRAM list from a flight profile of a board with all chosen real drivers (IMU, baro, GPS, CRSF,
   DShot) and place their hot paths; internal RAM (about 47 KB free) is the budget.
2. Test DShot on hardware next (DSLogic on GPIO 33-36, then an ESC without props): it is flight-critical and
   bidirectional DShot replaces the gyro FFT for notch tracking.
3. One IMU, or two on separate SPI buses; verify the shared-bus penalty with a real IMU if two are wanted.
4. Battery monitoring: INA2xx on I2C (`BATT_MONITOR 21`) preferred; analog on ADC1 pins as fallback.
5. Leave CAN off by default. If wanted later: move its interrupt to core 1, its thread stack to PSRAM, and measure
   with a real transceiver and node.
6. Investigate: the disconnected-state load (21.7 % vs 44 % idle), the IMU profile anomaly, and the 8 s boot.
