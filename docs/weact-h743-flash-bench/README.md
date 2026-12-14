# WeAct H743: internal vs QSPI vs mixed flash benchmark

Can ArduPilot firmware bigger than the STM32H743's 2 MB of internal flash run from external QSPI flash and
still hold Copter's 400 Hz loop?

**Yes, on the bench with simulated sensors.** A 2.34 MB Copter running entirely from QSPI held 400.0 Hz through
ten flight modes, at 43% CPU load. It has not been flown with real sensors.

All measurements predate the rebase onto master of 2026-12-13; only the builds were repeated after it.

## Results: 2.34 MB from QSPI

480 MHz CPU, QSPI at 120 MHz, logging to SD card, real EKF3 on simulated sensors, all MAVLink streams at 10 Hz.
418 of the options in `Tools/scripts/build_options.py` are compiled in, plus the OSD fonts and stock Lua scripts
(0.45 MB, stored but not started). One flight on 2026-12-13:

| Phase | Loop rate (Hz) | Long loops | Longest loop (µs) | CPU load, mean / max (%) |
|---|---|---|---|---|
| On the ground | 400.0 | 0 of 24,000 | 2,638 | 36.3 / 38.6 |
| Takeoff (first 20 s) | 400.0 | 1 of 8,000 | 3,019 | 41.6 / 81.1 |
| Guided | 400.0 | 0 of 16,000 | 2,796 | 41.8 / 43.3 |
| Loiter | 400.0 | 0 of 12,000 | 2,797 | 51.4 / 53.4 |
| AltHold | 400.0 | 0 of 12,000 | 2,726 | 42.4 / 45.2 |
| PosHold | 400.0 | 0 of 12,000 | 2,732 | 44.1 / 45.6 |
| Circle | 400.0 | 0 of 12,000 | 2,783 | 45.5 / 47.5 |
| Stabilize | 400.0 | 0 of 12,000 | 2,699 | 38.4 / 39.8 |
| Auto | 400.0 | 0 of 16,000 | 2,713 | 49.3 / 51.1 |
| SmartRTL | 400.0 | 0 of 16,000 | 2,748 | 45.2 / 48.8 |
| RTL | 400.0 | 0 of 20,000 | 2,751 | 33.9 / 35.5 |
| Land | 400.0 | 0 of 12,000 | 2,657 | 37.5 / 39.2 |

CPU load is the scheduler's own figure: it leaves out the simulator and reads 100% whenever the loop runs more
than 5% slow. CPU idle below comes from sampling the program counter over SWD and includes everything.

### Which code runs from RAM matters, not the image size

Same 2.34 MB image except where noted. Long loops are for takeoff / the rest of the flight:

| Code in RAM | Modes | CPU load in flight | CPU idle | Long loops |
|---|---|---|---|---|
| Hand-picked | 4 | 49.1% | 31.0% | 5 / 0 |
| Whole files by profile, also in ITCM and DTCM | 4 | 33.2% | 50.2% | 0 / 0 |
| Same method, whole build at `-O2` (2.60 MB) | 4 | 38.8% | 44.0% | 0 / 0 |
| Single functions by profile (447 lines) | 10 | 21.2% | 64.0% | 0 / 0 |
| **Whole files in AXI (in the repo)** | 10 | **43.1%** | **34.3%** | **1 / 0** |

The repo uses plain whole-file lines on purpose. Single functions cost about 22 points less CPU load, but the list
is long and a renamed function silently falls back to QSPI.

### Other layouts

Guided only, 480 MHz, with the smaller feature set of `SimOnHW.inc`:

| Layout | Loop rate (Hz) | Long loops | CPU load | CPU idle |
|---|---|---|---|---|
| Internal | 400.0 | 0 | 16.3% | 68.7% |
| Mixed | 400.0 | 0 | 21.4% | 62.8% |
| QSPI only, stock RAM list, 400 MHz (2026-12-08) | 293.4 | 37,991 | 100% | not measured |

In the mixed layout only the code moved to QSPI slows down: GCS sending took 147 µs per call instead of 20. Flight
code stays in internal flash and runs at the same speed.

### What isn't proven

- **No real sensors.** Real IMU, baro and GPS drivers add work; the simulator's physics, which a real aircraft
  doesn't have, takes some away. Most of the extra options are compiled in but idle, and scripting was off.
