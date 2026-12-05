# ArduPilot hook points for a new MCU family

`H` = `libraries/AP_HAL_ChibiOS/hwdef`. Line numbers as of upstream `372f21f6f5`.

## `H/scripts/chibios_hwdef.py`

`MCU <series> <type>` loads `STM32<type>.py` by name (`:152-161`). Series checks to extend:

- `:168` F1 pin types; `:179` I2C DMA exclusion; `:763, 797` FDCAN (`STM32H7`/`STM32G4`).
- `:836-886` `get_flash_pages_sizes()` raises for unknown series. No internal flash: use a small `FLASH_SIZE_KB` placeholder as H750 boards do.
- `:960-963` SDMMC; `:1109` HW RNG.
- `:1274-1322` CPU flags; only `ARM_MATH_CM4/CM7`.
- `:1456-1560` linker script generation: external flash base hard-coded 0x90000000 (`:1468`, `:1219` `APP_START_ADDRESS`); Nucleo is 0x70000000. `:1504` rejects more than 32 MB (24-bit addressing).
- `:1665-1728` WSPI tables know `QUADSPI*`/`OCTOSPI*` only (`af_labels` `:33`, regex `:43`, `:1678, 1704, 1713, 2572-2575`): add `XSPI*`.
- `:2678-2685, 2847, 3238` other H7-specific lists.

## New `H/scripts/STM32N657xx.py`

Model on `STM32H730xx.py` (external-flash-only). Holds: `build` (STARTUP_MK, PLATFORM_MK), `mcu` (`RAM_MAP`, `RAM_MAP_EXTERNAL_FLASH`, `RAM_MAP_BOOTLOADER`, `INSTRUCTION_RAM`/`FLASH_RAM`/`DATA_RAM`, `EXPECTED_CLOCK(S)`, `CORTEX`, `CPU_FLAGS`, `DEFINES`, `LINKER_CONFIG`, `UDID_START`), `pincount` (ports A-H, N-Q), `DMA_Map = None`, `AltFunction_map` (from DS14791 section 4), `ADC1_map`/`ADC2_map`. Check the generator copes with ports beyond K (`af_parse_cubemx.py` accepts A-K only).

## `Tools/ardupilotwaf/`

- `chibios.py:604-625` globs `hwdef/common/CrashCatcher_armv7m_asm.S`; `:904-912` DSP libs M4/M7 only; `:829` USB debug H7 only; `:189-480` external-flash image split and signing (reusable).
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

## Bootloader (`Tools/AP_Bootloader/`)

- `support.cpp` MCU descriptors and silicon revisions by IDCODE (ES_6: N6 IDCODE reads wrong); add `mcu_n6.h`.
- `board_types.txt`: new ID (1000-9999 range), e.g. `AP_HW_NUCLEO_N657X0Q`.
- `bl_protocol.cpp:259-262, 285-286, 346`: external-flash start, `BOOT_FROM_EXT_FLASH`, jump.
- On N6 the ArduPilot bootloader would itself be the FSBL (header, loaded to 0x34180400 by the ROM).

## How H7 external-flash boards work

- H750 boards (`SPRacingH7`): `EXT_FLASH_SIZE_MB`, `EXT_FLASH_RESERVE_START_KB`; bootloader drives the flash with `QSPIDEV` + `AP_FlashIface_JEDEC`, then `start_xip_mode()`; the app runs from 0x90000000 + reserve, declares the QSPI pins so GPIO init leaves them alone, and skips clock re-init.
- `AP_FlashIface_JEDEC` parses SFDP; whether it handles the MX25UM51245G in octal DTR is untested (ST's BSP uses vendor commands).
- No internal flash for parameters: `HAL_USE_EMPTY_STORAGE` + `HAL_STORAGE_SIZE` for bring-up, then a block in external flash.

## Minimal first hwdef (sketch, once ChibiOS supports N6)

```
MCU STM32N6xx STM32N657xx
APJ_BOARD_ID AP_HW_NUCLEO_N657X0Q
OSCILLATOR_HZ 48000000
FLASH_SIZE_KB 128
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
