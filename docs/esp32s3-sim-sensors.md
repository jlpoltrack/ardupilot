# ESP32-S3 simulation on hardware: real sensor drivers against simulated devices

Each section covers one sensor path where a real ArduPilot driver runs on the ESP32-S3 against a bus-level
simulated device, instead of the shortcut SITL backend.

## I2C barometer

Board `esp32s3simbaro` (= `esp32s3fullpsram` plus the items below). The real MS5611 driver
(`AP_Baro_MS5611` / `AP_Baro_MS56XX`) talks over a simulated I2C bus to the SITL chip model
`libraries/SITL/SIM_MS5611`, so the driver's CPU cost and its I2C callback timing can be measured in flight.

### Design

- New hwdef line `ESP32_I2CBUS_SIM <sitl_bus> <internal>` (only for `env SIM_ENABLED 1` boards). It adds an
  entry to the normal I2C bus table, so it gets an ArduPilot bus number by declaration order like any
  `ESP32_I2CBUS`, but has no peripheral and no pins.
- `ESP32::I2CDevice::transfer()` on such a bus builds the same one- or two-message write/read that
  `AP_HAL_SITL::I2CDevice` builds and hands it to `AP::sitl()->i2c_ioctl()` (`SITL::I2C`, which hosts the chip
  models of `libraries/SITL/SIM_I2C.cpp`). Retries as on SITL (1 + `set_retries()` attempts).
- Everything else is the normal ESP32 path: the bus semaphore, and `register_periodic_callback()` on the
  per-bus `DeviceBus` thread (`APM_I2C:0`, `Scheduler::I2C_PRIORITY`). The driver's 100 Hz `_timer()` runs
  where it would on a real board.
- `SITL::I2C::update()` is already stepped from the main loop (`AP_Scheduler::loop()` -> `SIMState::update()` ->
  `Aircraft::update_dynamics` -> `i2c_sim.update()`), but nothing steps it during setup, where the driver probes
  (reset, 4 ms wait, PROM read) and `AP_Baro::calibrate()` waits for samples. So the MS5XXX model now also
  advances its state machine on every access and timestamps commands at receipt (a real chip keeps its own
  time). On SITL this only removes the physics-step granularity from conversion timing.
- The shortcut backend is compiled out: `AP_SIM_BARO_ENABLED 0` (with it on, `AP_Baro::init()` adds
  `AP_Baro_SITL` instances and returns before the hwdef probe list). `AP_SIM_MS5611_ENABLED 1` (the default is
  SITL-only). `BARO MS5611 I2C:0:0x77` probes the model; bus 0 is `ESP32_I2CBUS_SIM 2 true` because
  `SIM_I2C.cpp` hosts the MS5611 at SITL bus 2, address 0x77.
- `HAL_BARO_ALLOW_INIT_NO_BARO` is undefined on this board, so a failed probe stops boot with a config error
  instead of flying without a baro.

### Files changed

| File | Change |
|---|---|
| `libraries/AP_HAL_ESP32/hwdef/scripts/esp32_hwdef.py` | `ESP32_I2CBUS_SIM` line, written into `HAL_ESP32_I2C_BUSES` with `.sim=true, .sim_bus=N` |
| `libraries/AP_HAL_ESP32/I2CDevice.h/.cpp` | `sim`/`sim_bus` in `I2CBusDesc`/`I2CBus` (under `AP_SIM_ENABLED`); sim bus skips IDF bus setup; `_transfer_sim()` |
| `libraries/SITL/SIM_MS5XXX.h/.cpp` | `update()` body moved to `advance(now_us)`; `rdwr()` calls it before and after the command; COLD counts from boot |
| `libraries/AP_HAL_ESP32/hwdef/esp32s3simbaro/` | new board (copy of `esp32s3fullpsram`) |

### Parameters

