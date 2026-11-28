# ESP32 families for ArduPilot Copter at 400 Hz

Companion to `docs/esp32s3-idf6-findings.md` (our ESP32-S3 measurements). Written 2026-11-27. Nothing here was built
or run for this document; the only measured numbers are the S3 ones from the findings file.

Source tags used on every figure:

| Tag | Meaning |
|---|---|
| **[D]** | read in the ESP32-S31-WROOM-3/3U module datasheet, pre-release v0.7 (2026-09-03), owner-supplied |
| **[I]** | read in ESP-IDF v6.1.1 source (`soc_caps.h`, Kconfig, linker scripts, PSRAM drivers, docs) |
| **[M]** | measured by us on the ESP32-S3FH4R2 (findings file) |
| **[U]** | reported by an upstream ArduPilot PR author, not reproduced by us |
| **[E]** | estimate or inference made here |
| **[?]** | from memory; needs the vendor document named in "Documents to request" |

## 1. Chips at a glance

Clock is the highest IDF option. "RAM" is the internal pool that can hold code or data, then what the default linker
script lets an application place in it. All rows [I] unless tagged.

| Family | CPU | Cores | MHz | Hardware float | RAM: total / linkable | Cache | Radio | IDF 6.1.1 | ArduPilot |
|---|---|---|---|---|---|---|---|---|---|
| ESP32 (classic) | Xtensa LX6 [?] | 2 | 240 | single | 520 KB in fixed banks: 128 KB code (+40 KB option), about 176 KB static data | 32 KB per core, code and data share it; geometry not in IDF (2-way, 32 B lines [?]) | Wi-Fi 4, BT Classic, BLE | supported | upstream target `esp32` |
| ESP32-S2 | Xtensa LX7 [?] | 1 | 240 | **none** | 320 KB shared | I 8/16 KB + D 8/16 KB, 4-way | Wi-Fi 4 | supported | none |
| ESP32-S3 | Xtensa LX7 [?] | 2 | 240 | single | 416 KB shared / about 340 KB | I 16/32 KB + D 32/64 KB, 4/8-way, 32 B lines (D: 64 B option) | Wi-Fi 4, BLE 5 | supported | upstream target `esp32s3` |
| ESP32-C3 | RV32IMC | 1 | 160 | **none** | 384 KB / 314 KB | 16 KB shared | Wi-Fi 4, BLE 5 | supported | none |
| ESP32-C5 | RV32IMAC | 1 | 240 | **none** | 384 KB / 313 KB | 32 KB shared, 32 B lines | Wi-Fi 6 dual-band, BLE 5, 802.15.4 | supported | none |
| ESP32-C6 | RV32IMAC | 1 | 160 | **none** | 512 KB / 441 KB | size not in IDF | Wi-Fi 6, BLE 5, 802.15.4 | supported | none |
| ESP32-C61 | RV32IMAC | 1 | 160 | **none** | 320 KB / 251 KB | 32 KB shared, 32 B lines | Wi-Fi 6, BLE 5 | supported | none |
| ESP32-H2 | RV32IMAC | 1 | 96 | **none** | 320 KB / 252 KB | size not in IDF | BLE 5, 802.15.4 | supported | none |
| ESP32-P4 | RV32IMAFC | 2 | 400 (360 before rev 3) | single | 768 KB minus the L2 cache: 568 / 440 / 184 KB | L1 I 16 KB + D 64 KB, 64 B lines; L2 128/256/512 KB taken from RAM | **none** | supported | none |
| ESP32-S31 | RV32IMAFC | 2 | 320 [D][I] | single [I] | 512 KB [D] / 492 KB [I] | L1 I 16 KB + D 64 KB, 64 B lines, no L2 [I] | Wi-Fi 6 2.4 GHz, BLE 5.4, BT Classic, 802.15.4 [D] | supported, but still built with IDF's chip bring-up flag | draft PR #35402 only |

Others in IDF 6.1.1: ESP32-C2 (120 MHz, no float, 187 KB), ESP32-H21 (preview; 96 MHz, no float) and ESP32-H4 (preview;
2 cores at 96 MHz, single float, 253 KB, quad PSRAM at 64 MHz with XIP). None is a 400 Hz candidate; H4 is the only
one that could run Copter at all and is estimated at 100-130 Hz as-is [E].

