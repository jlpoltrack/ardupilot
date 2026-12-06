# ArduPilot hook points for a new MCU family

`H` = `libraries/AP_HAL_ChibiOS/hwdef`. Line numbers as of upstream `372f21f6f5`. The lists below are the survey; what Phase 3 did with each hook is under [Phase 3 status](#phase-3-status-2026-12-05).

## `H/scripts/chibios_hwdef.py`

`MCU <series> <type>` loads `STM32<type>.py` by name (`:152-161`). Series checks to extend:

- `:168` F1 pin types; `:179` I2C DMA exclusion; `:763, 797` FDCAN (`STM32H7`/`STM32G4`; N6 added in Phase 5).
- `:836-886` `get_flash_pages_sizes()` raises for unknown series. No internal flash: on an MCU with `RAM_IMAGE`, `FLASH_SIZE_KB` is the app slot (at most the RAM image size; Phase 4, below).
- `:960-963` SDMMC; `:1109` HW RNG.
- `:1274-1322` CPU flags; only `ARM_MATH_CM4/CM7`.
- `:1456-1560` linker script generation: external flash base hard-coded 0x90000000 (`:1468`, `:1219` `APP_START_ADDRESS`); Nucleo is 0x70000000. `:1504` rejects more than 32 MB (24-bit addressing). Done in Phase 4 (MCU-file keys, below).
- `:1665-1728` WSPI tables know `QUADSPI*`/`OCTOSPI*` only (`af_labels` `:33`, regex `:43`, `:1678, 1704, 1713, 2572-2575`): add `XSPI*`. Done in Phase 4.
- `:2678-2685, 2847, 3238` other H7-specific lists.

## New `H/scripts/STM32N657xx.py`

Model on `STM32H730xx.py` (external-flash-only). Holds: `build` (STARTUP_MK, PLATFORM_MK), `mcu` (`RAM_MAP`, `RAM_MAP_EXTERNAL_FLASH`, `RAM_MAP_BOOTLOADER`, `INSTRUCTION_RAM`/`FLASH_RAM`/`DATA_RAM`, `EXPECTED_CLOCK(S)`, `CORTEX`, `CPU_FLAGS`, `DEFINES`, `LINKER_CONFIG`, `UDID_START`), `pincount` (ports A-H, N-Q), `DMA_Map = None`, `AltFunction_map` (from DS14791 section 4), `ADC1_map`/`ADC2_map`. Check the generator copes with ports beyond K (`af_parse_cubemx.py` accepts A-K only).

## `Tools/ardupilotwaf/`

- `chibios.py:604-625` globs `hwdef/common/CrashCatcher_armv7m_asm.S`; `:904-912` DSP libs M4/M7 only (cortex-m55 scalar and Helium added in Phase 6); `:829` USB debug H7 only; `:189-480` external-flash image split and signing (reusable).
- `boards.py:1252-1330`: flags come from the hwdef; boards need no registration.

## `H/common/`

- `mcuconf.h:50-68`: add `stm32n6_mcuconf.h`.
- `board.c`: `:174-182` GPIO reset skipped with external flash; `:240` clock init skipped when `HAL_XIP_ENABLED`; `:251-271` MPU (v7 macros).
- `chibios_board.mk:109-116`: hard-coded ARMv7-M `port.mk`.
- `chconf.h`, `halconf.h:433-485` (cache and memory classes).
- `stm32_util.c`, `stm32_util.h:108`, `flash.c` (internal flash only: exclude or stub), `watchdog.c:10-47`, `malloc.c`, `bouncebuffer.c`, `hrt.c`, `usbcfg*.c`.
- Linker scripts `common*.ld`.

## Libraries

`AP_HAL/AP_HAL_Boards.h:330-334`, `AP_HAL/board/chibios.h:163, 197-232`, and in `AP_HAL_ChibiOS/`: `Storage.h`, `system.cpp`, `Util.cpp`, `SPIDevice.cpp`, `GPIO.cpp`, `AnalogIn.cpp`, `CANFDIface.cpp`, `I2CDevice.cpp`, `UARTDriver.cpp`, `WSPIDevice.cpp` (`:42-93` QUADSPI/OCTOSPI only), `HAL_ChibiOS_Class.cpp`, `sdcard.cpp`, `USB_MSD.cpp`.

## Phase 3 status (2026-12-05)

Hooks the copter build for `Nucleo-N657X0-Q` uses. Everything is keyed on the MCU file or on `STM32N6`, so other boards generate and build as before.

- MCU file keys read by the generator and makefiles:
  - `build['CHIBIOS_PORT_MK']`: kernel port makefile; `chibios_board.mk` falls back to ARMv7-M when it is not set.
  - `mcu['RAM_IMAGE']` (address, size in KB): the RAM the image is loaded into and runs from. `get_ram_image()` returns it for application builds (and `RAM_IMAGE_BOOTLOADER` for bootloaders, Phase 4); `write_ldscript()` then writes a `ramimage` region in place of `flash`, and `FLASH_LOAD_ADDRESS` is the start of `RAM_IMAGE` in both.
  - `mcu['LINKER_CONFIG']`: `common_n657_ram.ld` (vectors, code, constants and `.data` initialisers in `ramimage`; stacks aligned to 32; `.dma3` with `__dma3_base__`). Bootloader: `common_n657_bl.ld`, the same without the ITCM code (Phase 4).
  - `mcu['CPU_FLAGS']`: a `-mcpu=<cortex>+<ext>` flag becomes the makefile's `MCU` (here `cortex-m55+nomve`); `chibios_common.mk` leaves `-mfpu` out for cortex-m55.
  - `mcu['DEFINES']`: `HAL_NO_FLASH_SUPPORT` (empties `flash.c`) and the ALT port options (`PORT_USE_FPU_FAST_SWITCHING 1`, `PORT_MPU_INITIALIZE FALSE`, `PORT_ENABLE_THREAD_PSPLIM FALSE`).
- Memory (2026-12-05): hwdef key `TCM_SIZE_KB <itcm> <dtcm>`; when the MCU file has `tcm_split()`, `get_mcu_config()` takes `RAM_MAP*`, `INSTRUCTION_RAM`, `DATA_RAM` and `CM55TCMCR_SIZE` from it. A RAM image with `INSTRUCTION_RAM` gets `instram`/`dataram`/`dma3ram` linker regions (`DMA3_RAM` key), `CRT0_AREAS_NUMBER 2`, `__RAMFUNC__`/`__FASTRAMFUNC__`, `PORT_IRQ_ATTRIBUTES` and `HAL_CM55TCMCR_SIZE`. `board.c` (`STM32N6`): TCM check and MPU setup first in `__early_init`. `malloc.c` and `bouncebuffer.c` take the H7 cache paths. waf `chibios.py`: `HAL_DISABLE_DCACHE` for `--debug` N6 builds.
- Generator: `STM32_DMA3_REQUIRED` instead of `STM32_DMA_REQUIRED` for series `STM32N6`. No `ARM_MATH_CM55`: nothing reads the `ARM_MATH_CM*` defines.
- `H/common/`: `mcuconf.h` includes `stm32n6_mcuconf.h`; `board.c` sets up ports N-Q and enables GPIO clocks on AHB4; `watchdog.c` reads the reset cause from `RCC->RSR`; `stm32_util.c/.h` count N6 as a GPIOv2 family.
- Libraries: `GPIO.cpp/.h` and `UARTDriver.cpp` count N6 in the GPIOv2 and USARTv3 family lists (pin mode save and restore, inversion and swap options).
- ChibiOS: `STM32_SYS_CK` and `STM32_CORE_CK` in the N6 `hal_lld.h` (both the CPU clock); `SystemCoreClock` as initialized data, for `sysperf.c`.
- Crash dump was switched off in the board hwdef until 2026-12-05 (CrashCatcher's assembly was ARMv7-M); now it goes to the NOR ([below](#phase-4-status-crash-dumps-flashbin-i2c-es_8-mcu-monitoring-2026-12-05)). The gyro FFT was off too until Phase 6.
- Gyro FFT (Phase 6, 2026-12-05, builds only; README Phase 6):
  - `libraries/AP_GyroFFT/CMSIS_5/lib/libarm_cortexM55lfdp_nomve_math.a`: CMSIS_5 5.6.0 DSP sources (the release of the existing headers and of Arm's M4/M7 libraries) built for `-mcpu=cortex-m55+nomve -mfloat-abi=hard` by `Tools/scripts/build_cmsis_dsp_lib.py` (fetches the pinned tag, Arm's GCC project options, reproducible; rerun it with `--workdir <scratch folder> cortexM55lfdp_nomve` after changing a flag). The CMSIS_5 README records where each library comes from.
  - waf `chibios.py`: `DSP_LIBS['cortex-m55']` copies it to `libDSP.a`, as for M4/M7; with `DSP_HELIUM` the Helium library instead (below).
  - Nucleo hwdef: `HAL_GYROFFT_ENABLED 0` removed, so the default (program size limit above 1024 KB) turns it on. `AP_HAL_ChibiOS/DSP.cpp` unchanged: the 5.6.0 scalar internals it calls are in the library with the signatures it declares.
  - FFT limits: `|| defined(STM32N6)` next to `STM32H7` gives the N6 the H7 values: window up to 512, default 64, overlap 0.75 (`AP_GyroFFT.cpp:38-50, 220`; the `#if 0` delay estimate at `:655` left alone) and the 512/1024 tables of the scalar path (`DSP.cpp`). Still keyed on `STM32H7`: `HAL_HNF_MAX_FILTERS` 30 rather than 78 (`AP_HAL_Boards.h:330-342`; harmonic notch, not FFT).
- Gyro FFT on Helium (Phase 6, 2026-12-05, builds and QEMU; README Phase 6):
  - `libraries/AP_GyroFFT/CMSIS-DSP`: CMSIS-DSP v1.18.0 for `-mcpu=cortex-m55 -DARM_MATH_MVEF`, patched to expose `stage_rfft_f32` and `arm_bitreversal_32_mve` (`Tools/scripts/build_cmsis_dsp_lib.py`, target `cortexM55lfdp_mve`).
  - `AP_HAL_ChibiOS/DSP_Helium.{h,cpp}`: `ChibiOS::HeliumRFFT` holds the v1.18.0 instance as 12 words (size and alignment checked by `static_assert`) and runs the three FFT steps; `DSP.h` picks it for `_fft_instance` with `HAL_DSP_HELIUM`, and `DSP.cpp`'s constructor and steps 2-4 call it. The source includes `hwdef.h` and its own header only, and stops with `#error` if built without MVE.
  - Generator (`chibios_hwdef.py`, cortex-m55 branch, app builds only): `env DSP_HELIUM` from `HAL_DSP_HELIUM` (default 1), and `#define HAL_DSP_HELIUM 1` under `#ifndef` in `hwdef.h` (after the hwdef's own defines).
  - waf: `ap_library.py` `AP_LIB_SOURCE_EXTRA_CXXFLAGS` (`"<library>/<file>"` to extra flags, appended to that source's task env, each task's env being its own derived copy); `chibios.py` sets it for `AP_HAL_ChibiOS/DSP_Helium.cpp` (`-mcpu=cortex-m55`, then the CMSIS-DSP include folder ahead of CMSIS_5's) and links the Helium library.
  - ChibiOS (`2555d6f2d`): the ALT port zeroes VPR in a new thread's frame (core-m55.md).
- SPI and I2C (2026-12-05, details in peripherals.md):
  - `SPIDevice.cpp`: v2 API path under `HAL_LLD_SELECT_SPI_V2` (set by the ChibiOS N6 platform only): CFG1/CFG2 as H7, `data_cb`/`error_cb`, waits through `spi_wait_S()` = `spiSynchronizeS()`, and aborts on any non-OK result. v1 platforms compile to the same code.
  - `I2CDevice.cpp`: `HAL_I2C_N6_100/400_TIMINGR` (64 MHz kernel clock, build check), N6 branches in the bus and device constructors, SMBus via CR1.
  - `chibios_hwdef.py`: `STM32N6xx/` in `mcu_uses_I2Cv4()`; `write_I2C_config` uses `STM32_I2C_I2Cx_DMA_STREAM` for the shared-DMA lock on N6 (the LLD keeps `_DMA_CHANNEL` to itself under DMA3). The H7/F7 default of no I2C DMA (`:180`) does not apply to N6.
  - `stm32n6_mcuconf.h`: kernel clock selection, IRQ and DMA priorities, unused buses off, I2C DMA switch.
- RTC backup registers, board ID, ADC and RNG (2026-12-05, details in peripherals.md):
  - `stm32_util.c`: `get/set_rtc_backup()` use `TAMP->BKPxR` on N6, after setting `RCC_APB4ENR1.RTCAPBEN`; writes also set `PWR_DBPCR.DBP`. `AP_FASTBOOT_ENABLED 0` removed from the MCU file.
  - `board.c`: `stm32n6_rng_init()` in `__late_init` (RNG clock, configuration C under CONDRST, HTCR; AN4230's N6 values not used, peripherals.md RNG); other MCUs keep the H7 path. `chibios_hwdef.py`: `HAL_USE_HW_RNG TRUE` for `STM32N6` as for `STM32H7` (the `:1109` hook).
  - `AnalogIn.cpp`: N6 branch for CFGR1 (`ADC_CFGR1_CONT_ENABLED | ADC_CFGR1_RES_12BITS`), and the H7 channel loop (PCSEL, SMPR, SQR) with sample time 1499.5. `stm32n6_mcuconf.h`: ADC kernel clock, ADC1 on when hwdef.h defines `HAL_ANALOG_PINS`, else `HAL_USE_ADC FALSE`. The generator's ADC1 pin parsing needed no change (`ADC1_map` already in `STM32N657xx.py`).
  - `Tools/AP_Bootloader/board_types.txt`: `AP_HW_NUCLEO_N657X0Q 1178`, used by the Nucleo hwdef.
  - `HAL_WITH_MCU_MONITORING` (MCU temperature and VREFINT): done 2026-12-05 ([below](#phase-4-status-crash-dumps-flashbin-i2c-es_8-mcu-monitoring-2026-12-05)).
- USB and FDCAN (2026-12-05, details in peripherals.md):
  - `chibios_hwdef.py`: new hwdef keyword `USB_OTG1 1` (`setup_usb_otg1_without_pins()`, called in `run()` before the mass-storage setup). The N6 OTG1 pins are the PHY's own, not GPIOs, so there are no `OTG1_DM/DP` pin lines; the keyword adds an empty `OTG1` entry to `bytype`, which is all the USB code reads (`'OTG1' in self.bytype` for the `STM32_USB_USE_OTG1`/`HAL_USE_USB` defines and mass storage, `have_type_prefix('OTG')` for the USB IDs, `SERIAL_ORDER OTG1` for SDU1). Only an MCU file with `USB_OTG1_DEDICATED_PINS` accepts it. USB mass storage stays off (F4/F7/H7 only).
  - `chibios_hwdef.py` FDCAN hooks (`:785`, `:819`): N6 takes the `FDCAN` base prefix and the H7 default `HAL_CANFD_SUPPORTED 4`.
  - `STM32N657xx.py`: `FDCANx_RX/TX` alternate functions renamed `CANx_RX/TX` (the labels hwdef.dat uses, as H7/G4 files do); `('STM32_FDCANCLK', 80000000)` in `EXPECTED_CLOCKS`, checked by `system.cpp`.
  - `CANFDIface.cpp`, `CANIface.h`, `CanIface.cpp`: `STM32N6XX` in the FDCAN/bxCAN selection, `STM32N6` with H7 for message RAM and RXESC, an N6 RCC branch, `MESSAGE_RAM_END_ADDR` relative to `SRAMCAN_BASE`, `FDCAN_ILS_BOE` from the N6 name `FDCAN_ILS_BOL`.
  - `stm32n6_mcuconf.h`: IC19 and FDCANSEL, USB section (OTG1 from hwdef.h).
- SDMMC (2026-12-05, details in peripherals.md, SDMMC):
  - `chibios_hwdef.py`: the DMA peripheral list leaves SDMMC out for `STM32N6` as for `STM32H7` (internal IDMA; the `:960-963` hook, now near `:2922`). `HAL_USE_SDC`, `STM32_SDC_USE_SDMMC2`, `HAL_USE_FATFS` and `USE_FATFS=yes` come from the generic SDMMC/SDMMC2 path, unchanged. Left as they are: `supported_sdc` for crash dump on SD (H7, F7, L4; N6 dumps to the NOR instead) and the USB mass storage `supported_mcu` list (F4, F7, H7).
  - `sdcard.cpp`: N6 takes the H7 branch (AXI SRAM bounce buffer, `AP_FATFS_MAX_IO_SIZE` then `MIN`). `malloc.c`: `malloc_axi_sram` uses flag 4 on N6; `mem_is_dma_safe` on N6 accepts filesystem buffers only in flag-4 regions with 32-byte aligned address and size (other N6 DMA unchanged). `Util.cpp`: `MEM_FILESYSTEM` from AXI SRAM on N6. `bouncebuffer.c` already had N6 in its H7 cache paths. `CrashDump_SD.cpp` needs nothing: it builds only with `AP_CRASHDUMP_FATFS_ENABLED`, off on N6.
  - `stm32n6_mcuconf.h`: `STM32_IRQ_SDMMC1/2_PRIORITY` (needed by every N6 build: the platform's ISR file includes the SDMMC handlers), SDC timeouts and options as H7, `STM32_SDC_MAX_CLOCK` 50 MHz.
  - Board hwdef: SDMMC2 pins plus `FATFS_HAL_DEVICE SDCD2` and `HAL_OS_FATFS_IO 1`, as H7 SDMMC2 boards.
- XSPI (Phase 4, 2026-12-05, builds only; driver and device details in peripherals.md, XSPI):
  - `AP_HAL/board/chibios.h`: `HAL_USE_XSPI` from `STM32_WSPI_USE_XSPI1/2/3`. `AP_HAL/WSPIDevice.h`: the OCTOSPI CCR masks serve XSPI too, `CFG_SIOO` 0 (no SIOO on the XSPI).
  - `WSPIDevice.cpp`: `is_busy` reads `xspi->SR & XSPI_SR_BUSY`; `acquire_bus` writes DCR1 = `HAL_XSPI_MTYP` (default Macronix) | DEVSIZE | CSHT | mode; `WSPIDEV_MODE3` fails to compile on XSPI; clock checks against `STM32_XSPIxCLK`; no DMA bounce buffer for XSPI (CPU FIFO transfers).
  - `chibios_hwdef.py`: `XSPIM` in `af_labels` and `XSPIn` pin types (an `XSPIM_Pn_*` pin must be on `XSPIn`: direct mode); `XSPIDEV` lines as `QSPIDEV`/`OSPIDEV`, refusing mode 3; `STM32_WSPI_USE_XSPIn` from the pins; `HAL_XSPIn_CLK`; no `HAL_XIP_ENABLED` for XSPI. The per-device clock define used the bus and speed left over from the device loop, wrong with two devices on different buses; now each device writes its own (same output for one device). The bus list is deduplicated and sorted, so device bus indexes match it. MCU-file keys `EXT_FLASH_BASE` (default 0x90000000; N6 0x70000000) and `EXT_FLASH_MAX_MB` (default 32; N6 64) replace the hard-coded base and size check. An app hwdef with a WSPI device sets the waf env `WITH_FLASHIFACE`, and `ardupilotwaf.py` then adds `AP_FlashIface` to the vehicle libraries (bootloaders keep their `EXT_FLASH_SIZE_MB` rule).
  - `stm32n6_mcuconf.h`: IC3 / 24, `STM32_XSPI2SEL` IC3, XSPI2 prescaler from `HAL_XSPI2_CLK`, XSPI IRQ priorities 10.
  - Neutral for other boards: the generator output (hwdef.h, ldscript, waf env) of 28 board and 11 bootloader configs, including every QSPI/OSPI board, is byte-identical before and after; CubeOrange and MatekH743 copter text/data/bss identical.
  - For the bootloader (J5): its EXTF program path writes the first `RESERVE_LEAD_WORDS` as 0xFF and programs them again at the end, and its program chunks need not be 16-byte aligned. On the MX25UM either programs a 16-byte ECC chunk twice and turns its ECC off until erased. The N6 bootloader does not use that path: its `flash_func_*` take whole aligned chunks, skip 0xFF chunks and refuse a second program of a chunk (boot.md, Boot flow).

## Bootloader (`Tools/AP_Bootloader/`)

- `support.cpp` MCU descriptors and silicon revisions by IDCODE (ES_6: N6 IDCODE reads wrong, so N6 takes the ROM's revision word, J5); `mcu_n6.h` added in J4.
- `board_types.txt`: `AP_HW_NUCLEO_N657X0Q 1178` (done in Phase 5; new IDs must be in 1001-7199, `check_branch_conventions.py`).
- `bl_protocol.cpp:259-262, 285-286, 346`: external-flash start, `BOOT_FROM_EXT_FLASH`, jump.
- On N6 the ArduPilot bootloader is itself the FSBL (header, loaded to 0x34180400 by the ROM).

### Phase 4 status: bootloader build (J4, 2026-12-05)

Builds only; the boot logic followed in J5 (below). Every key is new or read only when the MCU file sets it, so other boards generate the same files (39 configs byte-identical, below).

- `STM32N657xx.py`: `RAM_IMAGE_BOOTLOADER` (0x34180400, 255 KB), `LINKER_CONFIG_BOOTLOADER` (`common_n657_bl.ld`), `BOOTLOADER_FSBL_HEADER`, and `RAM_MAP_BOOTLOADER` from `tcm_split()` (memory-security.md, Bootloader RAM map).
- `chibios_hwdef.py`:
  - `get_ram_image()` returns `RAM_IMAGE_BOOTLOADER` for bootloaders, so the ldscript has `ramimage` there; bootloaders get no `instram` region and `CRT0_AREAS_NUMBER` 1.
  - `FLASH_LOAD_ADDRESS` is the app's `RAM_IMAGE` start in app and bootloader builds; with `FLASH_BOOTLOADER_LOAD_KB 0` and `APP_START_OFFSET_KB 0` the bootloader's `APP_START_ADDRESS` and `AP_CheckFirmware` look at 0x34200000. `FLASH_SIZE_KB` (`BOARD_FLASH_SIZE`) is the app slot and must not exceed `RAM_IMAGE` (configure error).
  - The bootloader's heap and kernel options follow its RAM image size (255 KB), not `FLASH_BOOTLOADER_LOAD_KB` (0): heap, semaphores and memcore on, as for bootloaders with 128 KB or more of flash.
  - `copy_common_linkerscript()` takes `LINKER_CONFIG_BOOTLOADER` for bootloaders when set (else `common.ld`).
  - waf env: `BOOTLOADER_FSBL_HEADER` (bootloaders), `RAM_IMAGE_BUILD` (any build linked into a RAM image).
- `Tools/ardupilotwaf/chibios.py`: task `fsbl_header` (module `stm32n6_fsbl.py`) turns `unpatched/AP_Bootloader.bin` into `bin/AP_Bootloader.bin` with the ROM header; no intel hex for `RAM_IMAGE_BUILD`. `Tools/scripts/build_bootloaders.py`: no `_bl.hex` for an image starting with `STM2`, and refuses to sign one.
- Nucleo: `hwdef-bl.dat` (USB OTG1, USART1, LEDs PG0/PG8, XSPI2 pins and `mx25um`, `TCM_SIZE_KB 64 128`, `FLASH_SIZE_KB 2048`); the app's `FLASH_SIZE_KB` placeholder 128 became 2048, the app slot (see README Phase 4 for what that switches on).
- `Tools/AP_Bootloader`: `mcu_n6.h`; `support.cpp` and `bl_protocol.cpp` N6 stubs marked `TODO(N6 J5)` (replaced in J5, below).

### Phase 4 status: bootloader boot flow (J5, 2026-12-05)

Builds only; the flow and the choices behind it in boot.md (Boot flow). Changes outside N6-only code are guarded by `STM32N6` or `HAL_BOOTLOADER_BUILD`, and the H7 binaries checked stay byte-identical.

- `H/common/board.c`: `stm32n6_tcm_split_ok()` (now global) and, in bootloaders, `stm32n6_tcm_apply()`, `stm32n6_xspi_handover()` and the `stm32n6_boot_ccipr6` capture in `__early_init`, MPU first; apps keep `stm32n6_tcm_check()`.
- `H/common/stm32_util.{c,h}`: `stm32n6_restore_clock_muxes()` (ES_28; RTCSEL to LSI with LSI running, the rest to 0) and the macro `stm32_before_software_reset()` (empty except on N6), called in `Scheduler::reboot` in place of a blank line.
- `Tools/AP_Bootloader/support.cpp`: the NOR app slot behind `flash_func_*`, `stm32n6_load_app()`, `stm32n6_stop_peripherals()`, `get_mcu_id()` from the ROM's revision word; `mcu_n6.h` revisions by cut.
- `Tools/AP_Bootloader/bl_protocol.cpp`: the generic `jump_to_app()`/`do_jump()` serve N6 with an N6 arm (copy and TCM check first, peripherals stopped, interrupts off before the APB clocks, MPU, stack limits, NVIC, CONTROL); `PROTO_CHIP_FULL_ERASE` on for N6; an `#error` if `BOOT_DELAY_ADDRESS` is ever defined for N6 (`PROTO_SET_DELAY` writes a single word).
- `Tools/scripts/uploader.py`: `ERASE_TIMEOUT` by board ID, 70 s for the Nucleo (1178), 20 s for all others as before.
- `Tools/AP_Bootloader/AP_Bootloader.cpp`: the app copy after `flash_init()`, the TCM refusal before `try_boot`.
- `Tools/AP_Bootloader/wscript`: `AP_FlashIface` also for bootloaders with `BOOTLOADER_FSBL_HEADER`.
- Nucleo `hwdef.dat` and `hwdef-bl.dat`: `AP_CHECK_FIRMWARE_ENABLED 1` (generator output changes only there).

### Phase 4 status: parameter storage in the NOR (J6, 2026-12-05)

Builds only; design, choices, size limit and endurance in boot.md (Parameter storage in the NOR). No generator change: the backend is selected by plain hwdef defines, so other boards generate the same files; the H7 binaries checked stay identical.

- `AP_HAL_ChibiOS/Storage.{h,cpp}`: `StorageBackend::ExtFlash` under `HAL_WITH_EXTFLASH_STORAGE` (default 0), with `HAL_EXTFLASH_STORAGE_OFFSET` and `HAL_EXTFLASH_STORAGE_SECTOR_BLOCKS` (default 1); `AP_FlashStorage` over `AP_FlashIface_MX25UM`, build-time checks of region and size. The shared paths reuse the internal-flash code through `_flash_type` (a `constexpr` that is `Flash` on other boards) and keep every line above the last `WITH_SEMAPHORE`, so `__LINE__` values on H7 stay the same.
- `AP_FlashStorage.h`: `STM32N6` takes the H7 record type (32-byte write-once records).
- `AP_FlashStorage/examples/FlashTest`: with the H7 type, each 16-byte chunk programmed once per erase as the NOR requires. Its `TEST PASSED` goes to the SITL console, not stdout. J6 had moved it to 64 KB sectors and kept random writes off the last partial 30-byte block; after the review both went: the failure at re-init was the last-block defect, now fixed (below), not the sector size.
- `AP_FlashStorage.cpp` (review fix, upstream candidate): `write()` and `load_sector()` handle a last block that reaches past the end of storage (boot.md, Parameter storage in the NOR). FlashTest passes in SITL over the whole range with upstream's 32 KB sectors, the loop cut to 200000 writes. Changes the code of every board that links `AP_FlashStorage` (internal-flash boards such as MatekH743).
- `AP_HAL_ChibiOS/Storage.{h,cpp}` (review fixes): the sector check counts the reserve once (it is the space for the rewrite); at most three re-inits per boot after write failures, then writes stop with a console line and an internal error (`flow_of_control`). Both under `HAL_WITH_EXTFLASH_STORAGE`, below the last `WITH_SEMAPHORE`.
- `AP_HAL/AP_HAL_Boards.h`: `HAL_USE_XSPI` defaults to 0. `WSPIDevice.h` tests it since J2/J3, and `-Wundef` broke every SITL build on the branch.
- Nucleo `hwdef.dat`: `HAL_USE_EMPTY_STORAGE` gone; `HAL_WITH_EXTFLASH_STORAGE 1`, `HAL_EXTFLASH_STORAGE_OFFSET 0x300000`, `HAL_STORAGE_SIZE 16384`, `STORAGE_THD_WA_SIZE 2048`; after the review 32768 with `HAL_EXTFLASH_STORAGE_SECTOR_BLOCKS 2` (owner, 2026-12-05). `HAL_NO_FLASH_SUPPORT` (MCU file) and `AP_BOOTLOADER_FLASHING_ENABLED 0` stay.

### Phase 4 status: crash dumps, flash.bin, I2C ES_8, MCU monitoring (2026-12-05)

Builds and QEMU only. Design in boot.md (Crash dumps in the NOR), core-m55.md (CrashCatcher on ARMv8-M) and peripherals.md (I2C, MCU temperature and VREFINT). Other boards: generator output identical for 29 boards and 12 bootloaders apart from the Nucleo. Built with `--consistent-builds`:
- The CubeOrange and MatekH743 bootloaders are byte-identical.
- CubeOrange, CubeOrangePlus and MatekH743 copter keep every symbol's name, type, size and address, and text, data and bss.
- In those three apps one byte differs: the `__LINE__` that `CrashCatcher_DumpStart` passes to `save_fault_watchdog()` (120 becomes 133), because the NOR hooks add lines above it in `CrashDump.cpp`.
- After the review fixes (same day) the three apps and two bootloaders are byte-identical to the builds before them.

Nucleo copter: text 1446460 (+4484, the review fixes +404), data 2128, no new warnings.

- `@SYS/flash.bin` (`AP_Filesystem_Sys.cpp`): on N6 it serves the running RAM image, `__firmware_crc_start__` (0x34200000) to `__firmware_crc_end__` (`common_n657_ram.ld`), which are the bytes of the app `.bin`. Other MCUs keep 0x08000000 and `HAL_PROGRAM_SIZE_LIMIT_KB`.
- I2C ES_8: ChibiOS I2Cv4 `STM32_I2C_HAS_SPURIOUS_BERR`, TRUE in the N6 registry. No ArduPilot change.
- MCU monitoring:
  - `STM32N657xx.py` sets `HAL_WITH_MCU_MONITORING 1`.
  - The generator appends VREFINT (ADC1 channel 17, pin 254) on N6 instead of H7's ADC3 pair.
  - `AnalogIn.h` gives `HAL_MCU_MONITOR_ADC3`, so ADC3 stays H7-only.
  - `AnalogIn.cpp` has the N6 VREFINT_CAL fuse reload, the DTS and the 1.8 V formula under `STM32N6`; the H7 path is unchanged apart from the ADC index named `MCU_MONITOR_ADC_INDEX` (2).
- CrashCatcher: `CrashCatcher.h`, `CrashCatcher.cpp` and `hwdef/common/CrashCatcher_armv7m_asm.S` gain an ARMv8-M branch (core-m55.md). Every addition is under `CRASH_CATCHER_ARMV8M`.
- NOR backend:
  - `CrashDump_nor.cpp` is new. `CrashDump.{h,cpp}` get `AP_CRASHDUMP_NOR_ENABLED` branches (default 0), and the NOR backend excludes the SD and flash backends.
  - `Storage.cpp` attaches the NOR (the dump header is read there, at boot) and runs the upkeep when no line is dirty.
  - `Util.cpp`: `last_crash_dump_size` comes from the NOR, so AP_Arming's `ARMING_CRSDP_IGN` check reports the dump unchanged.
  - `CrashDump_nor.cpp` reads `ARMING_CRSDP_IGN` by name (`AP_Param::get`) once after system initialisation, and sends a GCS warning, as `Util.cpp` already uses AP_Param and GCS. The firmware identity is the app descriptor's `image_crc1`/`image_crc2`, through a weak reference (examples have no descriptor).
  - `AP_Filesystem_Sys.{h,cpp}` list `crash_dump.bin` with the NOR backend too (`SYS_CRASHDUMP_NOR`), give its size in `stat()` and stream it in `read()`.
- Polled XSPI for the fault handler:
  - ChibiOS `XSPIv1` gets `wspi_lld_polled_exchange` (no interrupts or OS calls, bounded loops, aborts a busy transfer, restores the idle CR).
  - `WSPIDevice::transfer_polled` (under `HAL_USE_XSPI`).
  - `AP_FlashIface_MX25UM::fault_program`: page program without the bus lock or sleeping. In fault mode `wait_ready` has a DWT CYCCNT deadline (`STM32_SYS_CK`) and pats the watchdog. Shared program body in `program_unlocked`.
  - `AP_FlashIface_MX25UM::start_erase_offset(offset, size, erasing, failed)`: an overload whose E_FAIL goes to the caller's flag, not to `last_erase_failed()` (storage's).
- Generator: with `AP_CRASHDUMP_NOR_ENABLED` in the hwdef (app builds, not AP_Periph or the bootloader), `AP_CRASHDUMP_ENABLED` also counts the NOR backend, and waf gets `ENABLE_CRASHDUMP_NOR`. Without it the output is unchanged. waf `chibios.py`: `ENABLE_CRASHDUMP` includes `ENABLE_CRASHDUMP_NOR`, so the handler's assembly is built.
- Nucleo `hwdef.dat`:
  - `AP_CRASHDUMP_ENABLED 0` is gone.
  - It now has `AP_CRASHDUMP_FLASH_ENABLED 0`, `AP_CRASHDUMP_NOR_ENABLED 1`, `HAL_CRASHDUMP_NOR_OFFSET 0x3DD0000` and `HAL_CRASHDUMP_NOR_SIZE 0x230000`.
- ES_28: `stm32_before_software_reset()` is called before `NVIC_SystemReset()` in `CrashDump.cpp`, `USB_Debug.cpp` (three places), and the bootloader's `can.cpp` and `network.cpp`. It is an empty macro on other MCUs.
- QEMU test: `Tools/qemu_crashcatcher_m55` (README there).

## How H7 external-flash boards work

- H750 boards (`SPRacingH7`): `EXT_FLASH_SIZE_MB`, `EXT_FLASH_RESERVE_START_KB`; bootloader drives the flash with `QSPIDEV` + `AP_FlashIface_JEDEC`, then `start_xip_mode()`; the app runs from 0x90000000 + reserve, declares the QSPI pins so GPIO init leaves them alone, and skips clock re-init.
- `AP_FlashIface_JEDEC` parses SFDP; whether it handles the MX25UM51245G in octal DTR is untested (ST's BSP uses vendor commands). The N6 uses `AP_FlashIface_MX25UM` instead (fixed 1-line commands, Phase 4); JEDEC is unchanged.
- No internal flash for parameters: `HAL_USE_EMPTY_STORAGE` + `HAL_STORAGE_SIZE` for bring-up, then a block in external flash (the N6 does this since J6, above).

## Minimal first hwdef (sketch, once ChibiOS supports N6)

```
MCU STM32N6xx STM32N657xx
APJ_BOARD_ID AP_HW_NUCLEO_N657X0Q
OSCILLATOR_HZ 48000000
FLASH_SIZE_KB 2048
FLASH_RESERVE_START_KB 0
define HAL_USE_EMPTY_STORAGE 1
define HAL_STORAGE_SIZE 16384
PG10 LED_RED OUTPUT HIGH
PE5 USART1_TX USART1
PE6 USART1_RX USART1
SERIAL_ORDER USART1
PA13 JTMS-SWDIO SWD
PA14 JTCK-SWCLK SWD
```
