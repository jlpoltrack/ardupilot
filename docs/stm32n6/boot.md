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

- ES_28: after a software reset the ROM can fail if clock muxes were changed. Before any software reset, restore RCC_CCIPR6 XSPI1SEL, OTGPHY1CKREFSEL, CCIPR7 PERSEL/RTCSEL, CCIPR8 SDMMC1/2SEL, CCIPR13 USART1/2SEL, UART4/5SEL to defaults: 0, except RTCSEL 0x2 (LSI). Both clocks must run while switching, and the selected clock must run at the reset. Matters for every bootloader-to-app or reboot path.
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
- Nucleo: 1-line copy first; parameters in the NOR (`Storage.cpp` backend, J6; the carrier board has no FRAM, owner 2026-12-05). Flight controller: FRAM + SD, flash RESET# tied to NRST, quad read for fast watchdog reboots (was octal before the 2026-12-10 flash choice), two app slots, signed FSBL. MCU and flash: [Flight controller MCU and flash](#flight-controller-mcu-and-flash-decided-owner-2026-12-10).
- What would change it: using the NPU (AXISRAM3-6 are its memory), firmware growing past ~2 MB.
- ArduPilot work for this option: an XSPI LLD in ChibiOS; `WSPIDevice.cpp:70-91` (OCTOSPI-specific); `AP_FlashIface_JEDEC.cpp` (no Macronix entry, quad or Winbond octal only, 24-bit addressing, 32 MB cap); `chibios_hwdef.py` (0x90000000 base, 32 MB check, internal-flash assumptions, a RAM-only linker branch); `Tools/ardupilotwaf/chibios.py:165-168` plus a step writing the ROM header; in the bootloader replace `start_xip_mode` (`bl_protocol.cpp:260-265`) with the RAM copy and point `APP_START_ADDRESS` and `AP_CheckFirmware.cpp` at it; per-family clock gating before the jump (`bl_protocol.cpp:311-327`); bootloader self-update writes NOR offset 0 (`Util.cpp:234`).
- Board measurements that settle it: CPUInfo and loop time with code in AXISRAM3-6, AXISRAM1/2, ITCM and (for comparison) XIP; 2 MB copy time in 1-line mode; free RAM; software and watchdog reset with the flash left in octal mode; `SYSCFG_NPU_ICNCR` interleaving at reset; cache sizes (CCSIDR).
- Macronix MX25UM51245G datasheet now in `vendor/mx25um51245g-nor/` (sector sizes, erase times, endurance, 1-line clock limit, dummy cycles to be extracted).

## Flight controller MCU and flash (decided, owner 2026-12-10)

For the later flight controller board; the Nucleo keeps its MX25UM51245G. Under load-and-run the NOR only boots, stores and fills RAM once, so the Macronix part's octal DTR and XIP buy nothing.

MCU: **STM32N657I0H3Q**, VFBGA178, 12 x 12 mm, 0.8 mm pitch (DS14791 2, Table 5; in stock at Digikey 2026-12-10).

- Part code (DS14791 7): N6**5**x = crypto (SAES, CRYP, PKA), N6**4**x = none; N6x**7** = Neural-ART, N6x**5** = none; then pins: Z 142, A 169, I 178, B 198, L 223, X 264. All have 4.2 MB SRAM and 600/800 MHz.
- I0 counts (DS table, "for reference", confirm in the AF tables): 106 I/Os, 4 USART + 4 UART + LPUART, 1 advanced + 10 general-purpose timers, 6 SPI, 4 I2C, 3 FDCAN, 2 OTG HS, 1 SDMMC, Ethernet RMII (no RGMII), one 8-bit XSPI.
- Why: 0.8 mm pitch routes on an ordinary 4-6 layer board with through vias; enough UARTs, timers, CAN and SD for a flight controller.
- Crypto die kept for the signed FSBL: the ROM verifies ECDSA with hardware accelerators (UM3234 1). That an N64x cannot do ROM authentication is inferred, not stated by ST.
- The NPU is unused and stays off: AXISRAM3-6, the app's RAM, are its memory.
- No new MCU file: the I0 uses `STM32N657xx.py`; only the board hwdef differs (pinout per DS14791 4).
- Rejected: N655A0/N657A0 (169, 0.4 mm pitch, no SDMMC, 6 serial ports), N655L0 (223, 0.5 mm pitch needs HDI), N647B0 (198, 0.65 mm, no crypto).

Flash: **Winbond W25Q128JVBIQ** (TFBGA-24 8 x 6 mm, 5x5 ball array), or **W25Q128JVBJQ** (-40 to +105 °C) if the price is close; **W25Q128JVFIQ** (SOIC-16 300-mil) if hand soldering matters. Datasheet Rev F in `vendor/w25q128jv-nor/`.