All hardware float units are single precision only (the RISC-V parts build with `-mabi=ilp32f`); `double` is software
on every family [I]. On the S31, internal RAM is not behind the cache; on the P4 it is behind the L1 cache [I].

## 2. Flash and PSRAM interfaces

"Time per line" is the cache-line refill, counted from the read command each driver programs (command + address +
latency + data clocks). The clock counts are [E] built from [I] register values; the octal and hex latency counts assume
the driver's dummy length is in half-clocks, which matches the latency it logs (10/14/18 cycles). Effective MB/s
includes that overhead; raw MB/s is the data phase only. "k" is cost per byte relative to our measured reference.

| Memory (family) | Lines | Clock | Raw MB/s | Clocks per line | Time per line | Effective MB/s | k |
|---|---|---|---|---|---|---|---|
| Quad PSRAM (S3, reference) | 4, single edge | 80 MHz | 40 | 78 / 32 B | 975 ns | 33 | 1.00 |
| Quad PSRAM (S3, C5, C61) | 4, single edge | 40 / 120 MHz | 20 / 60 | 78 / 32 B | 1950 / 650 ns | 16 / 49 | 2.0 / 0.67 |
| Quad flash (S3) | 4, single edge | 80 MHz | 40 | 84 / 32 B | 1050 ns | 30 | 1.08 |
| Quad flash (classic ESP32) | 4, single edge | 80 MHz | 40 | 86 / 32 B (line size [?]) | 1075 ns | 30 | 1.10 |
| Quad flash (S31, P4; format assumed as S3) | 4, single edge | 80 MHz | 40 | 148 / 64 B | 1850 ns | 35 | 0.95 |
| Octal PSRAM (S3 R8 modules) | 8, both edges | 80 MHz | 160 | 28 / 32 B | 350 ns | 91 | 0.36 |
| Octal PSRAM (S31) | 8, both edges | 200 MHz | 400 | 48 / 64 B | 240 ns | 267 | 0.12 |
| Hex PSRAM (P4) | 16 data, both edges | 200 MHz | 800 | 32 / 64 B | 160 ns | 400 | 0.08 |

| Family | Flash [I] | PSRAM [I] | Max PSRAM mapped | Code from PSRAM (XIP) |
|---|---|---|---|---|
| ESP32 | quad, 80 MHz (IDF default 40) | quad, 40 or 80 MHz (80 needs flash at 80) | 4 MB (more only by bank switching) | **no**: data only, and it shares the 32 KB cache with flash |
| ESP32-S2 | quad, 80 MHz | quad, 80 MHz | 10.5 MB | yes |
| ESP32-S3 | quad 80 MHz (120 single-edge); octal on octal-flash modules | quad 40/80/120 MHz; octal 40/80 MHz (120 experimental, drifts with temperature) | 32 MB window shared with flash | yes |
| ESP32-C5, C61 | quad, 80/120 MHz | quad, 40/80/120 MHz (flash and PSRAM must use the same clock above 40) | 32 MB window shared with flash | yes |
| ESP32-C3, C6, H2 | quad, 80 MHz (H2: 64) | none | - | - |
| ESP32-P4 | quad, 80/120 MHz, own bus | hex, 200 MHz (250 from rev 3), own bus | 64 MB | yes |
| ESP32-S31 | quad, 80 MHz [D][I], up to 32 MB [D], own controller [D] | octal, 200 MHz [D]; in-package 8/16/32 MB [D] | 64 MB window [I] | yes [I] |

Notes: IDF also offers 250 MHz for S31 PSRAM, but the module datasheet only guarantees 200 MHz [D]. IDF defaults are
slow (flash mode DIO, PSRAM 40 MHz on S3/C5): set QIO and the PSRAM clock explicitly. With XIP from PSRAM, flash
writes no longer freeze code execution [I]; on the classic ESP32 every parameter save stalls both cores.

## 3. Flight-controller peripherals

A Copter needs one SPI bus (IMU), one I2C bus (baro, compass), three serial ports (GPS, RC, telemetry) or two plus
USB, and 4-8 motor outputs. All counts [I]; the S31 row also agrees with [D].

