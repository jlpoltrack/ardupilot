# DShot and bidirectional DShot on the ESP32-S3

Motor output for the `esp32s3-idf6` branch: DShot150/300/600 (1200 is coded, see gaps), DShot commands, and
bidirectional DShot with eRPM feeding ESC telemetry and the harmonic notch. ESP32-S3 only (N4R2-class: 4 MB flash,
2 MB quad PSRAM), ESP-IDF 6.1.1, Copter.

Status (2026-11-27): compiles (`esp32s3dshot` BUILD OK, classic `esp32barefly` BUILD OK with DShot off).
**Nothing here has run on hardware yet**: no pin has been probed, no ESC connected. The bench test plan is at the end.
The only check beyond compiling is `Tools/scripts/esp32_dshot_gcr_check.py`: a Python port of the reply decoder that
decodes all 4096 telemetry words at each rate with 4 % clock error and edge jitter, 98304 replies, no failures. It
tests the decode logic, not the C++ build or the RMT capture.

## Enabling it on a board

In the board's `hwdef.dat`:

```
ESP32_RCOUT GPIO_NUM_33
ESP32_RCOUT GPIO_NUM_34
ESP32_RCOUT GPIO_NUM_35
ESP32_RCOUT GPIO_NUM_36
define HAL_ESP32_DSHOT_ENABLED 1
define HAL_WITH_BIDIR_DSHOT
```

- `HAL_ESP32_DSHOT_ENABLED` defaults to 0 (`AP_HAL/board/esp32.h`). Setting it also sets
  `HAL_SUPPORT_RCOUT_SERIAL 1`, which is what brings in AP_BLHeli (`SERVO_BLH_*`) and, through it,
  `HAL_WITH_ESC_TELEM` and `AP_RPM_ESC_TELEM_ENABLED` (both derived upstream, nothing to define).
- `HAL_WITH_BIDIR_DSHOT` is optional. It is a defined/undefined macro, as on ChibiOS.
- Compile-time checks (`RCOutput_dshot.cpp`): not an ESP32-S3; `HAL_WITH_BIDIR_DSHOT` together with
  `HAL_ESP32_RCIN`; `HAL_WITH_BIDIR_DSHOT` without `HAL_ESP32_DSHOT_ENABLED`. Each is an `#error` that says what to
  change.
- The reference board is `hwdef/esp32s3dshot` (a copy of `esp32s3fullpsram` plus the lines above).

## Design

Protocol handling (frame, CRC, throttle mapping, command queue, GCR decode, extended telemetry, statistics) is taken
from `AP_HAL_ChibiOS` (`RCOutput.cpp`, `RCOutput_bdshot.cpp`) so that behaviour matches the STM32 boards. What differs
is how bits reach the pin.

### Output: one RMT TX channel per motor

- Each DShot output gets an RMT TX channel at 80 MHz resolution (12.5 ns tick, the APB clock undivided). A frame is
  16 RMT symbols, one per bit, built in a static buffer per channel: no per-frame allocation.
- Bit timing comes from the same ratios ChibiOS uses (`DSHOT_BIT_0_TICKS` / `DSHOT_BIT_1_TICKS` /
  `DSHOT_BIT_WIDTH_TICKS`, switched by `SERVO_DSHOT_ESC`). The bit period is rounded down, so the rate is never below
  nominal:

| Mode | Bit period | T0H | T1H | Frame | Reply bit (bidirectional) |
|---|---|---|---|---|---|
| DShot150 | 533 ticks, 6.6625 us | 2.50 us | 5.00 us | 106.6 us | 427 ticks, 5.34 us |
| DShot300 | 266 ticks, 3.3250 us | 1.25 us | 2.50 us | 53.2 us | 213 ticks, 2.66 us |
| DShot600 | 133 ticks, 1.6625 us | 0.625 us | 1.25 us | 26.6 us | 107 ticks, 1.34 us |
| DShot1200 | 66 ticks, 0.8250 us | 0.3125 us | 0.625 us | 13.2 us | 53 ticks, 0.66 us |

  (T0H/T1H shown for the default 3/8 and 6/8 ratios; BLHeli_S types use 4/11 and 8/11.)
- All frames of a cycle start on the same clock edge: the TX channels are put in an RMT sync manager
  (`rmt_new_sync_manager`). A sync set only starts once every member has a transaction, so an output with nothing to
  send (value 0) transmits one idle-level symbol instead.