- **No RC receiver.** RC and CRSF telemetry are in AXI, but nothing on the bench used them.
- **One flight** of the list in the repo, on one board. The files were picked from the same kind of flight.
- **RAM is tight with every option on.** After landing, the AXI heap had 1.3 KB free and the main SRAM 0.1 KB;
  135 KB was free in DTCM, SRAM3 and SRAM4.
- **Other boards were only built.** SPRacingH7, YJUAV_A6SE, DevEBoxH7v2 and RADIX2HD share the linker script. Free
  space in the AXI code area: 6.2, 21.6, 41.1 and 54.8 KB (WeActH743-extf 31.7 KB).
- **Fast rate thread** (`FSTRATE_ENABLE 1`): ran at 800-825 Hz with an earlier list but once backed off to 412 Hz.
  Not repeated with the list in the repo.
- **Mixed layout over 2 MB:** builds (2.33 MB), but its flight was stopped early.

## RAM map (QSPI-only layout)

| Memory | Size | Use |
|---|---|---|
| ITCM | 64 KB | Interrupts, ChibiOS, maths |
| DTCM | 128 KB | 64 KB heap; 64 KB for vectors and tables (about 10 KB used) |
| AXI SRAM | 512 KB | 384 KB for code and the main stacks; 128 KB heap, which the SD card needs for DMA |
| SRAM1+2 | 256 KB | Variables, rest is heap |
| SRAM3, SRAM4 | 32 + 64 KB | Heap |

The files copied to RAM at boot are listed in `hwdef/common/common_extf_h750.ld`:

- To move a file, add a line such as `lib/lib*.a:AP_GPS.*(.text*)` to `.ramfunc` (AXI). If it doesn't fit, the build
  fails with "region `flashram' overflowed".
- Waf doesn't track this file: delete `build/<board>/unpatched/arducopter` after editing it.
- A line that matches nothing gives no warning: check the `.map` file after a rename.

## Boards

WeAct Studio MiniSTM32H7xx V1.2: STM32H743VIT6, 25 MHz crystal, 8 MB W25Q64JV QSPI flash, microSD. Copter runs on
ArduPilot's simulated sensors (`SimOnHW.inc`). The definitions are a test setup, not meant for upstream.

| Board | Layout | Copter size |
|---|---|---|
| `WeActH743` | Internal flash only | 1,284,184 B |
| `WeActH743-mixf` | GCS, OSD, calibration, ROMFS and boot-only code on QSPI | 1,200,496 B + 101,748 B on QSPI |
| `WeActH743-extf` | All code on QSPI, declared as an STM32H750 (same die) for its RAM map | 1,522,912 B on QSPI |

- **480 MHz needs chip revision V.**
- **`-extf` runs on the clocks its bootloader set:** after a clock or QSPI change, flash the new bootloader too.
- **Feature sets differ.** `-extf` has the full set of a real H750 board, the other two what `SimOnHW.inc` leaves.
- Settings and missions are kept on the SD card, so parameter changes and Auto missions need a card.

## Build and flash

```sh
./waf configure --board WeActH743-extf --bootloader && ./waf clean && ./waf bootloader   # also WeActH743
./waf configure --board WeActH743-extf && ./waf copter                                   # also WeActH743, -mixf
```

`-mixf` uses the `WeActH743` bootloader. For the image over 2 MB, configure with every option on:

```sh
python3 docs/weact-h743-flash-bench/every_option.py > every-option.hwdef
./waf configure --board WeActH743-extf --extra-hwdef=every-option.hwdef && ./waf copter
```

1. Write the bootloader over SWD, or hold BOOT0 while plugging in USB and use `port=usb1` without `mode` and `-rst`:
   `STM32_Programmer_CLI -c port=SWD mode=UR -e all -w build/WeActH743-extf/bin/AP_Bootloader.bin 0x08000000 -v -rst`
2. Replug without BOOT0, then upload the app, QSPI part included:
   `Tools/scripts/uploader.py --port /dev/cu.usbmodemXXXX build/WeActH743-extf/bin/arducopter.apj`

## Measure

```sh
uv run --no-project --with pyserial --with "pymavlink>=2.4.50" python \
    Tools/scripts/flash_layout_bench.py --label LABEL --port /dev/cu.usbmodemXXXX
```

It records the `PERF:` messages, CPU load and logging health per phase, and downloads the task, thread and memory
reports, to `flash-bench-results/LABEL/`. The results above came from earlier, longer versions of this script; the
ten-mode session is the same. At 100% CPU the downloads time out.