| Family | SPI (non-flash) | I2C | UART | RMT (TX + RX) | MCPWM outputs | CAN | USB | Verdict |
|---|---|---|---|---|---|---|---|---|
| ESP32 | 2 | 2 | 3 | 8, any direction | 12 | 1 | none (needs a USB-UART bridge) | enough |
| ESP32-S2 | 2 | 2 | 2 | 4, any direction | **none** | 1 | OTG full-speed | short on UARTs and PWM |
| ESP32-S3 | 2 | 2 | 3 | 4 + 4 | 12 | 1 | Serial/JTAG + OTG full-speed | enough |
| ESP32-C3 | 1 | 1 | 2 | 2 + 2 | **none** | 1 | Serial/JTAG | too few |
| ESP32-C5 / C6 | 1 | 1 + 1 low-power | 2 + 1 low-power | 2 + 2 | 6 | 2 | Serial/JTAG | tight |
| ESP32-C61 | 1 | 1 | 3 | **none** | **none** | none | Serial/JTAG | no |
| ESP32-P4 | 2 | 2 + 1 | 5 + 1 | 4 + 4 | 12 | 3 | Serial/JTAG + OTG high-speed + OTG full-speed | ample; also SD and Ethernet |
| ESP32-S31 | 2 | 2 + 1 | 4 + 1 | 4 + 4 | 24 | 2, CAN FD | Serial/JTAG + OTG high-speed | ample; also SD (4-bit) and gigabit Ethernet MAC |

The ESP32 HAL drives motors with MCPWM only and uses RMT only for RC input; there is no DShot code in
`libraries/AP_HAL_ESP32`. DShot through RMT would be new work and is limited to 4 outputs on S3, S31 and P4 (4
TX-capable channels), 8 on the classic.