- DShot is per output, not per MCPWM group. When an output enters a DShot mode its MCPWM generator is deleted (which
  frees the pin) and it gets it back when it leaves DShot. Outputs that are not DShot, or that got no RMT channel
  (more than four), stay on MCPWM PWM; the fallback is reported on the console and as a GCS warning.
- One bit rate for all DShot outputs: the last `set_output_mode()` wins.

### Who sends: a dedicated thread on core 1

- `APM_DSHOT` (priority 24, 4 KB stack, pinned to core 1) creates and owns every RMT channel, so the RMT interrupts
  are also on core 1. It builds and sends every frame.
- The main loop (core 0) only stores values in `write()` and, in `push()`, sends one task notification. That is the
  whole cost on core 0. `cork()`/`push()` semantics hold: the thread reads all values after the push and the sync
  manager starts the four frames together.
- Rate (`SERVO_DSHOT_RATE`, same arithmetic as ChibiOS, including the 800 Hz floor):
  - 0: a frame every FreeRTOS tick (1 kHz), not tied to the loop.
  - 1: one frame per `push()`; at a 400 Hz loop this becomes 2 (800 Hz) because of the floor.
  - n > 1: the `push()` frame, then n-1 more paced by a one-shot `esp_timer` (ISR dispatch, it only notifies the
    thread).
  - If no push arrives for 4 ms the thread repeats the last values (keep-alive, 250 Hz).
- A frame that would start before the previous one (and its reply) is off the wire is skipped, not queued. Minimum
  spacing: 147 / 94 / 67 us for DShot150/300/600, and 340 / 215 / 152 us when bidirectional.
- Nothing is sent until `hal.scheduler->is_system_initialized()`, as on ChibiOS.
- Configuration changes (`set_output_mode`, `set_bidir_dshot_mask`) are handed to the thread and the caller waits for
  it (up to 2 s), so channels are never touched from two threads.
- Recovery: if a frame has not finished after 3 ms (a sync-set member that never started holds back the others) all
  TX channels are disabled and re-enabled.

### Bidirectional DShot: RMT RX on the same pin

The ESC answers on the same wire about 30 us after the frame, 21 bits GCR at 5/4 of the bit rate, line idle high.

- Signalling is inverted (idle high, `eot_level = 1`) and the CRC is inverted, as the protocol requires.
- Each bidirectional output also gets an RMT RX channel on the same GPIO (IDF 6 allows TX and RX on one pin). The
  internal pull-up is enabled; the pin is push-pull while sending and released (output driver off) while listening.
  RMT has no output-enable signal, so the pin's output enable is switched from the GPIO register.
- Turnaround, in order:
  1. Thread, before the frame: route the RX channel's input to constant 1 (so it cannot see our own frame), enable
     the output driver, arm the receiver (`rmt_receive`) if it is not armed.
  2. Frame goes out.
  3. TX-done interrupt (IRAM, a few register writes): route the RX input to the pin while it is still driven high,
     then turn the output driver off. The frames of a sync set end together, so the first interrupt does this for all
     four lines; the other three interrupts find nothing left to do.
  4. The receiver starts at the ESC's first falling edge and stops after six bit times without an edge. The RX-done
     interrupt only records the symbol count.
  5. Thread, at the start of the next cycle: decode, update statistics and telemetry. No decoding in interrupt
     context.
- Decode: level runs are rounded to reply-bit times, a level change is a GCR 1, 21 bits, 5-to-4 GCR table, 4-bit
  checksum. The RX glitch filter is a quarter of a reply bit.
- eRPM goes to `AP_ESC_Telem` through `update_rpm()` (RPM = eRPM x 200 / `SERVO_BLH_POLES`) with the error rate;
  `get_erpm()`, `get_erpm_error_rate()`, `read_erpm()` and `new_erpm()` are implemented for logging and FFT
  comparison. Extended DShot telemetry (temperature, voltage, current, EDT2 stress/status) is decoded when
  `SERVO_DSHOT_ESC` is 3 or 4.
- Statistics as ChibiOS: clean and error counts per output, reset every 5 s; error rate =
  100 x errors / (1 + errors + clean). Command frames are not answered and are not counted.
- The telemetry backend object is created on first use (`set_bidir_dshot_mask`), not as a base of `RCOutput`: the
  `AP_ESC_Telem_Backend` constructor needs the frontend, which does not exist when the HAL objects are constructed.

### Commands