None new. Relevant existing ones: `BARO_PROBE_EXT` stays 0 and `BARO_EXT_BUS` -1 (only the hwdef probe runs);
`SIM_BARO_*` no longer affect the baro (the model uses `SIM_TEMP_BRD_OFF` via `temp_board_offset`, and its own
noise: +-2 m uniform on altitude per conversion, from `SIM_MS5611.cpp`). After boot `BARO1_DEVID` is 751361
(0x0B7701: devtype `DEVTYPE_BARO_MS5611` 0x0B, address 0x77, I2C bus 0). The default `SIM_TEMP_BRD_OFF` 20
puts the model above 20 C, so its double-precision low-temperature branch does not run.

### Expected boot messages

- IDF console (UART0, not MAVLink): `MS5611 found on bus 0 address 0x77` (printf in `AP_Baro_MS56XX::_init`).
- MAVLink: `Calibrating barometer`, then `Barometer 1 calibration complete`.
- Failure modes: `Config error: Baro: unable to initialise driver` (probe failed: model not answering, wrong bus
  or address); `Baro: unable to calibrate` (no samples: model not advancing); IDF console
  `Command (0x..) received while not running` (driver read before a conversion finished in the model).

### How to check it works

1. Build: `Tools/scripts/esp32_idf6_build.sh esp32s3simbaro copter` (compiled; not yet run on hardware).
2. After boot, `BARO1_DEVID` is 751361 and `SCALED_PRESSURE` shows about 1013 hPa minus home altitude, moving
   with the simulated altitude in flight.
3. Task list / profile: a FreeRTOS task `APM_I2C:0` exists; in a PC profile the driver is
   `AP_Baro_MS56XX::_timer`, `ESP32::I2CDevice::_transfer_sim` and the model `SITL::MS5XXX::*` /
   `SITL::MS5611::*` (model cost lands partly on the I2C thread, partly in the main loop's sim step; subtract
   it when quoting the driver's cost).
4. The log's `BARO` messages show `Alt` following the simulated altitude, with noise from the model's +-2 m
   (averaged by the driver over the samples between reads).

### Not modelled

- Wire time: a transfer returns at once; a real 400 kHz transfer (read ADC: about 6 bytes, 150 us) blocks the
  bus thread, and the IDF `i2c_master` driver's own CPU cost (interrupts, queue) is not paid.
- Bus errors, NACKs, clock stretching.

## GPS and CRSF over a virtual UART

Board `esp32s3simserial` (= `esp32s3fullpsram` plus the items below). The real u-blox driver (`AP_GPS_UBLOX`,
`GPS1_TYPE 2`) and the real CRSF RC parser (`AP_RCProtocol_CRSF` via `SERIALn_PROTOCOL 23`, with `AP_CRSF_Telem`
telemetry back) read byte streams from the SITL device models `SITL::GPS` (UBLOX backend, `SIM_GPS_UBLOX`) and
`SITL::CRSF`, instead of the `AP_GPS_SITL` shortcut (which copied simulator state into the GPS state at 5 Hz).
Built (BUILD OK, 2026-11-27); not yet run on hardware.

### Design

- `ESP32::SimUARTDriver` (`libraries/AP_HAL_ESP32/SimUARTDriver.*`): one generic `AP_HAL::UARTDriver` backed by a
  `SITL::SerialDevice`, used for both devices. The hwdef chooses the SERIALn index of each
  (`HAL_ESP32_SIM_SERIAL_GPS`, `HAL_ESP32_SIM_SERIAL_CRSF`); `HAL_ESP32_Class.cpp` puts the virtual UART in that
  slot of the serial table (`ESP32_SERIAL_DRIVER(n, drv)`; without those defines it is the plain driver).
- Byte movement: the ESP32 UART thread (`APM_UART`, 1 kHz, core 1) calls `_timer_tick()`, which moves bytes both
  ways at the port's line rate (baud/10 bytes per second; an idle line banks no time, at most 20 ms banked for a
  late thread). Each device has a wire baud (GPS 230400, CRSF 416666): while the port is at another baud the bytes
  are lost in both directions, as on a real line, so `AP_GPS` and `AP_RCProtocol` autobaud as they would on
  hardware. The parsers read from the port buffers in their normal context: the GPS driver in the main loop
  (`AP_GPS::update`), the CRSF parser in the RC input thread (`APM_RCIN`, `AP_RCProtocol::check_added_uart`).
  `receive_time_constraint_us()` is implemented as in `ESP32::UARTDriver`.