ArduPilot state: upstream has `targets/esp32` and `targets/esp32s3` on ESP-IDF v5.3; our branch moves both to v6.1.1.
The S31 exists only in draft PR [#35402](https://github.com/ArduPilot/ardupilot/pull/35402), which needs the IDF 6.1
update PR #35401 first and builds with Wi-Fi on, octal PSRAM at 200 MHz and XIP. No other family has a target.

## 4. Loop-rate model

From the S3 measurements, a Copter loop costs:

`loop time = C x c + S x k x h + R`

- **C**: CPU time per loop on the S3 at 240 MHz when everything is cached. **c**: the other chip's CPU time ratio.
- **S**: time per loop spent waiting on cache refills at the reference memory (quad PSRAM, 80 MHz, 32 KB + 32 KB
  caches). **k**: refill cost per byte from the table in section 2 (times a cache-size factor where caches differ).
- **h**: share of S left after hot code is moved to internal RAM (1 when nothing is moved).
- **R**: end-of-loop sleep overhead: 0.56 ms with the stock 1 ms tick, 0.4 ms with our sub-tick sleep.

The measurements do not pin down the split between C and S, so every estimate below is the span of two fits. Both
reproduce the S3 anchors by construction (180 Hz as-is, 386-391 Hz with 88 KB in RAM and sub-tick sleep) [M].

| Fit | C | S | h with 88 KB moved | Based on |
|---|---|---|---|---|
| Stall-heavy | 0.6 ms | 4.4 ms | 0.35 | PSRAM at 40 vs 80 MHz (findings section 6: "about 90 % stall") |
| CPU-heavier | 1.7 ms | 3.3 ms | 0.14 | PSRAM at 80 vs 120 MHz and the hot-code-in-RAM result |

| Check | Predicted | Observed |
|---|---|---|
| S3, quad PSRAM at 40 MHz | 100-113 Hz | 89-95 Hz [M], one window |
| S3, quad PSRAM at 120 MHz | 224-244 Hz | 222 Hz [M] |
| S3, quad flash at 80 MHz | 169-172 Hz | 162 Hz [M] |
| S3 N16R8, octal PSRAM XIP | 290-365 Hz at 80 MHz (216-231 at IDF's default 40 MHz) | 270 Hz with Wi-Fi on, clock not stated [U] |
| S31, octal PSRAM at 200 MHz | 1.0-1.9 ms of work per 2.5 ms loop: 400 Hz | 400 Hz with Wi-Fi on [U] |

The CPU-heavier fit matches four of the five checks, so the true stall share is probably nearer 65 % than 90 %. That
matters for fast-memory chips: once the stall is gone, the S3-class CPU itself needs 0.6-1.7 ms of the 2.5 ms budget.
Limits: one load only (disarmed SIM-on-hardware Copter, two EKF3 cores, no Wi-Fi, no real sensors), a linear model,
and CPU ratios taken from clock ratio alone for the RISC-V parts.

Internal RAM for hot code (the profiled hot set is about 90 KB for 83 % of samples and about 220 KB in total [M]):

| Family | Room for hot code | Source |
|---|---|---|
| ESP32-S3 | about 90 KB fits (60 KB of the pool left at link time); 220 KB does not | [M] |
| ESP32 | 63 KB in the 128 KB code bank; the 93.6 KB list links only with `ESP_SYSTEM_ESP32_SRAM1_REGION_AS_IRAM` (14 KB spare) | findings file, built not run |
| ESP32-S31 | 492 KB pool: 90-150 KB comfortably; all 220 KB only if the heap moves to PSRAM | [E] from [I] |
| ESP32-P4 | 440 KB with a 256 KB L2 cache: all 220 KB | [E] from [I] |

## 5. Estimated Copter loop rate (`SCHED_LOOP_RATE` 400)

"As-is" is the stock HAL with code executing in place. "Optimized" adds hot code in internal RAM plus sub-tick sleep.
Without sub-tick sleep a loop is a whole number of 1 ms ticks, so 1.75-2.75 ms of work gives 333 Hz [M]. 400 means
the cap; "work" is C x c + S x k x h against the 2.5 ms budget, before the 0.4-0.56 ms sleep overhead.

| Configuration | Code from flash, as-is | Code from flash, optimized | Code from PSRAM, as-is | Code from PSRAM, optimized |
|---|---|---|---|---|
| ESP32, no PSRAM | about 130 Hz (115-160) [E] **measurable now** | about 330 Hz (280-385) [E] **measurable now** | not possible | not possible |
| ESP32 with PSRAM (WROVER) | same as above; PSRAM competes for the cache [E] | same as above [E] | not possible (no XIP) | not possible |
| ESP32-S3, no PSRAM | 162 Hz [M] | 375-385 Hz [E] | - | - |
| ESP32-S3, quad PSRAM 80 MHz (R2) | 162 Hz [M] | 375-385 Hz [E] | 180 Hz [M] | 386-391 Hz [M] |
| ESP32-S3, quad PSRAM 120 MHz, flash 40 MHz | - | - | 222 Hz [M] | 400 [E], work 1.6-2.0 ms |
| ESP32-S3, octal PSRAM 80 MHz (R8) | 162 Hz [E]; 150 Hz with Wi-Fi [U] | 375-385 Hz [E] | 290-365 Hz [E]; 270 Hz with Wi-Fi [U] | 400 [E], work 1.2-1.9 ms |
| ESP32-S31, octal PSRAM 200 MHz | 140-200 Hz [E] | 370-400 Hz with the 90 KB list; 400 with more [E] | 400 [U]; model: work 1.0-1.9 ms [E] | 400 [E], work 0.7-1.4 ms |
| ESP32-P4, hex PSRAM 200 MHz | 260-400 Hz with the default 128 KB L2; about 400 with 256 KB [E] | 400 [E] | 400 [E], work 0.7-1.3 ms | 400 [E] |
| ESP32-C5 / S2 / C3 / C6 / C61 (no float unit) | under 100 Hz [E] | under 100 Hz [E] | under 100 Hz [E] | under 100 Hz [E] |

Assumptions behind the non-S3 rows:

- **ESP32**: LX6 about 1.2x slower per MHz than LX7 [?]; one 32 KB cache per core for code and data together, taken
  as 1.0-1.4x the S3 miss volume [E]. The centre values are the findings file's plain-ESP32 estimate.
- **ESP32-S31**: c = 0.75 from 320 vs 240 MHz with equal work per cycle assumed [E]; 16 KB instruction cache taken as
  1.0-1.5x the S3 miss volume [E]. No hot-code placement is needed for 400 Hz; it only adds margin.
- **ESP32-P4**: c = 0.6 at 400 MHz [E]. The L2 cache can hold most of the hot set, so few refills reach flash; how
  many is the weakest number here (nothing measured on a two-level cache).
- **No float unit**: EKF3 is single-precision float throughout; software float is taken as 10-30x slower on that
  share [E], which puts CPU time alone far past 2.5 ms regardless of memory.

### What to measure next on the plain ESP32 boards

The first three are the bench plan already in the findings file (`esp32bare` builds but has never been flashed).

| # | Run | Predicted | What it settles |
|---|---|---|---|
| 1 | Flash XIP baseline, 80 MHz QIO | about 130 Hz | classic cache penalty vs the S3's 162 Hz |
| 2 | + 93.6 KB hot list in RAM (SRAM1-as-IRAM option) | about 300 Hz (333 max) | whether the S3 profile's hot list transfers to LX6 |
| 3 | + sub-tick sleep | about 330 Hz | whether 400 Hz is reachable at all without PSRAM |
| 4 | Run 1 with flash at 40 MHz | about 75-90 Hz | the classic's own C and S (stall = difference between runs 4 and 1) |
| 5 | Run 3 at 160 MHz CPU | - | CPU share directly; also worth one run on the S3 to choose between the two fits |
| 6 | Parameter-save stress on run 3 | - | worst loop while flash writes stall both cores |
| 7 | Run 3 with `EK3_IMU_MASK 1` | - | whether one EKF3 core reaches 400 Hz |

Not measurable on a plain ESP32: anything with code in PSRAM (the classic cannot execute from it).

## 6. Recommendation

| Goal | Choice | Why | Caveat |
|---|---|---|---|
| 400 Hz Copter, best overall | **ESP32-S31 with in-package octal PSRAM**, XIP from PSRAM at 200 MHz | only family reported at 400 Hz with no code placement [U]; 8x our S3's refill bandwidth; 24 PWM outputs, CAN FD, high-speed USB, 492 KB RAM | pre-release datasheet, IDF still in bring-up mode for it, ArduPilot support is one draft PR; stay at 200 MHz |
| 400 Hz Copter on hardware and code we have | **ESP32-S3 with octal PSRAM (N8R8/N16R8)**, XIP at 80 MHz, hot code in RAM, sub-tick sleep | 386-391 Hz already measured on the slower quad part [M]; octal is estimated to cut the work from 2.15 ms to 1.2-1.9 ms [E] | needs our hot-code placement tooling; avoid the 120 MHz modes |
| Lowest cost | **ESP32-S3 without PSRAM or with 2 MB quad (FH4R2)** plus hot code in RAM; plain ESP32 if the boards on hand are to be used | S3: 375-391 Hz; ESP32: about 330 Hz, comfortable at `SCHED_LOOP_RATE` 250-300 | classic: parameter saves stall both cores, no USB, 14 KB of code RAM spare |
| Most headroom, wired vehicle | ESP32-P4 with hex PSRAM | fastest CPU and memory, two-level cache | no radio, no ArduPilot target, larger design |
| Avoid | S2, C2, C3, C5, C6, C61, H2, H21 | no hardware float (S2, C3, C61 also lack PWM or serial ports) | - |
| Avoid | ESP32 PSRAM modules bought for speed | PSRAM cannot hold code on the classic | fine if only extra heap is wanted |
| Avoid | S3 octal or flash at 120 MHz double-edge; S31 PSRAM at 250 MHz; any XIP at IDF's default 40 MHz PSRAM clock | experimental or beyond the module rating; 40 MHz halves the loop rate [M] | - |

## Documents to request

These would turn [?] and several [E] figures into verified ones (vendor PDFs are not downloaded by script):

- Espressif **ESP32-S31 Series Datasheet** and **ESP32-S31 Technical Reference Manual**: CoreMark per MHz, cache
  geometry (IDF's Kconfig says 16 KB instruction cache, its ROM header 32 KB), peripheral pin assignment.
- Espressif **ESP32 Technical Reference Manual** and **ESP32 Series Datasheet**: cache associativity and line size,
  CoreMark per MHz.
- Espressif **ESP32-S3 Series Datasheet**: CoreMark per MHz; PSRAM clock rating of the FH4R2.
- Espressif **ESP32-P4 Series Datasheet** and **Technical Reference Manual**: L1-to-L2 miss cost, CoreMark, in-package
  PSRAM options.
- AP Memory **APS6408L** (octal) and **APS256XXN** (hex) PSRAM datasheets: read latency, to confirm the clocks-per-line
  counts in section 2.