`send_dshot_command()` and the 8-entry queue follow ChibiOS: a command replaces the throttle frame for its repeat
count with the telemetry bit set, other ESCs get zero throttle meanwhile, and once armed only priority commands are
accepted. `update_channel_masks()` (1 Hz while disarmed) sends 3D-on, reverse and EDT-enable according to
`SERVO_BLH_3DMASK`, `SERVO_BLH_RVMASK` and `SERVO_DSHOT_ESC`. Beeps, LEDs, spin direction and save all go through this
path (any caller of `hal.rcout->send_dshot_command()`); the DShot buzzer itself is not compiled on this HAL
(`HAL_DSHOT_ALARM_ENABLED` is 0 upstream for non-ChibiOS boards).

### SIM-on-hardware boards

The bench boards run the simulator on the chip, and `HAL_ESP32_Class.cpp` then replaces the output driver with a stub
that only feeds the simulator. A DShot board must run the real driver, so on a board with
`HAL_ESP32_DSHOT_ENABLED` the real `ESP32::RCOutput` is used and does what `AP_HAL_ChibiOS` does: every write goes to
the simulated motors, and only outputs in `SIM_OH_MASK` also reach the pins. With `SIM_OH_MASK` 0 (default) the RMT
channels exist but no frame is sent.

## RMT channel budget

The ESP32-S3 has 4 TX and 4 RX channels, 48 symbols of memory each, one clock source per group (80 MHz APB here).

| Use | TX | RX |
|---|---|---|
| DShot, per motor | 1 | 0 |
| Bidirectional DShot, per motor | 1 | 1 |
| RC input on RMT (`HAL_ESP32_RCIN`, RmtSigReader) | 0 | 3 of 4 (128 symbols) |
| RMT-driven LEDs (not present on this branch) | 1 | 0 |

- Four bidirectional motors use everything. RC must then come from a UART (CRSF, SBUS, ...): the build stops with an
  `#error` if `HAL_ESP32_RCIN` is defined.