- 16 MB, so every address stays within 3-byte addressing, the window the ROM's `0x0B` read uses.
- **IQ/JQ, not IM/JM** (datasheet 7.1.4, 11): QE fixed at 1 and /HOLD disabled, so quad works with no status-register write and IO3 cannot stall the bus. JEDEC ID `EF 40 18` (IM/JM: `EF 70 18`, QE=0 default, /HOLD active, DTR/QPI in a separate datasheet).
- **Package with /RESET** (SOIC-16 or TFBGA only, datasheet 4.6, 6.4): tie it to NRST. Pulse low ≥ 1 µs to abort any program or erase; internal pull-up. Without it, a watchdog reset during a 64 KB erase (up to 2 s) leaves the NOR busy; it ignores the ROM's read, and the boot fails.
- **VDDIO3 at 3.3 V** (part is 2.7-3.6 V only): normal pads, so the `HSLV_VDDIO3` fuse question goes away (still never burn it). Clock up to 133 MHz at 3.0-3.6 V (104 MHz at 2.7-3.0 V), `03h` read to 50 MHz.
- Wiring (UM3234 Table 27; DS14791 4, VFBGA178 column): ROM boot uses PN1 NCS1 (P13), PN6 CLK (K12), PN2 IO0 (L13), PN3 IO1 (N13); quad adds PN4 IO2 (J13), PN5 IO3 (K14); VDDIO3 balls J10, J11. Port N is bonded out in every package. Pull-ups on NCS, IO2 and IO3: the ROM drives only IO0/IO1.
- Times typ/max (datasheet 9): 4 KB sector 45/400 ms, 32 KB block 120/1600 ms, 64 KB block 150/2000 ms, page program 0.4/3 ms, chip 40/200 s, status-register write 10/15 ms. 100k cycles, over 20 years retention. 256 B pages.
- Copy of the 2 MB app: about 0.17 s 1-line at 100 MHz, about 40 ms quad.
- Space: bootloader + FSBL2 1 MB, two 2 MB app slots, 256 KB storage and the 2.2 MB crash dump come to about 7.5 MB; logs go to SD. Layout not yet set.

Driver (not written; first software job of the flight controller, owner 2026-12-10): `AP_FlashIface_JEDEC` already knows the part (`w25q`, ID `EF 40`; `w25q-dtr` `EF 70` for IM/JM) and reaches XSPI through the ported `WSPIDevice`. The work is the glue:

- `Storage.cpp`, `CrashDump_nor.cpp` and the bootloader's `support.cpp` call `AP_FlashIface_MX25UM` directly: route them through a shared interface.
- Give the JEDEC driver what they use beyond `AP_FlashIface`: the polled `fault_program` and the `start_erase_offset` overload with its own E_FAIL flag.
- Choose the driver per board in the hwdef; set the 16 MB NOR layout with it.
- Deferred because nothing can run it yet: the Nucleo's port 2 carries the MX25UM.

Differences from the MX25UM driver:

