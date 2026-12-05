# Boot

UM = UM3234, RM = RM0486, ES = ES0620 item.

## Boot pins (RM 9.1, UM 3.2.7)

| BOOT0 | BOOT1 | Mode |
|---|---|---|
| any | 1 | Development boot |
| 0 | 0 | Flash boot |
| 1 | 0 | Serial boot (USART1/2, UART4, USB DFU) |

- BOOT1 is PA6 by default (remappable in OTP19). Dev boot is allowed only while the device is CLOSED_UNLOCKED (the default).
- Nucleo: JP1 = BOOT0, JP2 = BOOT1. Dev boot = JP2 at 2-3. Flash boot = JP1 1-2 and JP2 1-2 (ST template README).

## Development boot (UM 3.3.1)

The ROM reopens debug and loops. The debugger loads an image into AXISRAM and runs it; no OTP or BSEC setup. ST's templates load the FSBL at 0x34180400 this way.

## Flash boot (UM 3.4, 3.5)

- Default source is serial NOR on XSPI port 2 (single line, 0x0B read). OTP11 can select SD or eMMC or HyperFlash instead.
- FSBL1 at flash offset 0x0, FSBL2 at 0x40000 (fallback if FSBL1 fails secure boot; but see ES_13/14).
- The ROM copies the image into AXISRAM2: header at 0x34180000, code at 0x34180400, about 511 KB maximum. 32-byte aligned start and end. (UM Table 19 says 0x34108000; the figures and ST's linker scripts say 0x34180000. Taken as 0x34180000.)
- Entry: r0 points to the boot context at 0x34100000. Keep 0x34100000-0x34106000 free if the context is needed.

## Header and signing (UM 4.1)

- Header v2.3, magic `STM2`, signature field, then checksum, length, entry point (0x70), load address (0x78), version (0x80), extension flags (0x84). Padding header makes it 0x400 long.
- An open device (CLOSED_UNLOCKED, OTP18 secure_boot = 0) runs unsigned images; a failed check does not stop the boot (UM 2.1.4, 5.1).
- Unsigned header: `STM32_SigningTool_CLI -bin X.bin -nk -of 0x80000000 -t fsbl -o X-trusted.bin -hv 2.3` (add `-align` with CubeProgrammer 2.21+). The ArduPilot build writes the same header itself (see [Bootloader as FSBL](#bootloader-as-fsbl-phase-4-j4)).
- Anti-rollback (monotonic counter in OTP20/21) applies only in CLOSED_LOCKED.

## State at FSBL entry (UM 3.12, 3.2.2)

- Clocks: by default PLL1 on, CPU 400 MHz, AXI 300 MHz, AHB/APB 150 MHz; HSI only (64 MHz) if fuse no_cpu_pll is set. TIM2 used by the ROM. Firmware must not assume either: Cube switches to HSI first.
- Secure state, SAU disabled, MPU reset, RISAF3 cleared, ICACHE on, DCACHE off. Dev boot: SAU and MPU cleared, caches off.
- ROM MPU restricts execution to the loaded image region.

## ST patterns on the Nucleo (STM32CubeN6 templates)

| Item | Address |
|---|---|
| FSBL in flash | 0x70000000 (header), code 0x70000400 |
| FSBL in RAM | 0x34180400, 511 KB |
| App in flash | 0x70100000 (header), code 0x70100400 |
| XIP app | runs at 0x70100400, RAM 0x34000000 2 MB |
| LRUN app | copied to 0x34000000, entry 0x34000400, 2047 KB |

FSBL flow: caches on, clocks to 600 MHz, optional OTP fuse VDDIO3_HSLV (one-way; build with `NO_OTP_FUSE` to skip), XSPI2 init, jump to app. The jump-time state (VTOR, MPU, caches) is in ST's ExtMem Manager middleware, not read.

## Errata affecting boot

- ES_28: after a software reset the ROM can fail if clock muxes were changed. Before any software reset, restore RCC_CCIPR6 XSPI1SEL, OTGPHY1CKREFSEL, CCIPR7 PERSEL/RTCSEL, CCIPR8 SDMMC1/2SEL, CCIPR13 USART1/2SEL, UART4/5SEL to defaults (with both clocks running while switching). Matters for every bootloader-to-app or reboot path.
- ES_24: NRST may not reset correctly. Set SYSCFG_CM55RSTCR.CORE_RESET_TYPE on first POR, then software reset once.
- ES_15: LPTIM4 may stay active after a reset in dev mode.
- ES_17: D-cache on makes debugging unreliable.
- ES_13/14: FSBL2 fallback fails after some FSBL1 failures; do not rely on it.
- ES_9: USB download stalls with an "NA" payload.

## Serial boot (UM 3.6, 3.7)

USART1, USART2, UART4 and USB DFU (0483:DF11), STM32CubeProgrammer protocol (AN5275). A blank NOR falls through to serial boot. In practice: CubeProgrammer with the external loader `MX25UM51245G_STM32N6570-NUCLEO.stldr`.

## Boot model: load and run (decided, owner 2026-12-05)

Researcher study, documents and code only, no measurements. **Recommendation: the ArduPilot bootloader is the FSBL; it copies the app from the NOR into on-chip RAM, checks CRC/signature on the RAM copy and jumps. Not XIP.** Same for the Nucleo and a later flight controller.

- Why: under XIP any erase/program on the NOR stops code fetch, so parameters can't live there (existing XIP boards keep them on SD or FRAM); the app is the same RAM-linked image the debugger loads in Phase 1-3 and keeps its own clock init (under XIP the bootloader must set the final clocks); the copy can run in 1-line SPI like the ROM, so no one-way `VDDIO3_HSLV` fuse, no octal DTR calibration, no memory-mapped mode and none of its errata (ES_55, ES_257, ES_62/64); RAM is ample: ~2 MB code + ~2 MB data vs ArduCopter 1.64 MB and 1055 KB total RAM on an H743.
- Layout (decided, owner 2026-12-05): app linked and copied to AXISRAM3-7 at 0x34200000 (2048 KB contiguous, shut down at reset, so the bootloader powers them), clear of the bootloader at 0x34180000. Dev boot loads the same image with `Tools/scripts/stm32n6_devboot_load.sh`, which powers the RAM first. Power-up per RAM (RM0486 10.4): clear `RAMCFG_AXISRAMxCR.SRAMSD` (bit 20; CR at 0x52023100 + 0x80 × (x-3)), read back, then set `RCC_MEMENR` (set alias `MEMENSR` 0x56028A4C: bits 0-3 AXISRAM3-6, bit 10 CACHEAXIRAM = AXISRAM7, which has no `SRAMSD`). Copy time est. 10 ms (octal) to 0.3 s (1-line, 2 MB).
- Bootloader: fits easily in the ROM's 511 KB window (256 KB if a second copy is kept at flash offset 0x40000); must bring up XSPI in every option; needs only its own clocks, the app reinitialises.
- Nucleo: 1-line copy first; `HAL_USE_EMPTY_STORAGE`, then parameters in the NOR (new `Storage.cpp` backend) or an SPI FRAM. Flight controller: FRAM + SD, flash RESET# tied to NRST, octal read for fast watchdog reboots, two app slots, signed FSBL.
- What would change it: using the NPU (AXISRAM3-6 are its memory), firmware growing past ~2 MB.
- ArduPilot work for this option: an XSPI LLD in ChibiOS; `WSPIDevice.cpp:70-91` (OCTOSPI-specific); `AP_FlashIface_JEDEC.cpp` (no Macronix entry, quad or Winbond octal only, 24-bit addressing, 32 MB cap); `chibios_hwdef.py` (0x90000000 base, 32 MB check, internal-flash assumptions, a RAM-only linker branch); `Tools/ardupilotwaf/chibios.py:165-168` plus a step writing the ROM header; in the bootloader replace `start_xip_mode` (`bl_protocol.cpp:260-265`) with the RAM copy and point `APP_START_ADDRESS` and `AP_CheckFirmware.cpp` at it; per-family clock gating before the jump (`bl_protocol.cpp:311-327`); bootloader self-update writes NOR offset 0 (`Util.cpp:234`).
- Board measurements that settle it: CPUInfo and loop time with code in AXISRAM3-6, AXISRAM1/2, ITCM and (for comparison) XIP; 2 MB copy time in 1-line mode; free RAM; software and watchdog reset with the flash left in octal mode; `SYSCFG_NPU_ICNCR` interleaving at reset; cache sizes (CCSIDR).
- Macronix MX25UM51245G datasheet now in `vendor/mx25um51245g-nor/` (sector sizes, erase times, endurance, 1-line clock limit, dummy cycles to be extracted).

## External flash: MX25UM51245G (datasheet v1.6, `vendor/mx25um51245g-nor/`)

Nucleo part `MX25UM51245GXDI00` (MB1940 schematic): 24-ball BGA, 200 MHz, ships in 1-line SPI ("Default x1I/O", p.103).

- 64 MB; 4 KB sectors, 64 KB blocks (no 32 KB erase), 256 B pages. ID `C2 80 3A`; SFDP (JESD216D) supported.
- No 3/4-byte address mode: the opcode picks the width. 1-line 3-byte `03/0B/02/20/D8` reach the first 16 MB only (inferred from the tables); 4-byte `13/0C/12/21/DC`. Octal commands always take 4 address bytes. The ROM's `0B` 24-bit read keeps the FSBL in the first 16 MB.
- Times typ/max: sector erase 25/400 ms, block 220/2000 ms, chip 150/300 s, page program 0.15/0.75 ms. 100k cycles, 20 years at 55 °C.
- 1-line: `03` to 66 MHz, `0B/0C` to 133 MHz with 8 dummy cycles. Octal STR and DTR to 200 MHz with 20 dummy cycles (CR2 0x300 DC=000, default; 16 cycles at 173 MHz, 8 at 86 MHz). DTR always drives DQS; DTR start address even.
- Octal entry: WREN, WRCR2 (0x72) address 0, 01 = STR, 10 = DTR, via 00 when switching. Volatile: any reset or power cycle returns to 1-line, unless the OTP DEFSOPI#/DEFDOPI# bits (CR2 0x40000000) are burned. **Never burn them** (the ROM reads in 1-line).
- Reset: RESET# low ≥ 10 µs, or `66h`+`99h` (octal: `66 99`, `99 66`). Recovery 35 µs idle, up to 12 ms mid sector erase, 25 ms mid block erase. Power-up ready 1.5 ms after VCC.
- Suspend `B0h`/resume `30h` (octal second byte 4F/CF), ≤ 25 µs latency; reads allowed except the busy sector. No multi-bank/RWW.
- Silent failures: program/erase ignored without WEL, on a protected block, or while WIP; only Security Register P_FAIL/E_FAIL record it. Block protection off at power-up (BP=0); WPSEL and T/B are OTP: never write.
- On-chip ECC with error reporting; CRC check OTP-disabled.
- Code-fetch cost estimate, 32-byte line: octal DTR 200 MHz ≈ 39 clocks ≈ 0.2 µs ≈ 120 CPU cycles at 600 MHz; 1-line `0C` at 133 MHz ≈ 304 clocks ≈ 2.3 µs ≈ 1370 cycles. 2 MB copy at 1-line 133 MHz ≈ 0.13 s, if XSPI reaches 133 MHz without the HSLV fuse (unverified).

## XSPI driver (Phase 4, ChibiOS `LLD/XSPIv1`)

Done 2026-12-05 (ChibiOS `66f44471e`, `2ee6a2ea6`; builds only, nothing run). Driver details in peripherals.md (XSPI); board checks in hardware-checks.md (Phase 4).

Owner decisions (2026-12-05):

- The app and bootloader own **XSPI2 on port 2**, the XSPIM in direct mode (the ROM leaves XSPI1 swapped onto port 2; the driver resets the XSPIM when it finds it so).
- **Kernel clock IC3 = PLL1 / 24 = 50 MHz** (clocks-power.md).
- **1-line SDR only** in v1: no octal, no DTR, no DQS, no memory-mapped mode.
- **Never burn the `HSLV_VDDIO3` fuse; `PWR_SVMCR3.VDDIO3VRSEL` stays 0.** The 1.8 V flash then runs the port-2 pads in degraded mode, which is why the clock stays at 50 MHz. ST's Cube FSBL template sets VDDIO3VRSEL to 1 even when built with `NO_OTP_FUSE`; we do not.
- **Never leave the flash in octal mode.** Any code that switches it (WRCR2) must switch back before a reset or jump, so the ROM always finds it in 1-line.

NOR layout (64 MB MX25UM51245G):

| Offset | Size | Use |
|---|---|---|
| 0x000000 | 256 KB | FSBL1: ArduPilot bootloader with the ROM header |
| 0x040000 | 768 KB | FSBL2: reserved (the ROM's second-copy offset) |
| 0x100000 | 2 MB (to 0x2FFFFF) | App image, copied to 0x34200000 |
| 0x300000 | 2 x 64 KB | Parameter storage, two blocks |
| 0x400000 | to 64 MB | Free; tests use a scratch block here (`examples/mx25um_test` at 0x400000) |

ArduPilot side done 2026-12-05 (builds only): `WSPIDevice` and `chibios_hwdef.py` take XSPI (ardupilot-hooks.md); the Nucleo hwdef declares the XSPI2 pins and the device `mx25um`; `AP_FlashIface_MX25UM` drives the flash with fixed 1-line commands (peripherals.md, XSPI). The flash's 64 KB block is the erase sector, so each layout entry is block-aligned. For N6 the generator takes the flash window base 0x70000000 and the 64 MB limit from `STM32N657xx.py` (`EXT_FLASH_BASE`, `EXT_FLASH_MAX_MB`), for the bootloader's `EXT_FLASH_SIZE_MB` path (J4).

## Bootloader as FSBL (Phase 4, J4)

Done 2026-12-05 (builds only, nothing run): the ArduPilot bootloader builds as the ROM's FSBL. Its boot logic is not there yet (J5, list below): today it talks the bootloader protocol over USB and USART1 but never starts the app.

- Build: `./waf configure --board Nucleo-N657X0-Q --bootloader && ./waf bootloader`, or `Tools/scripts/build_bootloaders.py Nucleo-N657X0-Q`, which copies the results to `Tools/bootloaders/`.
- Link: code, vectors and initialisers in `ramimage` at 0x34180400, 255 KB (the ROM's window starts at 0x34180000 with the 1 KB header). Over 255 KB is a link error, so the flashed image (header included) stays within the 256 KB FSBL1 slot and FSBL2 at 0x40000 stays possible. Nothing is copied to ITCM: all code runs where the ROM put it. RAM map in memory-security.md (Bootloader RAM map). Linker script `common_n657_bl.ld`, MCU-file keys in ardupilot-hooks.md.
- App location for the bootloader: `FLASH_LOAD_ADDRESS` 0x34200000 (the app's RAM image), `BOARD_FLASH_SIZE` 2048, `FLASH_BOOTLOADER_LOAD_KB` 0, `APP_START_OFFSET_KB` 0, so `APP_START_ADDRESS` and `AP_CheckFirmware` point at the RAM copy. `EXT_FLASH_SIZE_MB` stays 0: that is H7's XIP path (JEDEC driver, `start_xip_mode`).
- Header: `Tools/ardupilotwaf/stm32n6_fsbl.py`, run by waf after objcopy for bootloaders of MCUs with `BOOTLOADER_FSBL_HEADER`. v2.3 as in [Header and signing](#header-and-signing-um-41): magic `STM2`, zero signature, checksum = byte sum from 0x240 to the end, version 0x00020300, length = size - 0x240, entry = vector 1 (Thumb bit set), load address 0xFFFFFFFF, extension flags 0x80000000, padding extension `ST\xFF\xFF` length 0x1A0 with zero padding, zeros to 0x400, payload padded with zeros to 32 bytes; refuses an image over 256 KB or a reset vector outside the image. ST fills the padding extension (0xA8-0x23F, outside the checksum) with random bytes, we write zeros (hardware check: the ROM accepts it).
- Test: `Tools/ardupilotwaf/tests/test_stm32n6_fsbl.py` (pytest, run by CI with `Tools/ardupilotwaf/tests/`): header fields on a synthetic image, and, with `STM32N6_FSBL_REF=<ST .bin>` and its `-trusted.stm32` next to it, byte equality with ST's image except 0xA8-0x23F. Passes against ST's STM32N6570-DK OpenBootloader pair (vendor files, not in the tree).
- Outputs: `build/<board>/bin/AP_Bootloader.bin` is the header image (what goes at NOR offset 0), `unpatched/AP_Bootloader.bin` the bare image at 0x34180400. `Tools/bootloaders/` gets `Nucleo-N657X0-Q_bl.bin` (header image) and `_bl.elf` (symbols, or a dev-boot load at 0x34180400; git-ignored as `*.elf`); no `_bl.hex`, as the script's hex files sit at 0x08000000 (internal flash). `build_bootloaders.py` refuses `--signing-key` for a header image (signing would change it after the checksum). The app build makes no intel hex for an image run from RAM either. The `_bl.bin` is not committed yet, as it cannot start an app (proposed 2026-12-05, for the owner).
- Size: 19808 bytes with the header (text 18676, data 96; GCC 15.3).

Programming the NOR (untested CLI line, from ST's Nucleo FSBL instructions and `~/.claude/docs/debug-probes.md`):

1. Jumpers for dev boot (JP2 at 2-3), power up: the ROM waits for the debugger.
2. `STM32_Programmer_CLI -c port=SWD mode=HOTPLUG -el <CubeProgrammer>/bin/ExternalLoader/MX25UM51245G_STM32N6570-NUCLEO.stldr -d Tools/bootloaders/Nucleo-N657X0-Q_bl.bin 0x70000000 -v` (0x70000000 is NOR offset 0 through the loader's memory-mapped window).
3. Jumpers for flash boot (JP1 1-2, JP2 1-2), power cycle: the ROM loads the image to 0x34180000 and runs it at 0x34180400.

Never run ST's FSBL examples or templates unmodified on this board: they burn the one-way `HSLV_VDDIO3` OTP fuse unless built with `NO_OTP_FUSE` (and set `VDDIO3VRSEL` even then).

Left for J5 (stubs marked `TODO(N6 J5)` in `Tools/AP_Bootloader`):

- `jump_to_app()` (`bl_protocol.cpp`): returns at once. To do: power AXISRAM3-7, copy the app from NOR 0x100000 to 0x34200000, check it, stop USB/UART/XSPI, restore the ES_28 clock muxes, MPU, caches, VTOR, jump. It must not read 0x34200000 before the RAM is powered (that hangs the bus).
- `flash_init()`, `flash_func_*` (`support.cpp`): no sectors, reads 0xFFFFFFFF, writes and erases fail, so an upload stops at the first program command. To do: the NOR app slot through `AP_FlashIface_MX25UM` (64 KB blocks; the 16-byte ECC chunk note in ardupilot-hooks.md) and `AP_FlashIface` in the bootloader's libraries (`Tools/AP_Bootloader/wscript`).
- `get_mcu_id()` (`support.cpp`): returns 0 without reading DBGMCU, which needs `ck_sys_dbg` (`DBGMCU_CR.DBGCLKEN`, RM0486 78) and reads wrong on rev B (ES_6; the ROM register at 0x18001004 instead). `mcu_n6.h` has DEV_ID 0x486 and revisions A 0x1000, B 0x2000.
- Early init (`board.c`): the bootloader still runs the app's `stm32n6_tcm_check()`, which passes after a power-on reset with the Nucleo's reset split and spins otherwise; J5 applies the split instead (memory-security.md).
- `AP_Bootloader.cpp`: the NOR init where H7 boards start `ext_flash` (`EXT_FLASH_SIZE_MB` path), XSPI handover from the ROM (XSPI1 swapped onto port 2).

## Unresolved

- Download buffer 0x34108000 (UM Table 19) vs 0x34180000 (figures, linker scripts). Phase 1 links the dev-boot image at 0x34180400 (UM3234 3.9.2 fig. 8 and ST's linker scripts agree), so the same address serves a later FSBL.
- OTP word that disables serial-boot interfaces: UM says CONFIG_11, RM says CONFIG_2.
- Decided 2026-12-05: the ROM uses XSPI1 swapped to port 2; we use XSPI2 on port 2, as Cube does (XSPI driver above). Left: whether the bootloader must hand XSPI1 and XSPI1SEL back to their reset state before a software reset (ES_28), part of the Phase 4 ES_28 restore.