- The device model is created on the port's first `begin()` and registered with `SIMState` (`set_gps0()`; new
  `set_crsf()`), so `SIMState::update()` steps it in the main loop's simulator step, as `AP_HAL_SITL` does. The
  model's cost (UBX packet building and its UBX configuration parser, CRSF frame building) therefore lands in the
  main loop with the rest of the simulator.
- GPS: `SIM_GPS1_TYPE 1` (UBLOX), `SIM_GPS1_UBXMDL 4` (NEO-M8N SPG 3.01: the model implements the UBX
  configuration protocol, so the driver's full configuration sequence runs, and outputs only the messages it was
  configured to), `SIM_GPS1_HZ 10` (the model's output rate; it does not follow CFG-RATE), `GPS1_RATE_MS 100`.
  The model has flash; its saved configuration goes to `AP::FS()`, which this board does not have, so it is kept
  in RAM only and the driver reconfigures it on every boot.
- CRSF: `SIM_CRSF` only sent three VTX/battery frames every 400 ms and no RC. It now takes `CRSF(bool send_rc)`;
  with `true` (this board only; SITL's `sim:crsf` is unchanged) it also sends RC_CHANNELS_PACKED (16 channels,
  11 bit) at 150 Hz and LINK_STATISTICS at 10 Hz (-50 dBm, LQ 100 %, rf_mode 2 = CRSF 150 Hz). Channels are
  fixed: 1, 2, 4 at 1500 us, 3 (throttle) and 5-16 at 1000 us. Its telemetry from the autopilot is read and
  discarded. Also fixed: the VTX write loop spun forever if a write returned -1, and its read buffer stopped
  accepting bytes after 63 (never emptied).
- RC input before this board: there was none (no RC protocol source; `esp32_bench.py` force-arms GUIDED with
  `FS_THR_ENABLE 0`). With CRSF the copter now has valid RC; throttle 1000 us is below `RC3_MIN` (1100) and above
  `FS_THR_VALUE` (975), so it reads as zero throttle, no failsafe. `FLTMODE_CH 0` stops the RC mode switch from
  setting a mode at the first RC frame, so the bench script's GUIDED stays. The bench script needs no change.

### Files changed

| File | Change |
|---|---|
| `libraries/AP_HAL_ESP32/SimUARTDriver.h/.cpp` | new: virtual UART to a `SITL::SerialDevice` |
| `libraries/AP_HAL_ESP32/HAL_ESP32_Class.cpp` | `#if HAL_ESP32_SIM_SERIAL_ENABLED` block after the serial drivers; serial 1-9 in the HAL constructor go through `ESP32_SERIAL_DRIVER()` |
| `libraries/AP_HAL/SIMState.h` | `set_crsf()` next to `set_gps0()` |
| `libraries/SITL/SIM_CRSF.h/.cpp` | optional RC channel and link statistics frames; two bug fixes above |
| `libraries/AP_HAL_ESP32/hwdef/esp32s3simserial/` | new board (copy of `esp32s3fullpsram`); `AP_SIM_CRSF_ENABLED 1` (default is SITL-only), `HAL_ESP32_SIM_SERIAL_GPS 3`, `HAL_ESP32_SIM_SERIAL_CRSF 4` |

### Parameters (`defaults.parm`)

`GPS1_TYPE 2` (was 100, the shortcut), `GPS1_RATE_MS 100`, `SERIAL3_PROTOCOL 5`, `SIM_GPS1_TYPE 1`,
`SIM_GPS1_UBXMDL 4`, `SIM_GPS1_HZ 10`, `SERIAL4_PROTOCOL 23`, `RC_PROTOCOLS 1` (all, the default, so CRSF is
found by the normal search), `FLTMODE_CH 0`. `AHRS_EKF_TYPE 10` is kept, so control still uses simulator attitude;
EKF3 fuses the real driver's GPS in flight. No new parameters.

### Expected boot messages (MAVLink STATUSTEXT)

- `GPS 1: detected u-blox` (after the autobaud reaches 230400; `AP_GPS` probes 9600, 115200, 4800, 19200, 38400,
  57600 first, 1.2 s each, so about 7-10 s after boot).
- `u-blox 1 HW: ... SW: ...` (from the model's MON-VER answer). If configuration does not finish:
  `GPS 1: u-blox <item> configuration 0x..` repeating.
- `RCInput: decoding CRSF (Bytes)` (severity DEBUG; some GCS hide it). `AP_RCProtocol` tries 115200 (twice),
  100000, 200000 when FastSBUS is built, then 416666, 1 s each, so this appears within about 5 s of the RC thread
  starting.
- Shortcut no longer used: no `GPS 1: detected SITL`.

### How to check it works

1. Build: `Tools/scripts/esp32_idf6_build.sh esp32s3simserial copter`. The ELF has `ESP32::SimUARTDriver::_timer_tick`,
   `AP_GPS_UBLOX::_parse_gps`, `AP_RCProtocol_CRSF::_process_byte`, `AP_CRSF_Telem::get_telem_data`,
   `SITL::CRSF::send_rc_channels`, `SITL::GPS_UBlox::publish`.
2. After boot: the messages above; `GPS_RAW_INT` fix type 3 (or the model's `SIM_GPS1_FIXTYPE`) at 10 Hz with
   10 satellites; `RC_CHANNELS` with 16 channels, ch3 1000, others 1500/1000, RSSI 255; `GPS1_TYPE` reads 2.
3. In the log: `GPS` messages at 10 Hz following the simulated position (with the model's 100 ms lag); `RCIN`
   steady.
4. Profile (`esp32_jtag.py profile`): parser cost in `AP_GPS_UBLOX::read` / `_parse_gps` (main loop),
   `AP_RCProtocol_CRSF::*`, `AP_RCProtocol::check_added_uart`, `AP_CRSF_Telem::*` (RC thread, core 1). Subtract
   the model (`SITL::GPS*`, `SITL::GPS_UBlox::*`, `SITL::CRSF::*`, main loop) and the virtual UART
   (`SimUARTDriver::_timer_tick`, UART thread) when quoting the parsers' cost. The parsers are not in
   `iram_functions.txt` (it is the `esp32s3fullpsram` list), so they run from PSRAM at first.

### Not modelled

- The IDF UART driver's cost (RX interrupts, FIFO reads, `uart_read_bytes`), which a real port pays and the
  virtual one does not; the virtual UART's own copy is cheap in comparison.
- Line noise, framing errors, parity (the port's parity and stop-bit settings are ignored; only the baud rate
  gates bytes), RX inversion (`AP_RCProtocol` also tries inverted 115200; ignored here).
- CRSF baud negotiation (the model never asks for a higher rate) and stick movement (channels are constant).

## SPI IMU

Boards `esp32s3simimu` (one IMU), `esp32s3simimu2same` (two IMUs on one simulated SPI bus) and
`esp32s3simimu2diff` (two IMUs on two simulated SPI buses), all `esp32s3fullpsram` plus the items below. The
real `AP_InertialSensor_Invensensev3` driver probes, configures and reads the FIFO of a simulated ICM-42688-P over
a simulated SPI bus, instead of the `AP_InertialSensor_SITL` shortcut, so its CPU cost (register setup, 1 kHz FIFO
reads, parsing, filtering, notch/FFT input) is paid in flight.

### Design

- New hwdef define `HAL_ESP32_SIM_SPI_DEVICES {"name", bus, cs}, ...` (only with `AP_SIM_ENABLED`). With it,
  `HAL_ESP32_Class.cpp` uses `ESP32::SimSPIDeviceManager` (new `SimSPIDevice.h/.cpp`) for `hal.spi` instead of
  the peripheral `ESP32::SPIDeviceManager`. `transfer()` / `transfer_fullduplex()` build the same one- or
  two-message `spi_ioc_transfer` list as `AP_HAL_SITL/SPIDevice.cpp` and call `AP::sitl()->spi_ioctl(bus, cs)`,
  which dispatches to the chip models in `libraries/SITL/SIM_SPI.cpp`.
- Bus threads behave as on the real ESP32 HAL: one `SimSPIBus` (a `DeviceBus`, like `ESP32::SPIBus`) per bus
  number, shared by every device on that bus. Each bus has one semaphore and, on the first
  `register_periodic_callback()`, one FreeRTOS task `APM_SPI:<bus>`: `xTaskCreate` (no core affinity, so the
  scheduler may run it on either core), priority `Scheduler::SPI_PRIORITY` (24), stack `Scheduler::DEVICE_SS`
  (4 KB). The same bus serialises its devices' callbacks on one thread; separate buses run in parallel.
  `adjust_periodic_callback()` is passed through, so the driver keeps its FIFO-synchronous timing.
- New chip model `SITL::InvensenseV3_SPI` (`libraries/SITL/SIM_Invensense_v3_SPI.h/.cpp`). The existing
  `SIM_Invensense_v3` is an I2C model with no register banks, a 4-record FIFO filled per physics step, and
  asserts register values (e.g. `GYRO_CONFIG0` 0x05) that the driver's 1 kHz setup does not write, so it would
  panic. The new model reuses its register names and adds what the driver does over SPI: read flag 0x80 and
  address auto-increment (not at `FIFO_DATA`), `REG_BANK_SEL` banks 0-4, reset values (WHOAMI 0x47,
  `INTF_CONFIG1` 0x91), FIFO flush via `SIGNAL_PATH_RESET`, count in records or bytes and endianness per
  `INTF_CONFIG0`, 16-byte records (header 0x68) or 20-byte hi-res records (header 0x78).
- FIFO timing is the chip's own: records accrue at the ODR set in `GYRO_CONFIG0` (1 kHz with the driver's
  defaults) from `AP_HAL::micros64()` while `PWR_MGMT0`, `FIFO_CONFIG` and `FIFO_CONFIG1` enable it, up to the
  2 kB FIFO (128 or 102 records, then held full). It needs no `update()` call. Record contents are the
  simulator's body-frame specific force and rates (`sitl->state.xAccel..`, `rollRate..`), latched once per
  SPI transaction and scaled by the configured full-scale; temperature fixed at 30 C.
- The shortcut is compiled out with `AP_SIM_INS_ENABLED 0` (otherwise `detect_backends()` adds
  `AP_InertialSensor_SITL` and returns before the hwdef probe list). `AP_SIM_INVENSENSEV3_SPI_ENABLED 1`
  (with `_BUS`/`_CS`) places the model in `SIM_SPI.cpp`; `AP_SIM_INVENSENSEV3_SPI2_ENABLED 1` (with
  `_SPI2_BUS`/`_SPI2_CS`) adds a second instance. The model defaults to off, so SITL is unchanged.
- Variants (all chips ICM-42688-P):

| Board | SIM SPI devices | Bus threads |
|---|---|---|
| `esp32s3simimu` | `icm42688` bus 0 cs 0 | `APM_SPI:0` |
| `esp32s3simimu2same` | `icm42688` bus 0 cs 0, `icm42688_2` bus 0 cs 1 | `APM_SPI:0` runs both drivers' `read_fifo()` |
| `esp32s3simimu2diff` | `icm42688` bus 0 cs 0, `icm42688_2` bus 1 cs 0 | `APM_SPI:0` and `APM_SPI:1`, one driver each |

### Files changed

| File | Change |
|---|---|
| `libraries/AP_HAL_ESP32/SimSPIDevice.h/.cpp` | new: `SimSPIBus`, `SimSPIDevice`, `SimSPIDeviceManager` |
| `libraries/AP_HAL_ESP32/HAL_ESP32_Class.cpp` | one `#if AP_SIM_ENABLED && defined(HAL_ESP32_SIM_SPI_DEVICES)` branch selecting `SimSPIDeviceManager` |
| `libraries/SITL/SIM_Invensense_v3_SPI.h/.cpp` | new: ICM-42688-P SPI model |
| `libraries/SITL/SIM_SPI.cpp` | includes the model; up to two instances in the device table under their defines |
| `libraries/AP_HAL_ESP32/hwdef/esp32s3simimu{,2same,2diff}/` | new boards (copies of `esp32s3fullpsram`; `defaults.parm` adds the INS IDs) |

### Parameters

- `INS_ACC_ID` / `INS_GYR_ID` 3407874 (0x340002: devtype `DEVTYPE_INS_ICM42688` 0x34, SPI, bus 0, cs 0); second
  IMU `INS_ACC2_ID` / `INS_GYR2_ID` 3408130 (bus 0 cs 1, `2same`) or 3407882 (bus 1 cs 0, `2diff`). They are in
  `defaults.parm`, which only applies to a fresh parameter store: on a board that kept parameters from a
  shortcut-IMU build, set them by hand (or do a simple accel cal), otherwise pre-arm reports that the accels need
  calibration.
- Rate: defaults give 1 kHz ODR and backend rate (`INS_GYRO_RATE` 0). `INS_FAST_SAMPLE` (default 1) only raises it
  with `INS_GYRO_RATE` 1-3 (2/4/8 kHz, which the model supports). `INS_HIGHRES_SMPL` selects 20-bit records
  (supported). `SCHED_LOOP_RATE 400` as before.
- `SIM_IMU_COUNT`, `SIM_ACC*`/`SIM_GYR*` noise, bias and vibration parameters no longer affect the IMU (they
  belonged to the shortcut backend). Two IMUs give two EKF3 cores with the default `EK3_IMU_MASK` 3 (EKF3 still
  runs with `AHRS_EKF_TYPE 10`); `INS_ENABLE_MASK` default enables both.

### Expected boot messages

- MAVLink banner: `IMU0: normal sampling 1.0kHz/1.0kHz` (and `IMU1: ...` on the two-IMU boards), from
  `AP_InertialSensor_Invensensev3::get_output_banner()`.
- No IMU found falls back to `AP_InertialSensor_NONE` on ESP32 (no config error), so a missing banner and zero
  `RAW_IMU` mean the probe failed (wrong name or bus/cs between `HAL_ESP32_SIM_SPI_DEVICES` and the
  `AP_SIM_INVENSENSEV3_SPI*` defines). `Unhandled spi message: bus=N cs_pin=M` means a device is declared with no
  model at that address.

### How to check it works

1. Build: `Tools/scripts/esp32_idf6_build.sh esp32s3simimu copter` (and `esp32s3simimu2same`,
   `esp32s3simimu2diff`): compiled; not yet run on hardware.
2. After boot: `INS_ACC_ID` 3407874; `RAW_IMU`/`SCALED_IMU` show about -9.8 m/s/s on z at rest and rates
   following the simulated attitude; `INS_GYR_CAL` completes at boot ("calibrating gyros" without errors).
3. Rate: the `IMU` log messages' `GHz`/`AHz` fields (gyro and accel rate) about 1000; `PM`/loop rate stays near
   `SCHED_LOOP_RATE`. Gyro/accel error counts (`IMU.EG`/`EA`, `INS` health) stay 0: non-zero means FIFO resets
   (bad header) or register-check failures.
4. Task list / profile: `APM_SPI:0` (and `APM_SPI:1` on `2diff`); in a PC profile the driver is
   `AP_InertialSensor_Invensensev3::read_fifo` / `accumulate_samples`, the HAL is `ESP32::SimSPIDevice::*`, and
   the model is `SITL::InvensenseV3_SPI::*` and `SITL::SPI::ioctl*` (subtract it when quoting driver cost).

### Not modelled

- Wire time and the IDF `spi_master` driver's own cost: a real 1 kHz FIFO read (about 2-3 records, 33-49 bytes at
  the high-speed clock) blocks the bus thread for tens of microseconds and costs interrupt and queue handling;
  here a transfer returns at once. So bus-sharing contention in `2same` is lower than on hardware.
- Sensor noise, bias, vibration and clipping (data is the simulator's clean state, zero-order held between
  physics steps); the timestamp field is not checked by the driver; die temperature is constant.
- `sitl->state` is written by the main loop and read on the bus thread without a lock (doubles can tear;
  harmless for a sim). Only the registers the driver touches have side effects; other ICM-42xxx variants
  (42670, 456xy) are not modelled.