- Four one-way DShot motors plus `HAL_ESP32_RCIN` fits (the DShot interrupt level then follows RmtSigReader's).
- A fifth and later DShot output falls back to PWM. More than four DShot motors would need a different transport
  (for example one SPI or I2S/LCD parallel bus per group); not planned.

## Pins

`esp32s3dshot` uses GPIO 33, 34, 35, 36 for motors 1-4; GPIO 37 is spare. On quad-PSRAM silicon (FH4R2, N4R2) these
are ordinary GPIOs: not strapping pins, not ADC1 (GPIO 1-10 stay free for sensors), not the USB pins (19/20), not the
console UART, and not the CAN pins of `esp32s3can` (4/5).

Electrical notes for bidirectional use:

- The line is 3.3 V push-pull while sending and pulled up (internal, about 45 k) while listening; the ESC drives the
  reply. ESCs have their own pull-up, so no external part is required.
- A series resistor of 100-330 ohm per line is worth fitting on a first board: if a turnaround interrupt is ever late
  the ESP32 still drives high when the ESC starts to pull low.

## Parameters

| Parameter | Value | Meaning |
|---|---|---|
| `MOT_PWM_TYPE` | 4 / 5 / 6 (7) | DShot150 / 300 / 600 (1200). Reboot after changing. `esp32s3dshot` defaults to 6 |
| `SERVO_DSHOT_RATE` | 0-4 | 0: 1 kHz; n: n frames per loop (never below 800 Hz) |
| `SERVO_DSHOT_ESC` | 0-4 | 0 none (no commands); 1 BLHeli32/AM32/KISS; 2 BLHeli_S/Bluejay; 3 and 4: the same with extended telemetry |
| `SERVO_BLH_BDMASK` | bitmask | outputs that are bidirectional (15 for motors 1-4). Only with `HAL_WITH_BIDIR_DSHOT` |
| `SERVO_BLH_POLES` | 14 | motor poles, eRPM to RPM |
| `SERVO_BLH_MASK` / `SERVO_BLH_AUTO` | bitmask / 0-1 | which outputs AP_BLHeli manages; AUTO 1 takes all motor outputs |
| `SERVO_BLH_OTYPE` | 0, 4-7 | output type for `SERVO_BLH_MASK` outputs that are not motors |
| `SERVO_BLH_3DMASK` / `SERVO_BLH_RVMASK` | bitmask | reversible (3D) / reversed outputs, sent as DShot commands |
| `SERVO_BLH_TRATE` | Hz | serial ESC telemetry request rate (the telemetry bit); 0 if only bidirectional is used |
| `SERVO_BLH_TEST`, `_TMOUT`, `_PORT`, `_DEBUG` | | BLHeli passthrough: **not available** (see gaps) |
| `INS_HNTCH_ENABLE` | 1 | harmonic notch on |
| `INS_HNTCH_MODE` | 3 | track ESC telemetry RPM |
| `INS_HNTCH_OPTS` | 2 | bit 1: one notch per motor (multi-source); add bit 2 (4) to update at loop rate |
| `INS_HNTCH_FREQ` / `_BW` / `_REF` / `_HMNCS` | e.g. 80 / 40 / 1 / 3 | minimum frequency, bandwidth, reference (non-zero), harmonics |
| `SIM_OH_MASK` | 15 | SIM-on-hardware boards only: pass motors 1-4 on to the pins |

Reading the result: `ESC_TELEMETRY_1_TO_4` (RPM, plus temperature/voltage/current with EDT), the `ESC` log message
(RPM and the error rate `Err`), and the boot banner, which shows for example `RCOut: DS600:1-4` (one entry per run of
outputs in the same mode; it does not say whether an output is bidirectional).

## Files changed

| File | Change |
|---|---|
| `libraries/AP_HAL_ESP32/RCOutput_dshot.cpp` | new: everything described above |
| `libraries/AP_HAL_ESP32/RCOutput.h` | DShot overrides of `AP_HAL::RCOutput`, per-output state, thread and decode declarations (all under `HAL_ESP32_DSHOT_ENABLED`) |
| `libraries/AP_HAL_ESP32/RCOutput.cpp` | `set_output_mode()` hands DShot outputs to RMT; `push()` triggers a cycle; DShot outputs skip MCPWM in `write_int()`, `enable_ch()`, `disable_ch()`; under `AP_SIM_ENABLED`, `write()`/`read()` feed the simulator and honour `SIM_OH_MASK` |
| `libraries/AP_HAL/board/esp32.h` | appended: `HAL_ESP32_DSHOT_ENABLED` default 0, and `HAL_SUPPORT_RCOUT_SERIAL 1` when it is on (both overridable) |
| `libraries/AP_HAL_ESP32/HAL_ESP32_Class.cpp` | one condition: the simulator-only output stub is used only when `HAL_ESP32_DSHOT_ENABLED` is 0 |
| `libraries/AP_HAL_ESP32/hwdef/esp32s3dshot/` | new board (hwdef.dat, sdkconfig.defaults, defaults.parm, iram_functions.txt) |
| `Tools/scripts/esp32_dshot_gcr_check.py` | new: model check of the reply decoder (a Python port of the two decode functions) |
| `docs/esp32s3-dshot.md` | this file |

Boards without `HAL_ESP32_DSHOT_ENABLED` compile the same code as before, except the `AP_SIM_ENABLED` lines in
`RCOutput::write()`/`read()`, which are unreachable there (those boards use the stub).

## Static RAM cost

`esp32s3dshot` against `esp32s3fullpsram` (same tree, 2026-11-27, from `build/<board>/esp-idf_build/ardupilot.map`;
per-object figures from `Tools/scripts/esp32_mapdiff.py esp32s3fullpsram esp32s3dshot`). IRAM and DRAM share the
internal SRAM on the S3, so IRAM growth is RAM cost too.

| Section | esp32s3fullpsram | esp32s3dshot | Difference |
|---|---|---|---|
| `.dram0.data` | 16454 | 16954 | +500 |
| `.dram0.bss` | 69176 | 73264 | +4088 |
| `.iram0.text` (IDF and `IRAM_ATTR` code) | 70271 | 78703 | +8432 |
| start of the internal heap (`_heap_low_start`) | 0x3FCD4480 | 0x3FCD7670 | **12784 bytes less heap** |
| `.flash.text` + `.flash.rodata` (runs from PSRAM) | 1202180 | 1274184 | +72004 |

The image (`ardupilot.bin`) grows from 1445616 to 1526480 bytes (+80864), mostly AP_BLHeli, ESC telemetry and the
RMT and MCPWM drivers.

Where it goes:

- `.dram0.bss` +4088: 2968 in the Copter object (AP_BLHeli and the AP_ESC_Telem tables for 16 ESCs, which any ESC
  telemetry source would bring), 660 for the four DShot channel records (frame and reply buffers), 193 + 168 for the
  PWM channel tables and the real `RCOutput` object (the reference board has no outputs at all).
- `.iram0.text` +8432:
  - RMT driver interrupt and encoder code 3.2 KB, this driver's two interrupt callbacks and timer callback 0.24 KB.
  - FreeRTOS notify/queue functions and `esp_timer` 1.2 KB.
  - GDMA and cache-sync code 3.4 KB: the RMT driver links DMA support even though it is not used here. A board with
    SPI sensors already has this code in IRAM, so there it is not an extra cost; the reference board has no SPI.
- Not in the table, allocated at run time from the internal heap (estimate, not measured): the DShot thread stack
  4 KB plus its control block, and roughly 2-3 KB for four TX channels, four RX channels, encoders and queues.
  Measure with `@SYS/memory.txt` / `@SYS/tasks.txt` on the bench and trim the stack to the high-water mark.

So bidirectional DShot on four motors costs about 13 KB of internal RAM statically and an estimated 7 KB more at run
time, against about 47 KB free on `esp32s3fullpsram` (findings doc, section 15). One-way DShot saves the four RX
channels and 0.9 KB of RX interrupt code.

Possible reductions, not applied: `CONFIG_RMT_ENCODER_FUNC_IN_IRAM=n` (about 0.3 KB; the encoder then runs from
PSRAM in the thread), a smaller thread stack after measuring, and dropping `SERVO_BLH_*` passthrough code from
AP_BLHeli (flash only).

## CPU cost

Not measured (no hardware run). Expected, per cycle of four bidirectional frames, all on core 1: four
`rmt_transmit` and four `rmt_receive` calls, four TX-done and four RX-done interrupts, four decodes. Core 0 pays one
task notification per `push()`. To measure on the bench: `@SYS/tasks.txt` for `APM_DSHOT`, and the loop rate / load
figures used in the findings doc, with `SERVO_DSHOT_RATE` 1 and 2 at DShot600.

## Bench test plan

Needs the owner's hardware. Flash `esp32s3dshot`; it is a SIM-on-hardware board, so set `SIM_OH_MASK 15` to get
frames on GPIO 33-36 and arm in the simulator to get non-zero throttle.

### a. Frame timing with the logic analyzer (DSLogic Plus)

Wiring: probes 0-3 on GPIO 33-36, ground to board ground. No ESC connected. Sample at 100 MHz or more for DShot600
(50 MHz is enough for 150/300).

For each of `MOT_PWM_TYPE` 4, 5, 6 (reboot between), with `SERVO_BLH_BDMASK 0`:

1. Bit period, T0H, T1H against the table above (within one sample); idle level low.
2. All four frames start within 100 ns of each other (the sync manager). Without it they would be microseconds apart.
3. Frame rate: `SERVO_DSHOT_RATE` 0 gives 1 kHz; 1 and 2 give 800 Hz at a 400 Hz loop; 3 gives 1200 Hz, evenly
   spaced; no missing frames over 10 s (count them).
4. Decode a few frames by hand or with the analyzer's DShot decoder: disarmed is throttle 0 with a valid CRC; armed
   throttle follows the simulator's motor output (48-2047).
5. Commands: `SERVO_DSHOT_ESC 1` and `SERVO_BLH_RVMASK 1`, disarmed: once a second output 1 carries ten frames with
   value 21 (reverse) and the telemetry bit set, while outputs 2-4 carry throttle 0. (The DShot buzzer is not compiled
   on this HAL: `HAL_DSHOT_ALARM_ENABLED` is 0.)
6. Repeat 1 and 2 with `SERVO_DSHOT_ESC 2` (BLHeli_S ratios 4/11 and 8/11).
7. Then `SERVO_BLH_BDMASK 15`: idle level high, pulses inverted, CRC inverted, and after each frame the line stays
   high (pull-up, nobody answers). The error rate reported in `ESC` log messages goes to 100 %.
8. Optional: DShot1200 (`MOT_PWM_TYPE 7`) timing.

### b. Real ESC and motor, no propeller

One ESC first (BLHeli_32, AM32 or Bluejay), motor without propeller, current-limited supply. Signal to GPIO 33,
grounds joined. `SERVO_BLH_BDMASK 0`, `SERVO_DSHOT_ESC` to match the ESC.

1. Power the ESC after the board: it should play the DShot arming tones, not the "no signal" beep.
2. Arm in the simulator, raise throttle: the motor follows smoothly, no stutter over a few minutes (stutter means
   frames with bad timing or gaps).
3. Disarm: motor stops at once. Unplug USB/power of the board: the ESC stops the motor (signal loss).
4. Commands while disarmed: reverse direction (`SERVO_BLH_RVMASK 1`, reboot, direction flips), 3D
   (`SERVO_BLH_3DMASK`) if the ESC supports it.
5. Repeat at DShot150 and DShot300, then with four ESCs.
6. Scope or analyzer on the line while running: no runt pulses, levels 0 / 3.3 V.

### c. Bidirectional eRPM

Same setup, `SERVO_BLH_BDMASK 15` (or 1 for one ESC), ESC firmware with bidirectional DShot enabled
(Bluejay/BLHeli_32/AM32). Analyzer on the motor line.

1. On the wire: about 30 us after each frame the ESC sends 21 bits at 5/4 of the bit rate. Check that the ESP32 has
   released the line by then (the reply's low level reaches 0 V; a reply that only dips to mid-level means contention,
   that is, a late turnaround).
2. `ESC_TELEMETRY_1_TO_4.rpm` is 0 with the motor stopped and tracks the throttle when spinning; compare with a
   tachometer or the motor's kV x voltage at one point. Wrong by a constant factor means `SERVO_BLH_POLES`.
3. Error rate (`Err` in the `ESC` log message, per instance): a few percent at most is normal on STM32 boards; there
   is no figure for this driver yet. Record it per rate, at idle and at full throttle (motor noise).
4. With `SERVO_DSHOT_ESC 3` or 4 and EDT firmware: temperature, voltage and current appear.
5. `INS_HNTCH_ENABLE 1`, `INS_HNTCH_MODE 3`, `INS_HNTCH_OPTS 2`: the notch centre frequencies in the log (`FTN` / `FTNS`
   messages) follow RPM / 60 and its harmonics.
6. Load: loop rate and core loads with all four bidirectional outputs at `SERVO_DSHOT_RATE` 1 and 2.
7. Disturb it: save parameters and download a log while the motor runs; the error rate should not jump (late
   interrupts would show here).

## Known gaps and risks

- **Untested on hardware.** In particular:
  - Turnaround latency: the output driver is released from the RMT TX-done interrupt. It has to run within about
    25 us of the frame end. It is IRAM and at interrupt level 3 on core 1, but anything that masks interrupts on
    core 1 for longer delays it. This board runs code from PSRAM, so flash writes do not disable the cache; a board
    that executes from flash would additionally need `CONFIG_RMT_TX_ISR_CACHE_SAFE=y`.
  - Receiver start: the design relies on RMT RX starting at the first edge after its input is switched from constant
    1 to the (high) pin with no spurious edge, and on the trailing idle being reported as a zero-length (or over-long)
    last run. Both follow from the driver source and the usual RMT behaviour, neither has been seen on a scope.
  - Sync manager: every member must transmit in every round; the idle-symbol filler and the 3 ms recovery cover the
    cases found by reading the driver, not by test.
- One DShot bit rate for all DShot outputs; at most four DShot outputs (RMT TX channels).
- Bidirectional DShot on four motors excludes `HAL_ESP32_RCIN` (compile-time error).
- No BLHeli passthrough: the `serial_*` output functions are not implemented, so `SERVO_BLH_TEST` and ESC
  configuration through the flight controller do nothing. Configure ESCs with a USB linker.
- DShot1200 is coded and unverified; at 66 ticks per bit the timing error is 1 %.
- A frame requested less than the minimum spacing after the previous one is dropped (the next one carries the newer
  value). With `SERVO_DSHOT_RATE` up to 4 at 400 Hz the spacing is 625 us, so this only happens when loop jitter puts
  a push next to a timer frame.
- Bidirectional and one-way outputs mixed in one build work in code (per-output receiver), not planned for test.
- When an output switches between one-way and bidirectional at run time the first frame after the switch can be
  malformed (idle level changes). ESCs ignore a bad CRC.
- `HAL_DSHOT_ENABLED` is left at its upstream default (1) for every ESP32 board; without
  `HAL_ESP32_DSHOT_ENABLED` the DShot modes still fall through to PWM as before.
- Found on the way, not changed (file owned by other work): `Util.cpp` `safety_switch_state()` casts `hal.rcout` to
  `ESP32::RCOutput` even on SIM-on-hardware boards where it is the stub class. It is correct on DShot boards.
