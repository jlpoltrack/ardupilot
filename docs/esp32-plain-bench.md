# Plain ESP32 (no PSRAM): measured Copter loop rate against the estimates

Bench results for the plan in `docs/esp32s3-idf6-findings.md` ("Plain ESP32 (no PSRAM) estimate") and the
"measurable now" cells of `docs/esp32-family-comparison.md`. Measured 2026-11-27 on branch `esp32s3-idf6`
(uncommitted tree, upstream PRs #35348/#34393/#35304 and the `SimRCOutput` fix applied).
Everything is measured unless tagged **[inferred]**.

## Setup

- Board: plain ESP32 dev board, chip reported by esptool as ESP32-D0WD **revision v1.0** (not the V3 silicon the
  estimate assumed), 40 MHz crystal, 16 MB quad flash (ID c8 4018), no PSRAM. MAVLink on UART0 at 115200 through the
  board's USB-UART bridge. The IDF log on GPIO17 was not wired; it was not needed, all three builds booted.
- Firmware: SIM-on-hardware Copter, `SCHED_LOOP_RATE 400`, `SIM_RATE_HZ 400`, `AHRS_EKF_TYPE 10` with two EKF3 cores
  in the background, quad X, no Wi-Fi. `FS_THR_ENABLE 0` set once; storage partition erased once before run 1.
- Three builds (two new board folders, as the bench plan describes):

| Run | Board | Hot list in RAM | Sub-tick sleep | Code in RAM (`.iram0.text`) |
|---|---|---|---|---|
| 1 | `esp32bareflash` | no | no | 60 KB of 128 KB |
| 2 | `esp32baretick` | yes (259 functions, `SRAM1_REGION_AS_IRAM`) | no | 152 KB of 168 KB |
| 3 | `esp32bare` | yes | yes | 153 KB of 168 KB (14.0 KB spare, as predicted) |

- Method: `Tools/scripts/esp32_bench.py --idle 150 --stress 90 --fly 180` per build, then extra runs because that
  script's stress and flight phases turned out to be disturbed by its own debug setting (see "Bench problems").
  The extra runs are: a flight with no parameter writes before it and `SCHED_DEBUG 2` throughout, a parameter-save
  stress that rewrites an unrelated parameter (`RTL_LOIT_TIME`) every 0.5 s, and task tables fetched in the middle of
  the idle and flight phases. A PERF report covers 4000 loops; "windows" below counts those reports.

## Loop rate: measured against predicted

Predictions are the findings-file values (the family comparison gives the same centres). The docs predicted only the
idle rate; for parameter saves they predicted added jitter, and for flight they have no plain-ESP32 figure.

| Run | Phase | Predicted | Measured | Windows | Shortest / longest loop | Loop sd | Loops over 2.5 ms |
|---|---|---|---|---|---|---|---|
| 1 flash only | idle | about 130 Hz (115-150) | **151-152 Hz** | 10 | 5.58-5.96 / 10.0 ms | 1.06-1.08 ms | all |
| 1 | parameter saves | more jitter | 151 Hz | 3 | 5.58-5.96 / 10.0 ms | 1.07 ms | all |
| 1 | flight | none | **131-132 Hz** | 11 | 5.96-6.59 / 9.0-12.0 ms (one window 20.0) | 0.58-1.18 ms | all |
| 2 + hot list | idle | about 300 Hz (250-333) | **306-315 Hz** | 16 | 2.98-2.99 / 4.98-5.00 ms | 0.41-0.43 ms | 46-53 % |
| 2 | parameter saves | more jitter | no added jitter (see note) | 4 | 3.60-3.98 / 5.0-6.0 ms | 0.17-0.27 ms | all |
| 2 | flight | none | **235-241 Hz** | 6 | 3.97-3.98 / 5.98-6.00 ms | 0.37-0.41 ms | all |
| 3 + sub-tick sleep | idle | about 330 Hz (280-385) | **341-352 Hz** | 17 | 2.55-2.58 / 4.15-4.71 ms | 0.26-0.31 ms | 22-27 % |
| 3 | parameter saves | more jitter | 343-348 Hz | 6 | 2.55-2.56 / 4.16-4.59 ms | 0.27-0.31 ms | 24-26 % |
| 3 | flight | none (S3, same options: 248-268 Hz) | **258-271 Hz** | 22 | 3.10-3.43 / 4.86-5.53 ms | 0.20-0.24 ms | all |

- All three idle predictions hold. Run 1 is at the top of its range (17 % above the centre); runs 2 and 3 are
  3-5 % above their centres.
- The hot list doubles the rate (x2.05 idle, x1.82 in flight). Sub-tick sleep adds 12 % idle and 11 % in flight.
- Flight costs about 1.0 ms per loop on run 1 (6.6 to 7.6 ms) and about 0.9 ms on runs 2 and 3
  (3.2 to 4.2 ms, 2.9 to 3.75 ms). The S3 note in finding 11 says "about 1 ms": same here.
- Run 2 note: its parameter-save run was taken while the copter was still armed and landing (the board is not reset
  when a script reconnects), so its rate (247-249 Hz) compares with flight, not idle. Disarmed run 2 was not repeated.
- Run 1 flight: the 20.0 ms window is the first one of the bench script's flight phase and probably still had
  `SCHED_DEBUG 3` set **[inferred]**; the flight with no stress phase before it had 11.0-12.0 ms longest loops.
- `SYS_STATUS.load` read 100 % in every phase of every run, as expected while the 400 Hz target is never met.

## Per-task time (`@SYS/tasks.txt`, average microseconds per call)

Task statistics reset at every PERF report, so each column is one partial window fetched in the middle of the phase.
The S3 column is finding 11's figure (120 MHz PSRAM XIP, no hot list); its phase is not recorded there, and its
307 us `update_flight_mode` suggests disarmed **[inferred]**.

| Task | S3 | Run 1 idle | Run 1 flight | Run 2 idle | Run 2 flight | Run 3 idle | Run 3 flight |
|---|---|---|---|---|---|---|---|
| `Copter::read_AHRS` | 1702 | 2461 | 2614 | 934 | 1087 | 862 | 1009 |
| share of scheduler time | 61.7 % | 60.3 % | 52.4 % | 50.1 % | 39.7 % | 47.8 % | 38.2 % |
| `Copter::update_flight_mode` | 307 | 484 | 1105 | 192 | 795 | 187 | 737 |
| `Copter::motors_output_main` | 138 | 272 | 348 | 137 | 212 | 143 | 213 |
| `Copter::run_rate_controller_main` | 97 | 167 | 170 | 54 | 60 | 69 | 70 |

- Without the hot list, `read_AHRS` on the plain ESP32 takes 1.45x the S3 figure. With the list it is about half of it.
- In flight the growth is in `update_flight_mode` (GUIDED position control, +0.55 to +0.62 ms), not in the EKF
  (+0.15 ms). Those position-control functions are mostly not in the hot list, which came from a disarmed S3 profile
  **[inferred from the list's origin; the list was not inspected function by function]**.
- `read_AHRS` worst case: 6.4-6.5 ms on run 1, 1.7-2.6 ms on runs 2 and 3.

## Memory

`MEMINFO.freemem` is the largest free internal block (4 KB steps).

| Run | Predicted | After boot | After MAVFTP has been used |
|---|---|---|---|
| 1 | - | 110,592 bytes | 106,496 bytes |
| 2 | - | 86,016 bytes | 81,920 bytes |
| 3 | about 87 KB at most | 81,920 bytes | 73,728-77,824 bytes |

Run 3 is 6-15 % under the prediction. Flight itself did not lower the figure; the first file transfer did.
The 40 KB lent to code by `SRAM1_REGION_AS_IRAM` costs about 25 KB of largest block against run 1.

## Suggested `SCHED_LOOP_RATE`

With the target at 400 Hz the loop saturates, so the flight rate above is the ceiling. Taking 25 % off it:

| Build | Flight ceiling | Suggested | Status |
|---|---|---|---|
| `esp32bare` (run 3) | 258-271 Hz | **200** | flown at 200, see below |
| `esp32baretick` (run 2) | 235-241 Hz | 150 | **[inferred]**, not flown at that rate |
| `esp32bareflash` (run 1) | 131-132 Hz | 100 | **[inferred]**, not flown at that rate |

`esp32bare` flown at `SCHED_LOOP_RATE 200` (same square, 12 windows of 2000 loops): 200 Hz in every window, 1-29 loops
of 2000 late (at most 1.5 %), longest loop 6.0-6.5 ms, sd 0.10-0.20 ms, `SYS_STATUS.load` 58-60 % in flight and
40-42 % disarmed, `read_AHRS` 1147 us average. 250 Hz was not tried: its 4.0 ms period is only 6 % above the 3.75 ms
saturated flight loop, so it would run late often **[inferred]**. These figures include the SIM's own cost and exclude
real sensor drivers, RC input, logging and Wi-Fi, so re-check on a board with sensors.

## Parameter saves do not disturb the loop

The estimate said every flash write stalls both cores and so adds jitter. Not seen at the loop level:

- Rewriting `RTL_LOIT_TIME` every 0.5 s for 60-70 s left rate, longest loop and sd unchanged on runs 1 and 3 (table
  above). A dump of the storage partition before and after confirmed 92 line writes reached flash in the run 3 test.
- ArduPilot's own statistics save (four storage lines every 30 s, also in flight) shows in no PERF window.
- A storage line write is 8 bytes, so the stall is far shorter than a loop **[inferred; the stall itself was not
  timed]**. A sector erase (storage compaction) was not exercised and would be much longer.

## Bench problems found

1. **The script's stress phase measures debug text, not flash writes.** It toggles `SCHED_DEBUG` between 2 and 3.
   At 3 the scheduler prints one "Scheduler overrun" line per slow task with `hal.console->printf`. On a board whose
   SERIAL0 is UART0, `ESP32::UARTDriver::vprintf` sends that to `esp_log_writev`, i.e. the IDF console (UART1 here),
   which blocks at 115200 baud **[mechanism inferred from the code; effect measured]**. Holding `SCHED_DEBUG 3` with
   no other parameter writes: 122 Hz, 22.0 ms longest loop, sd 3.4 ms on run 1; back at 2: 151-152 Hz, 10.0 ms.
   The S3 boards print through the buffered USB path, so their stress numbers are not affected the same way.
2. **The stress phase can leave `SCHED_DEBUG 3` set for the flight phase** (it depends on whether the number of writes
   is odd or even). Run 2's first flight read 164-178 Hz with 16-17 ms longest loops and 3.3-3.6 ms sd; flown again
   with no stress phase first it read 235-241 Hz and 6.0 ms. Only the clean figure is in the table above.
3. **PERF lines longer than 50 characters arrive as two STATUSTEXT messages.** The script reads only the first, so
   `Ex` is truncated (1400 is recorded as 14) and a report would be dropped if the split fell before the `Ex` digits.
   Rate, longest/shortest loop and sd come before the split and are correct.
4. **The task table saved at the end of a run is not a phase average.** It covers only the time since the last PERF
   report, plus the mode change and file transfer that end the run; run 3's held a single sample.
5. **`ARMING_CHECK` no longer exists** in this tree (it is `ARMING_SKIPCHK`); setting it fails silently. The script
   force-arms, so flights work without it.
6. **Opening the port does not reset the board.** A run started straight after a flight begins while the copter is
   still armed and landing. Reset between runs (any esptool command does it).

The script's numbers under those conditions, for the record (`SCHED_DEBUG` toggling 2/3 every 0.5 s):

| Run | Rate | Longest loop | Loop sd |
|---|---|---|---|
| 1 | 127-141 Hz | 21.0-22.0 ms | 2.3-2.7 ms |
| 2 | 284-304 Hz | 14.0-17.0 ms | 0.8-1.3 ms |
| 3 | 308-348 Hz | 13.9-16.4 ms | 1.1-1.4 ms |

Any firmware `printf` to the console from the main thread costs loop time the same way on these boards.

## Other observations

- **The plain ESP32 with the hot list is not slower than the S3 in the findings file.** Finding 11 gives the S3
  (`esp32s3barefast`, PSRAM XIP, hot list, sub-tick sleep, motors live) 318-323 Hz disarmed and 248-268 Hz flying with
  0.6-1.0 ms sd; run 3 here is 341-352 Hz and 258-271 Hz with 0.2 ms sd. The S3 was not re-measured in this session,
  so treat the comparison as indicative. The findings-file estimate of 330 Hz sits beside the S3's 386-391 Hz, which
  predates the `SimRCOutput` fix; against the post-fix S3 figure the plain ESP32 is about 8 % ahead idle.
- **EKF3 changes its primary core about every 6 s in flight** ("EKF3 lane switch") on all three builds: 28-32 times in
  180 s. Not investigated; it may be an artefact of the compass-less SIM setup or of running under the configured rate.
- Takeoff to 18 m took 13.0-13.5 s of wall time on runs 2 and 3 and 20.5 s on run 1 (the SIM clock runs slow in
  proportion to the loop rate).
- The first PERF report after boot shows a 0.42 s longest loop and a meaningless sd; skip it.
- One `esptool read-flash` at 460800 baud failed with corrupt data on this board's bridge; 230400 was reliable.

## Raw data

`/private/tmp/claude-501/-Volumes-512-Projects/53512cbc-3f7c-4940-a3d6-ce2895156d3a/scratchpad/esp32plain/`
(session scratch, not kept): `<board>.json` and `<board>-tasks.txt` from the bench script, `<board>-flydiag.json`,
`<board>-fly-tasks.txt`, `<board>-idle-tasks.txt`, `<board>-stress2.json`, `esp32bareflash-debug3.json`, storage
dumps, and the scratch scripts used for the extra runs.