- 3-byte opcodes (`0B`/`EB`, `02`/`32`, `20`, `D8`) instead of the 4-byte set.
- No on-chip ECC: the write-once-per-16-byte-chunk rules are not needed, though `AP_FlashStorage`'s read-before-program still guards half-programmed records.
- Crash-dump deadlines from the slower page program: 8670 pages take about 3.5 s typical, 26 s at the 3 ms maximum; the per-page deadline (twice the maximum) becomes 6 ms.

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
| 0x300000 | 4 x 64 KB (to 0x33FFFF) | Parameter storage, two sectors of two blocks (`AP_FlashStorage`, J6, [below](#parameter-storage-in-the-nor-phase-4-j6)) |
| 0x340000 | to 0x3FFFFF | Free |
| 0x400000 | to 0x3DCFFFF | Free (logs later); tests use a scratch block here (`examples/mx25um_test` at 0x400000) |
| 0x3DD0000 | 35 x 64 KB (to 0x3FFFFFF) | Crash dump, the last blocks of the NOR ([below](#crash-dumps-in-the-nor)) |

ArduPilot side done 2026-12-05 (builds only): `WSPIDevice` and `chibios_hwdef.py` take XSPI (ardupilot-hooks.md); the Nucleo hwdef declares the XSPI2 pins and the device `mx25um`; `AP_FlashIface_MX25UM` drives the flash with fixed 1-line commands (peripherals.md, XSPI). The flash's 64 KB block is the erase sector, so each layout entry is block-aligned. For N6 the generator takes the flash window base 0x70000000 and the 64 MB limit from `STM32N657xx.py` (`EXT_FLASH_BASE`, `EXT_FLASH_MAX_MB`), for the bootloader's `EXT_FLASH_SIZE_MB` path (J4).

## Bootloader as FSBL (Phase 4, J4)

Done 2026-12-05 (builds only, nothing run): the ArduPilot bootloader builds as the ROM's FSBL (J4) with its boot flow (J5, [below](#boot-flow-phase-4-j5)): it programs the app into the NOR app slot over USB or USART1, copies it to its RAM image, checks it and starts it.

- Build: `./waf configure --board Nucleo-N657X0-Q --bootloader && ./waf bootloader`, or `Tools/scripts/build_bootloaders.py Nucleo-N657X0-Q`, which copies the results to `Tools/bootloaders/`.
- Link: code, vectors and initialisers in `ramimage` at 0x34180400, 255 KB (the ROM's window starts at 0x34180000 with the 1 KB header). Over 255 KB is a link error, so the flashed image (header included) stays within the 256 KB FSBL1 slot and FSBL2 at 0x40000 stays possible. Nothing is copied to ITCM: all code runs where the ROM put it. RAM map in memory-security.md (Bootloader RAM map). Linker script `common_n657_bl.ld`, MCU-file keys in ardupilot-hooks.md.
- App location for the bootloader: `FLASH_LOAD_ADDRESS` 0x34200000 (the app's RAM image), `BOARD_FLASH_SIZE` 2048, `FLASH_BOOTLOADER_LOAD_KB` 0, `APP_START_OFFSET_KB` 0, so `APP_START_ADDRESS` and `AP_CheckFirmware` point at the RAM copy. `EXT_FLASH_SIZE_MB` stays 0: that is H7's XIP path (JEDEC driver, `start_xip_mode`).
- Header: `Tools/ardupilotwaf/stm32n6_fsbl.py`, run by waf after objcopy for bootloaders of MCUs with `BOOTLOADER_FSBL_HEADER`. v2.3 as in [Header and signing](#header-and-signing-um-41): magic `STM2`, zero signature, checksum = byte sum from 0x240 to the end, version 0x00020300, length = size - 0x240, entry = vector 1 (Thumb bit set), load address 0xFFFFFFFF, extension flags 0x80000000, padding extension `ST\xFF\xFF` length 0x1A0 with zero padding, zeros to 0x400, payload padded with zeros to 32 bytes; refuses an image over 256 KB or a reset vector outside the image. ST fills the padding extension (0xA8-0x23F, outside the checksum) with random bytes, we write zeros (hardware check: the ROM accepts it).
- Test: `Tools/ardupilotwaf/tests/test_stm32n6_fsbl.py` (pytest, run by CI with `Tools/ardupilotwaf/tests/`): header fields on a synthetic image, and, with `STM32N6_FSBL_REF=<ST .bin>` and its `-trusted.stm32` next to it, byte equality with ST's image except 0xA8-0x23F. Passes against ST's STM32N6570-DK OpenBootloader pair (vendor files, not in the tree).
- Outputs: `build/<board>/bin/AP_Bootloader.bin` is the header image (what goes at NOR offset 0), `unpatched/AP_Bootloader.bin` the bare image at 0x34180400. `Tools/bootloaders/` gets `Nucleo-N657X0-Q_bl.bin` (header image) and `_bl.elf` (symbols, or a dev-boot load at 0x34180400; git-ignored as `*.elf`); no `_bl.hex`, as the script's hex files sit at 0x08000000 (internal flash). `build_bootloaders.py` refuses `--signing-key` for a header image (signing would change it after the checksum). The app build makes no intel hex for an image run from RAM either. The committed `_bl.bin` is the J5 build with its review fixes and the later MX25UM changes (it replaced J4's stub image).
- Size: 27040 bytes with the header (text 25896, data 108; GCC 15.3; J4 was 19808, J5 before the review fixes 26848, J5 final 26976; the MX25UM program refactor for crash dumps added 36 bytes of text, the per-caller erase result 20 more).

Programming the NOR (untested CLI line, from ST's Nucleo FSBL instructions and `~/.claude/docs/debug-probes.md`):

1. Jumpers for dev boot (JP2 at 2-3), power up: the ROM waits for the debugger.
2. `STM32_Programmer_CLI -c port=SWD mode=HOTPLUG -el <CubeProgrammer>/bin/ExternalLoader/MX25UM51245G_STM32N6570-NUCLEO.stldr -d Tools/bootloaders/Nucleo-N657X0-Q_bl.bin 0x70000000 -v` (0x70000000 is NOR offset 0 through the loader's memory-mapped window).
3. Jumpers for flash boot (JP1 1-2, JP2 1-2), power cycle: the ROM loads the image to 0x34180000 and runs it at 0x34180400.

Never run ST's FSBL examples or templates unmodified on this board: they burn the one-way `HSLV_VDDIO3` OTP fuse unless built with `NO_OTP_FUSE` (and set `VDDIO3VRSEL` even then).

## Boot flow (Phase 4, J5)

Done 2026-12-05 (builds only, nothing run). In order from ROM entry:

1. `__early_init` (`board.c`, bootloader only): the MPU is replaced first (the ROM's limits execution to the loaded image). Then the TCM split is applied (memory-security.md, TCM split): if the core does not run with `HAL_CM55TCMCR_SIZE`, the register is written once and read back, the ES_28 muxes restored and the MCU reset. A write that does not take (written since power-on), or a split still wrong after a software reset (`RCC_RSR.SFTRSTF`, no reset loop), leaves the bootloader running: `main()` and `jump_to_app()` then refuse the app (LED_BAD_FW, "TCM split not applied, power-cycle the board" on the debug console).
2. `RCC_CCIPR6` as the ROM left it goes to `stm32n6_boot_ccipr6` (`.ram0`, not cleared at startup) for the debugger (ES_29). ChibiOS's clock init copes with the ROM's PLL1.
3. XSPI handover (`board.c`), before ChibiOS's clock init so the ROM's XSPI1 source still runs: if XSPI1's clock is on, abort a busy transfer and wait until ABORT and BUSY have both cleared (RM 28.4.20; ES_62/64: never clear EN while BUSY; bounded by a count, no timer yet), then clear its CR; reset XSPI1, XSPI2 and XSPIM (direct mode), stop XSPI1's clock, `XSPI1SEL` back to 0 (ES_28). The ChibiOS driver's own handover (`wspi_lld_init`) stays as a second line.
4. `flash_init()` (`support.cpp`): `AP_FlashIface_MX25UM::init()` (`wspiStart` on XSPI2 at first use, RSTEN/RST 66h/99h, ID C2 80 3A), up to 5 tries 20 ms apart.
5. App RAM and copy (`stm32n6_load_app()`): AXISRAM3-6 out of shutdown (RAMCFG `SRAMSD` cleared and read back; ChibiOS's clock init already does this for 3-6, `STM32_AXISRAMx_ENABLED`), clocks on for AXISRAM3-6 and AXISRAM7 (`RCC_MEMENSR` bits 0-3 and 10, read back in `MEMENR`), then 2 MB from NOR 0x100000 to 0x34200000 and a D-cache clean (the XSPI driver copies with the CPU, no DMA). Done at start before the checks and again in `jump_to_app()` after anything was written or erased (a flag says whether the copy matches the slot).
6. `check_good_firmware()` on the RAM copy: `AP_CHECK_FIRMWARE_ENABLED` 1 in the Nucleo's `hwdef-bl.dat` and in its `hwdef.dat` (the app then carries the descriptor that waf fills in: board ID, CRCs, size). Checked offline: the J5 Nucleo copter's descriptor passes a script copy of the bootloader's CRC check.
7. Jump (`bl_protocol.cpp`): USB disconnected and stopped (`usbStop` also resets OTGPHY1CKREFSEL), UARTs stopped, `wspiStop` on XSPI2 (waits BUSY = 0; the flash is only ever in 1-line SPI); then interrupts off (`port_disable`) before the APB1/APB2 clocks go off as on H7, because TIM2, the bootloader's system tick, is on APB1L and a tick reaching it unclocked would freeze the system (RM 14.6.9; H7 keeps its order); D-cache cleaned and disabled, I-cache disabled, MPU off, `MSPLIM`/`PSPLIM` 0, all NVIC enables and pendings cleared, `VTOR` = 0x34200000, MSP = vector 0, CONTROL = 0, branch to vector 1.
8. Flash access (`support.cpp`): the app slot is 32 sectors of 64 KB (the flash's BE4B block) from NOR 0x100000. Reads go through a 4 KB buffer (a failed read gives 0, so it never looks erased). Writes take whole aligned 16-byte ECC chunks only (the protocol's 32-byte `flash_write_buffer` blocks); chunks of 0xFF are skipped, so the deferred lead words (0xFF first, real data at `PROTO_BOOT`) are programmed once. A bitmap of programmed chunks refuses a second program of a chunk before its erase (it would turn the chunk's ECC off, datasheet 12-1); it starts all-set ("unknown") and clears per sector on erase or when the sector reads erased. Chunks collect per 256-byte page and are programmed in runs. Erase skips a sector that reads erased unless `--force-erase` (`PROTO_CHIP_FULL_ERASE`, now on for N6 too); otherwise BE4B with the driver's 220 ms delay and 4 s timeout, then `E_FAIL`. A full erase of the 32 blocks takes about 7 s at the 220 ms typical and up to 64 s at the 2 s maximum (datasheet 17, `tBE`), plus about 0.7 s of reads (erased check and verify), so `uploader.py` waits 70 s for board ID 1178 instead of its default 20 s.
   `--boot-delay` (`PROTO_SET_DELAY`) is not supported: it writes one word, which this write path refuses. The command is compiled out on every board in the tree (`BOOT_DELAY_ADDRESS` has never been defined since the first ChibiOS bootloader, `e7c43b9df7`), so the bootloader ignores it and `uploader.py` times out waiting for the reply; on N6 a build that defines `BOOT_DELAY_ADDRESS` stops with an `#error`.
9. ES_28 (`stm32n6_restore_clock_muxes()`, `stm32_util.c`): before the TCM reset, and in the app's `Scheduler::reboot` (USB may still run there) through `stm32_before_software_reset()`, a macro in `stm32_util.h` that is empty on other MCUs (it takes the place of a blank line, so `__LINE__` values and the H7 binaries stay the same). Fields listed in clocks-power.md (Errata). RTCSEL is handled apart from the fields cleared to 0: ES_28 wants it at 0x2 (LSI), its reset value, with LSI running. The LSI is started if it is off (`RCC_CSR.LSIONS`; `RCC_SR.LSIRDY` within 180 µs, DS14791 Table 58; the wait is bounded by a count), and RTCSEL, normally already 0x2 since nothing in the port writes it, is written only if it differs: PWR clock on, `PWR_DBPCR.DBP` set if it was clear (RTCSEL is write-protected by it, RM 14.10.56), RTCEN cleared first (RM 14.6.3, LSE CSS case A), RTCSEL = 0x2, DBP cleared again if it was clear. J5 had cleared RTCSEL to 0 (no clock), which took effect in `Scheduler::reboot` because `set_fast_reboot()` sets DBP first.
10. Chip ID (`get_mcu_id()`): DEV_ID 0x486 with the boot ROM's revision word (0x18001004 secure, `REVID_BASE`, as ST's `HAL_GetREVID`) instead of `DBGMCU_IDCODE` (debug clock needed, wrong on rev B, ES_6). `mcu_n6.h` names cut 1.0/1.1 as revision '1' and 2.0 as '2' (`HAL_GetREVID` values 0x100, 0x101, 0x200).

Choices where the documents are silent:

- ES_28 target values: the reset values, as ES_28's table gives them: 0 for every listed field except RTCSEL, which is 0x2 (LSI). RM 14.10.55-60 agrees (CCIPR6, 8 and 13 reset to 0x00000000, CCIPR7 to 0x00000200); ST's STM32N657 SVD v1.0, which J5 followed, has CCIPR7 at 0x00000000. Only fields that differ are written (the reset sources HCLK, PCLK, HSI and HSE / 2 run, ES_29).
- RTCSEL: RM 14.6.8 says the RTC clock selection "cannot be modified without resetting the backup domain", but the register description (RM 14.10.56) puts CCIPR7 in the VCORE domain, reset by every system reset, and the LSE CSS case A sequence (RM 14.6.3) changes RTCSEL with RTCEN off, no backup-domain reset. A backup-domain reset is never used (it would wipe the backup registers, and ES_20 says it does not work with the SMPS). If the old source of a non-0x2 RTCSEL does not run (0 selects no clock), ES_28's both-clocks condition cannot be met; RTCSEL is written anyway, as leaving it is the known failure. The RTC does not run on this port: RTCEN (`RCC_APB4ENR1`) is reset by every system reset and nothing sets it, so clearing it loses nothing.
- LSI is started even when RTCSEL is already 0x2, as ES_28 asks for the selected clock to be supplied. It costs at most 180 µs and stops at the reset (`LSION` is reset by `nreset_rstn`, RM 14.10.1, 14.5.2).
- XSPI handover in `__early_init` rather than at `wspiStart`: `XSPI1SEL` goes back to reset while the ROM's source still runs.
- No ES_28 restore on the jump: the app starts without a reset, and `usbStop` already resets OTGPHY1CKREFSEL.
- Copy of the whole 2 MB slot (simple, about 0.35 s) rather than `image_size`.
- Mapping cut 1.x to '1' and 2.0 to '2' in the revision letter; ST names the parts rev A and rev B elsewhere, with no table from REVID to letter.

Left:

- Board proof (hardware-checks.md, Phase 4 boot flow).
- (Done 2026-12-05: `can.cpp` and `network.cpp` now restore the ES_28 muxes before their resets, as do `CrashDump.cpp` and `USB_Debug.cpp` in the app; neither of the bootloader files is built for the Nucleo yet.)
- Bootloader self-update, octal copy, copying only `image_size` (handoff.md, Later).

## Parameter storage in the NOR (Phase 4, J6)

Done 2026-12-05 (builds only, nothing run). Parameters live in the NOR for good: the Nucleo carrier board gets no FRAM (owner, 2026-12-05). Datasheet references are MX25UM51245G v1.6 (`vendor/mx25um51245g-nor/`).

- Backend: `StorageBackend::ExtFlash` in `AP_HAL_ChibiOS/Storage.{h,cpp}`, chosen by hwdef defines: `HAL_WITH_EXTFLASH_STORAGE 1`, `HAL_EXTFLASH_STORAGE_OFFSET 0x300000`, optionally `HAL_EXTFLASH_STORAGE_SECTOR_BLOCKS` (64 KB blocks per storage sector, default 1; the Nucleo uses 2). It is `AP_FlashStorage` over two sectors through `AP_FlashIface_MX25UM`: on the Nucleo 0x300000-0x31FFFF and 0x320000-0x33FFFF. FRAM (`HAL_WITH_RAMTRON`) would still be tried first; it takes precedence over the microSD backend.
- Records: `AP_FlashStorage`'s H7 type (`STM32N6` selects it in `AP_FlashStorage.h`): a 96-byte sector header of three 32-byte state groups, then 32-byte records (2-byte header, 30 bytes of storage) at 32-byte offsets; 16-byte storage lines as on H7.
- ECC (datasheet 12-1, p.86): a Hamming code per 16-byte chunk; programming a chunk twice before erase, even with the same data, turns its ECC off until the sector is erased. The write path takes whole 32-byte records only, reads the record first and per chunk: same data, skip (the header's state changes rewrite the same first group); erased, program; anything else, refuse. The chunks to write go out in one page program (records never cross a 256-byte page), then the record is read back and compared (a refused program changes nothing and reports nothing, only P_FAIL). Chunks of 0xFF are never programmed. After the load at init, CR2 0x800 (ECC status, ECCFS bit 6 = double-programmed chunk read) is printed on the console if non-zero.
- Reads: the whole content is read once at init into the RAM copy (`AP_FlashStorage::init`); afterwards only the record about to be programmed and, on a sector switch, the other sector's header.
- Erase: BE4B per 64 KB block, 220 ms typical, 2000 ms maximum (datasheet 17, `tBE`; the driver times out at 4 s), E_FAIL checked, two tries per block. A sector of two blocks takes 0.44 s typical, 4 s at most; init's erase of both sectors 0.88 s typical, 8 s at most. `EXPECT_DELAY_MS` is set per block with the driver's timeout. Refused while armed, in the callback itself as well as by `AP_FlashStorage`; the check is made once per sector, so arming between the two blocks lets the second finish (it runs in the storage thread, not the main loop). At run time only the storage thread erases (sector switch when both are full, or re-init after write errors while disarmed); the main loop never waits for the NOR. At init the main thread erases (first boot on a blank or foreign region, or a full sector left from before the reboot) under `EXPECT_DELAY_MS`; before setup ends the timer thread pats the watchdog anyway. `Storage::erase()` (the format-version wipe at boot) writes zeroes into the RAM copy as the FRAM and microSD backends do, so it needs no block erase on the main thread.
- Threading: the main thread only touches the RAM copy (and the `sem` held for a 16-byte copy); the storage thread writes one dirty line per tick; every XSPI command runs under the `WSPIDevice` semaphore (the driver's `LOCK_BUS`). Storage thread stack 2048 bytes (`STORAGE_THD_WA_SIZE` in the hwdef): the deepest path (a full-sector switch whose write fails and re-initialises, down to the XSPI wait) is about 1.0 KB of frames by the disassembly, plus the context-switch frame.
- Bounds: every address is built from (sector 0 or 1, offset, length) and refused unless it lies inside that sector; the region is checked at build time (block-aligned, inside the 64 MB, storage size fits a sector). The bootloader's `flash_func_*` reach only 0x100000-0x2FFFFF, so neither side touches the other's region.
- Size: `HAL_STORAGE_SIZE` 32768 (StorageManager's 18-area layout), owner decision 2026-12-05, in two sectors of two blocks (`HAL_EXTFLASH_STORAGE_SECTOR_BLOCKS 2`, 0x300000-0x33FFFF, clear of the test block at 0x400000). J6 shipped 16384 in one block per sector; a board that ran it starts over (no header at 0x320000, so `init()` erases both sectors). A sector must hold the 96-byte header, one record and `AP_FlashStorage`'s reserve, which is itself the space for the full rewrite of storage after a switch: (32768 / 30) records of 32 bytes, 34976 bytes, so 96 + 32 + 34976 = 35104 bytes, and one 64 KB block would do. (J6 counted the rewrite and the reserve as two things, 70078 bytes, and thought 32 KB needed two blocks; the build-time check in `Storage.h` now counts it once.) Two blocks per sector are a chosen margin: about 3000 records between erases instead of 950, and room left if a rewrite at init is interrupted.
- Parameter backup: with 32 KB and no `STORAGE_FLASH_PAGE`, `AP_PARAM_STORAGE_BAK_ENABLED` is on (`AP_Param.cpp`), so every parameter save also writes the backup area (StorageManager `StorageParamBak`, 27506-32767): twice the parameter writes, accepted.
- Defect (upstream `AP_FlashStorage`), fixed in the fork 2026-12-05 (`AP_FlashStorage:` commit), an upstream candidate: storage is cut into blocks of 30 bytes (H7 type) or 6 (G4/L4), and storage sizes need not be multiples. A write to the last bytes made a record for a block reaching past the end: `write()` read past the RAM copy, `load_sector()` rejected the record as out of range and `init()` erased all storage at the next boot. Exposed upstream: G4/L4 boards with flash storage and `HAL_STORAGE_SIZE` 800 or 2000 (AP_Periph boards such as HolybroG4_GPS and Sierra-L431, whose single-area layout gives parameters every byte) once parameters reach the last bytes; and the N6 at 32 KB, where Copter's 5262-byte backup area ends at 32768. Not exposed in practice: MatekH743 and the other H7 internal-flash boards, since `AP_Param.cpp` turns the backup off with `STORAGE_FLASH_PAGE`, so nothing reaches the end of the 32 KB layout (the mission area ends at 27506), and the 16 KB layout ends at 16256. The fix pads the last block with zeros when writing and loads only its part inside storage; `examples/FlashTest` covers the whole range again and passes in SITL.
- Endurance (datasheet 17 and 18): 100,000 erase/program cycles, 20 years retention at 55 °C. A sector is erased about once per 3000 records written (128 KB less the header and the 35 KB reserve, 32 bytes a record); a parameter save writes one or two records, and as many again in the backup area. With the two sectors alternating, 100,000 cycles per block come to about 6 x 10^8 records, some 2 x 10^8 parameter saves: about 55 years at 10,000 saves a day. Wear is no limit in practice.

Choices where the documents are silent:

- Read before program instead of J5's RAM bitmap of programmed chunks: no state to lose, and it also refuses chunks left half-programmed by a power loss or written by another tool; the cost is one 32-byte read per record.
- No read-back of a whole block after erase (`verify_sector_erase` puts 256 bytes on the storage thread's stack): E_FAIL is checked, and the read before each program finds any chunk left unerased.
- NOR init: five tries 20 ms apart (as the bootloader), then `panic` as the internal-flash backend does when its storage fails.
- A write failure while disarmed re-initialises storage (erase both sectors, write the RAM copy), at most every 5 s (counted from storage init), as the internal-flash backend does: this is how a record half-programmed at a power loss is cleared. Risk: a power loss between the erase and the end of the rewrite (about 1 s typical, up to 8 s of erase) loses all parameters, as nothing is left in the NOR. So at most three re-inits per boot (review fix): at the next failure writes stop, the console prints `Storage: NOR writes keep failing, writes stopped`, an internal error (`flow_of_control`) is raised, and the dirty lines keep storage unhealthy until a reboot. Changes made after that are lost at the reboot.

## Crash dumps in the NOR

Done 2026-12-05, lifetime reworked after review the same day (builds and QEMU; nothing run on a board). A hard fault in the app writes a CrashCatcher dump to the NOR. From the next boot on it is served as `@SYS/crash_dump.bin` (MAVFTP), AP_Logger copies it to `APM/crash_dump.bin` when there is a microSD, and the arming check reports it. The ARMv8-M capture is in core-m55.md (CrashCatcher on ARMv8-M).

- Region: the last 35 64 KB blocks, 0x3DD0000-0x3FFFFFF (`HAL_CRASHDUMP_NOR_OFFSET`, `HAL_CRASHDUMP_NOR_SIZE` in the Nucleo hwdef).
  - Owner's choice of place (2026-12-05): the top of the NOR, so the free space after storage stays contiguous for logs, and the dump sits at a fixed address that is easy to find.
  - The size fits the dump: the RAM regions of `HAL_CC_MEMORY_REGIONS` are 2,219,008 bytes, plus under 1 KB of registers and fault status, plus a header page. 34 blocks would leave about 9 KB, so 35. `CrashDump_nor.cpp` checks at build time that the regions fit.
  - The owner confirmed the size and the lifetime below (2026-12-06).
- Nothing special about the top blocks (MX25UM51245G v1.6).
  - BP3-BP0 default to 0, unprotected (9-1, Status Register).
  - TB defaults to 0 (top), which only matters with BP set (9-2, Configuration Register).
  - WPSEL is factory 0, BP mode (10-26). The SPBs, which have 4 KB granularity in the top and bottom 64 KB, act only with WPSEL = 1 and default to unprotected (10-27-2).
  - We never write BP, TB or WPSEL; `AP_FlashIface_MX25UM::init` reports WPSEL.
- Addressing: the driver uses only 4-byte address commands (READ4B, PP4B, SE4B, BE4B) and bounds every access to the 64 MB. XSPI2's `DEVSIZE` comes from the hwdef's `mx25um` line. It is 31, a 2^32-byte device (RM0486 `XSPI_DCR1`), so it does not cut off the top of the 64 MB. It is larger than the part, which would be 25; the driver's bounds checks guard the end instead.
- Layout:
  - Page 0 holds the 32-byte header, two chunks, each word with its complement: chunk 0 is the dump size with a magic number; chunk 1 is the image CRCs (`image_crc1`, `image_crc2`) from the app descriptor of the firmware that wrote it.
  - Dump data starts at page 1 (0x3DD0100), in whole 256-byte pages, the last padded with 0xFF.
  - Every 16-byte ECC chunk is programmed once per erase (datasheet 12-1). The header is written last, so a dump cut short has no header.
- At boot (`crashdump_nor_attach`, called by Storage once the NOR is up, before AP_Logger and AP_Arming run): the header is read, read-only.
  - A valid header with this firmware's CRCs is a dump to keep. It is visible from boot, also after a watchdog reboot in flight.
  - Anything else (no header, a cut-short dump, or a dump from other firmware) leaves the region to be checked and erased.
- Lifetime, as H7's dump in internal flash, which only a firmware update erases:
  - A kept dump makes `Util::last_crash_dump_size` non-zero, so the `ARMING_CRSDP_IGN` arming check fails with "CrashDump data detected" until the user sets `ARMING_CRSDP_IGN` = 1 (then it only warns), as on H7.
  - It is erased, while disarmed, when the firmware changes (CRC mismatch at boot) or at the first boot with `ARMING_CRSDP_IGN` already 1. That parameter is read once, after system initialisation (`AP_Param::get`), so setting it keeps the dump readable for the rest of that boot. Once the dump is gone, AP_Arming's `check_reset` sets the parameter back to 0, so the next crash must be acknowledged again.
  - Without the arming check in the vehicle (no `ARMING_CRSDP_IGN` parameter), only a firmware change erases the dump.
- At the fault (`crashdump_nor_start/write/end`, called from CrashCatcher):
  - Writing happens only if the region was found erased while disarmed this boot.
  - Pages are programmed by polling: `AP_FlashIface_MX25UM::fault_program` → `WSPIDevice::transfer_polled` → ChibiOS `wspi_lld_polled_exchange`. There are no interrupts, no OS calls, no bus semaphore and no sleeps.
  - An XSPI transfer still running after a short wait is aborted first (an interrupt-driven transfer cannot finish while the fault handler runs). The NOR's own busy state is then waited out.
  - NOR waits have CPU-cycle deadlines (DWT CYCCNT, which ChibiOS `port_init` starts) of twice the datasheet maximum: 1.5 ms per page program, 4 s behind a storage block erase. The watchdog is patted inside every wait and per page.
  - A full dump is about 8670 pages at 0.15 ms typical (0.75 ms maximum, datasheet 17, tPP), so about 1.3 s typical (6.5 s maximum), plus 0.36 s of transfer at 50 MHz.
  - Breakpoints (`isBKPT`) write no dump.
- Upkeep, in the storage thread when no parameter write is pending and only while disarmed (`crashdump_nor_update`, one step per 1 ms tick):
  - The region is checked 4 KB per tick. Any non-erased block is erased (BE4B, non-blocking) and checked again. The erase's E_FAIL goes to the crash code's own flag (`start_erase_offset` overload), so a storage erase cannot overwrite it.
  - A clean region is ready after about 1.2 s. Erasing all 35 blocks takes about 8 s at 220 ms typical, up to 70 s at the 2 s maximum.
  - Arming while the region is not ready (a dump is kept, or the check or erase has not finished, or failed) sends one GCS warning per arming: "CrashDump: NOR not ready, no dump this flight".
- Why erase ahead while disarmed: a fault then only programs pages and never waits for an erase. Erasing at the fault would take the 35 erases (8 to 70 s) inside the fault handler.
- Reading back: `AP_Filesystem_Sys` lists `crash_dump.bin`, `stat()` gives its size, and `read()` streams it from the NOR because it does not fit in RAM. On arming, AP_Logger logs the file's contents, as it does for the H7 dumps.
- Limits:
  - While a dump is kept, a new crash is not saved (as on H7), and a crash before the region is ready writes nothing.
  - A crash in the second after the acknowledged dump is erased, before AP_Arming (1 Hz) resets `ARMING_CRSDP_IGN`, would be erased at the next boot without being reported.
  - A fault during a 64 KB storage erase waits up to 2 s for it, patting the watchdog.
  - A fault in the middle of a storage page program cuts that program short; the storage code's read-before-program then refuses the chunk and re-initialises.
  - FPSCR and VPR are lost when no FP context was active (core-m55.md).

## Unresolved

- Download buffer 0x34108000 (UM Table 19) vs 0x34180000 (figures, linker scripts). Phase 1 links the dev-boot image at 0x34180400 (UM3234 3.9.2 fig. 8 and ST's linker scripts agree), so the same address serves a later FSBL.
- OTP word that disables serial-boot interfaces: UM says CONFIG_11, RM says CONFIG_2.
- Decided 2026-12-05: the ROM uses XSPI1 swapped to port 2; we use XSPI2 on port 2, as Cube does (XSPI driver above). The bootloader resets XSPI1 and puts XSPI1SEL back at entry, and the ES_28 restore clears XSPI1SEL again before every software reset (J5, Boot flow).
