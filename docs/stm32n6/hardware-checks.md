# Checks waiting for hardware

Everything here is unverified until run on a Nucleo-N657X0-Q. Add a line when a phase leaves something only the board can prove; tick it off with the date when done.

## Before the first power-up

- Boot jumpers for dev boot: JP2 at 2-3 (from ST's README, not the UM).
- Do not run ST examples that burn OTP fuses: build them with `NO_OTP_FUSE` (VDDIO3_HSLV is one-way).

## Phase 1 (ChibiOS on the chip)

- [ ] Image loads into AXISRAM over SWD in dev boot and reaches `main` (CubeProgrammer or ST's GDB server).
- [ ] Clock tree: CPU 600 MHz from HSE 48 MHz (MCO or timer measurement).
- [ ] ChibiOS RT test suite passes over USART1 VCP (PE5/PE6).
- [ ] FPU context switch with FP use in several threads (passes on QEMU); FPDSCR reads 0x00040000 after startup (QEMU always reads LTPSIZE 4, so only the board proves the crt0 fix).
- [ ] RT suite with ArduPilot's kernel debug options on the ALT port (passes on QEMU).
- [ ] Stack overflow in a thread reaches ArduPilot's non-fatal report (`PORT_ENABLE_THREAD_PSPLIM` FALSE; passes on QEMU).
- [ ] Idle WFI does not stop the system tick (LPEN bits). Phase 1 sets no sleep clocks: keep WFI in idle off until they are.
- [ ] Secure CPU reaches USART1/TIM2/GPIO through secure aliases with RIFSC at reset (Phase 1 relies on reading RM 6.3.2 / Table 79).
- [ ] DWT CYCCNT counts in secure state (all clock-setup timeouts use it); recheck when booting from flash with debug closed.
- [ ] HSE starts within the 2 ms delay (ST's example allows up to 100 ms).
- [ ] Red LED is on PG10 (from our notes only; green PG0 and blue PG8 confirmed by ST's headers).
- [ ] MPU has 16 regions on this silicon (MPU_TYPE.DREGION).
- [ ] Cache line size: read CCSIDR (assumed 32 bytes).
- [ ] DBGMCU IDCODE value on this silicon (ES_6).

## Phase 2 (DMA, MPU, caches)

- [ ] GPDMA and HPDMA move data into AXISRAM with RIF set (silent drop otherwise).
- [ ] Which RAMs each DMA reaches (no table in the RM; reading of RM 2.1.2 Figure 1 in memory-security.md).
- [ ] Non-cacheable MPU region behaves with D-cache on.

SPI and I2C (2026-12-05, peripherals.md "SPI and I2C"):

- [ ] Kernel clocks: RCC_CCIPR4 reads I2C1-4SEL = 5 and RCC_CCIPR9 SPI1-6SEL = 5 after startup, and hsi_div_ck is 64 MHz (HSIDIV /1).
- [ ] SPI loopback on SPI5 (wire D11 MOSI to D12 MISO): full-duplex, send-only and receive-only transfers return the right bytes with D-cache on, in both modes 0 and 3. A receive-only transfer clocks out 0xFF (SPIv4 fill word in `.dma3`, AHBSRAM).
- [ ] SCK rate on a scope or with `HAL_SPI_CHECK_CLOCK_FREQ`: 2 MHz and 16 MHz requests give exactly 2 and 16 MHz (64 MHz / 2^n).
- [ ] ICM-42688 breakout on SPI5 (CS D10) is found at boot and gives sane samples; the RX and TX channels (GPDMA1 ch 9 and 1) run with RIF and the secure DMA mode.
- [ ] An SPI error or timeout recovers: the next transfer works after the v2 abort path (pull MISO, or stall with a debugger).
- [ ] I2C1 after the bridge change (SB2/SB4 on, SB3/SB5 off): the BMP280 breakout at 0x76 is found at boot and reads with DMA (GPDMA1 ch 3) and D-cache on.
- [ ] SCL on a scope at 100 and 400 kHz with TIMINGR 0xF0421115 and 0x7032060B: frequency (expected 91-98 kHz and 320-394 kHz depending on rise time), tLOW/tHIGH at least 4.7/4.0 µs and 1.3/0.6 µs, data hold and setup.
- [ ] ES0620 I2C ES_8: fixed in I2Cv4 (peripherals.md); board check under "`@SYS/flash.bin`, I2C ES_8, MCU monitoring" below.
- [ ] Secure CPU and secure DMA reach SPI5 and I2C1 with RIFSC at reset (no silent drop).

## Phase 3 onwards

- [ ] `Tools/scripts/stm32n6_devboot_load.sh` works in dev boot: CubeProgrammer HOTPLUG connect and halt, the RAMCFG read-backs show `SRAMSD` clear, `RCC_MEMENR` reads back with bits 0-3 and 10 set, the `.bin` verifies at 0x34200000, and `-g` starts it (takes MSP and PC from the vector table?). Never read AXISRAM3-7 before the enable: it freezes the system until a power cycle (RM0486 14).
- [ ] AXISRAM7 (CACHEAXI RAM) works as plain RAM with only `CACHEAXIRAMEN` set and `CACHEAXI_CR1.EN` 0 (RM says so; whether `CACHEAXIEN` in AHB5ENR is also needed is not stated). Only matters once the image passes 1792 KB.
- [ ] `stm32_clock_init()` switching AXISRAM3-6 on again leaves the code already loaded there intact, and switching the system bus clocks (sysd/IC11 feeds AXISRAM3-6) while running from them does not glitch.
- [ ] `SystemCoreClock` reads 600000000 once `main` runs (initialized data since the Phase 3 fix).
- [ ] IWDG starts with no RCC enable bit and a watchdog reset is reported as such (`RCC->RSR` flags, `watchdog.c`).
- [ ] ArduPilot boots and talks MAVLink over the VCP.
- [ ] ES_28 clock-mux restore makes software reset reliable.
- [ ] MX25UM51245G works through `AP_FlashIface` in octal DTR.
- [ ] Flash reads `C2 80 3A`, and CR2 0x40000000 shows the default-mode OTP bits unburned (powers up in 1-line).
- [ ] Highest XSPI 1-line clock without the HSLV fuse; 2 MB copy time.
- [ ] Boot ROM loads an unsigned (`-nk`) FSBL from flash (with our header: Phase 4, bootloader as FSBL).

## Phase 4 (XSPI driver)

Values and sources in peripherals.md (XSPI) and boot.md (XSPI driver). Never burn `HSLV_VDDIO3`; never leave the flash in octal mode.

- [ ] Meter, board unpowered: flash RESET# (U3 ball A4) goes only to TP7, not to NRST or an MCU pin. If so, a stuck flash can only be reset by `66h`+`99h` or a power cycle.
- [ ] At FSBL entry (flash boot, debugger attached at the first instruction) and at `main` in dev boot: dump `RCC_CCIPR6` (0x56028158 secure), `XSPIM_CR` (0x5802B400 secure), `RCC_AHB5ENR` and `XSPI1_CR`. Expected from the ROM: XSPI1 enabled and swapped to port 2 (`XSPIM_CR.MODE` 1); record XSPI1SEL. After `wspiStart`: `XSPIM_CR` 0, CCIPR6 XSPI2SEL 2, XSPI1SEL unchanged, `RCC_IC3CFGR` 0x00170000, `RCC_DIVENR.IC3EN` 1, `PWR_SVMCR3.VDDIO3SV` 1 and `VDDIO3VRSEL` 0.
- [ ] JEDEC ID: `wspiReceive` of `9Fh` (1-line command and data, 3 bytes) returns `C2 80 3A`, with `MTYP` Macronix, `DEVSIZE` 31 (the Nucleo hwdef; see peripherals.md, XSPI), prescaler 1 (50 MHz). Scope PN6: 50 MHz clock, NCS (PN1) high between commands.
- [ ] 50 MHz 1-line reliability in degraded I/O mode (VDDIO3VRSEL 0 with 1.8 V pads): read the first 2 MB with `0Ch` (8 dummy cycles) 100 times and compare CRCs; watch edges on PN6/PN3 with a scope. If it fails, note the highest prescaler that works.
- [ ] Interrupt paths: a read longer than 64 bytes (FIFO refills, `Vector2EC` fires several times), a read of 1-3 bytes, a page program of 256 bytes (write FIFO refills; if the CPU is held off, the XSPI should stall the clock rather than underrun: the RM does not say, so check the written data), a command without data (`06h` WREN completes and `05h` shows WEL), and an address beyond DEVSIZE (TEF: `wspiReceive` returns an error, the next command works; needs a test config with DEVSIZE 25, as the hwdef's 31 covers every address).
- [ ] `wspiStop` then `wspiStart` again, and `wspiStart` in READY state with a new prescaler: commands still work.

## Phase 4 (WSPIDevice and `AP_FlashIface_MX25UM`)

Run `examples/mx25um_test` on the Nucleo (`./waf --targets examples/mx25um_test`, loaded in dev boot like the app; output on the console). It runs once, 3 s after start. Driver and device values in peripherals.md (XSPI). It never writes CR2, the status register or the security register, and never erases below 0x400000.

- [ ] ID through `WSPIDevice`: prints `init OK, ID C2 80 3A` (RSTEN/RST, then RDID through `hal.wspi->get_device("mx25um")`). Record the DCR1 value from the debugger: MTYP 1, DEVSIZE 31, CSHT 2, CKMODE 0; DCR2 prescaler 0 (divide by 1).
- [ ] CR2 read back: `CR2[0x0]` low bits 00 (SPI mode) and `CR2[0x40000000]` low bits 11 (DEFSOPI#/DEFDOPI# unburned: boots in 1-line). Repeat after the erase/program step and after a power cycle; the values must not change.
- [ ] Erase, program and verify of the scratch block 0x400000-0x40FFFF: erase prints OK with E_FAIL 0 and a time near 220 ms (BE4B typical; 2000 ms max), the 256 page programs pass P_FAIL and read back, the second erase leaves the block at 0xFF. Note the program time (256 pages, typical 0.15 ms each).
- [ ] 2 MB read time (READ4B `13h`, 1-line, 50 MHz, 4 KB per command): expected a little over 0.34 s (2 MB x 8 bits / 50 MHz) plus the per-command and interrupt overhead. Record it; it is the bootloader's copy time with this driver.
- [ ] No `MX25UM: WPSEL set` line at init (WPSEL is OTP; if set, block protection may refuse program and erase, shown as P_FAIL/E_FAIL).
- [ ] Reset during an erase (press reset in the ~220 ms erase window, a few tries): after the restart `init` still reads the ID within its 100 ms wait.

## Phase 4 (bootloader as FSBL, J4 build)

Build and programming in boot.md (Bootloader as FSBL). These checks prove the ROM takes the bootloader and it runs; the J5 boot flow has its own list below. Run them with the J5 `_bl.bin` (now in `Tools/bootloaders/`; the J4 image could not program or start the app).

- [ ] Program `Tools/bootloaders/Nucleo-N657X0-Q_bl.bin` at 0x70000000 with CubeProgrammer and the external loader in dev boot (the boot.md CLI line is untested: fix it here if it needs other options), read it back and compare.
- [ ] The ROM accepts our header with zero padding (ST writes random bytes at 0xA8-0x23F): flash boot (JP1 1-2, JP2 1-2), power cycle; a debugger attached afterwards (HOTPLUG) finds the PC in the bootloader (0x3418xxxx) and 0x34180000 holds the header. If the ROM falls through to serial boot instead (USB DFU 0483:DF11 appears), compare the image with `STM32_SigningTool_CLI -bin unpatched/AP_Bootloader.bin -nk -of 0x80000000 -t fsbl -hv 2.3` output.
- [ ] Bootloader runs in flash boot: the green LED (PG0) blinks; USB CN8 enumerates as `Nucleo-N657X0-Q-BL` (VID/PID 1209:5741) and `Tools/scripts/uploader.py --identify` reports board ID 1178, flash size 2097152 on USB and on the VCP (USART1, 115200). Chip ID and description: J5 list below.
- [ ] Bootloader state at `main`: MSP in DTCM (0x30000600 at reset), `.data` at 0x34064000 intact, nothing written to 0x34100000-0x34106000 (compare the ROM context before and after).
- [ ] The same ELF loaded in dev boot at 0x34180400 (`Nucleo-N657X0-Q_bl.elf`) behaves the same, for debugging without reflashing.

## Phase 4 (bootloader boot flow, J5)

Flow and choices in boot.md (Boot flow). Start from the Phase 4 FSBL checks above (bootloader programmed, flash boot). Debug output: `BOOTLOADER_DEBUG` in `support.cpp` sends `uprintf` to a UART.

- [ ] Entry state: `stm32n6_boot_ccipr6` (symbol in `_bl.elf`, AXISRAM1) holds `RCC_CCIPR6` as the ROM left it: record it (ES_29; expected XSPI1SEL non-zero if the ROM clocked XSPI1 from another source). After `__early_init`: `RCC_CCIPR6` XSPI1SEL 0, `XSPIM->CR` 0 (direct mode), XSPI1 clock off (`RCC_AHB5ENR.XSPI1EN` 0).
- [ ] NOR init: `uploader.py --identify` works and the bootloader reaches its loop without delay (a failed `nor.init()` costs 5 x 20 ms and then every flash call fails). Chip ID: `uploader.py` (or MAVLink `AUTOPILOT_VERSION` from the bootloader) shows DEV_ID 0x486 with REV_ID 0x0200 on rev B ('2', "STM32N6x5/x7"); compare 0x18001004 read by the debugger. If the read faults (no access to the ROM region), `get_mcu_id()` needs another source.
- [ ] Upload: `Tools/scripts/uploader.py build/Nucleo-N657X0-Q/bin/arducopter.apj` on USB (and once on USART1, 115200) erases, programs and verifies (CRC) without error, then boots the app. Record the erase time (32 blocks; about 7 s typical, 64 s at the datasheet maximum; `uploader.py` waits 70 s for this board) and the program time. Read NOR 0x100000-0x10001F back with CubeProgrammer: the first 32 bytes match the image (the lead words written once at `PROTO_BOOT`).
- [ ] ECC: after an upload, the NOR's ECC status and failure-address registers (MX25UM datasheet, ECC section; the driver does not read them yet) show no chunk with ECC off and no error. Upload the same image again (no `--force-erase`): the erase and program pass. Then once with `--force-erase`.
- [ ] Copy and check: a power cycle with the app in NOR boots it (green LED pattern of the app, USB enumerates as the app). Record the time from reset to the jump (2 MB copy, expected about 0.35 s plus overhead). After the copy `RCC_MEMENR` bits 0-3 and 10 set.
- [ ] Bad image: corrupt one byte of the NOR app (CubeProgrammer, then power cycle): the bootloader stays in the bootloader with LED_BAD_FW and `uploader.py` can reload.
- [ ] Jump state, halted at the app's `Reset_Handler`: VTOR 0x34200000, MSP = word 0 of the image, CONTROL 0, `MPU_CTRL` 0, `MSPLIM`/`PSPLIM` 0, `CCR` DC and IC clear, no NVIC enables (`NVIC_ISER*` 0), USB OTG1 and XSPI2 in reset state (`XSPI2->CR` EN 0), the flash still in 1-line SPI (`CR2[0x0]` low bits 00).
- [ ] ES_28 on reboot: from the app, MAVLink reboot (and reboot-to-bootloader) with USB connected: the ROM boots again each time (10 times in a row). Halted at `NVIC_SystemReset` in `Scheduler::reboot`: CCIPR6 OTGPHY1CKREFSEL 0, CCIPR13 USART1SEL/USART2SEL/UART4SEL/UART5SEL 0, `RCC_CCIPR7` (0x5602815C) RTCSEL bits 9:8 = 0x2, `RCC_SR` (0x56028004) LSIRDY bit 0 set.
- [ ] RTCSEL after reboot: after a MAVLink reboot from the app, `RCC_CCIPR7` reads RTCSEL 0x2 in the bootloader and again in the app (the J5 code had left 0, no clock, before the reset).
- [ ] RTC across an app reboot: the port never starts the RTC (`RCC_APB4ENR1.RTCEN`, 0x56028274 bit 16, is reset by every system reset and nothing sets it): check it reads 0 in the app, so the RTC has nothing to keep across a reboot. What must survive is in the backup domain: `TAMP_BKP0R` (fast-boot magic, 0x56004500: secure TAMP 0x56004400 + 0x100) holds the value `Scheduler::reboot` wrote, and a reboot-to-bootloader stays in the bootloader. If the RTC is ever used, recheck that it keeps counting across a reboot with RTCSEL left at 0x2.
- [ ] TCM split apply-and-reset: build bootloader and app with `TCM_SIZE_KB 256 256`, power cycle: the bootloader writes 0x99, resets once (`RCC_RSR.SFTRSTF` then set) and the app starts with ITCMCR.SZ/DTCMCR.SZ 0x9. Then a bootloader built for `64 128` without a power cycle: it refuses the app (LED_BAD_FW, "power-cycle the board") and does not reset in a loop; after a power cycle it boots.
- [ ] Watchdog or hard fault in the app: the bootloader comes back and starts the app again (or stays, per `AP_FASTBOOT`), with no hang reading the app RAM.

## Phase 4 (parameter storage in the NOR, J6)

Design in boot.md (Parameter storage in the NOR). Start with the app booting from the NOR (J5 list above); the console is USART1.

- [ ] First boot on the old content of 0x300000: console shows `Storage: Using NOR sectors at 0x300000 and 0x320000` and `Initialised Storage type=4`; no `MX25UM:` error and no `Storage: NOR ECC status` line. Time the boot: a blank or foreign region (or the J6 16 KB layout, whose second sector header sat at 0x310000) is erased (four blocks, about 0.9 s typical, 8 s at most).
- [ ] A parameter survives a reboot: set one (e.g. `SERIAL1_BAUD`) from the GCS, reboot from MAVLink, then power-cycle: it reads back each time. Then upload the app again with `uploader.py`: the parameter is still there (the bootloader never touches 0x300000).
- [ ] Forced sector switch: change parameters until both sectors have filled once (about 7000 records: a script setting a parameter about 3000 times, each save also writing the backup area, or uploading a 700-point mission several times). Watch the main loop during the switch (PM log, loop time; the erase of a two-block sector runs in the storage thread, about 0.44 s, 4 s at most). Reboot: all values are there. CubeProgrammer read of 0x300000-0x33FFFF: one sector's header in use (`F1 FF FF FF 62 5B 68 51` at its start, `F2 FF FF FF 62 5B 68 51` at +0x20; sectors at 0x300000 and 0x320000), the other available.
- [ ] Erase refused while armed: arm on the bench (props off, arming checks as needed), write parameters until a switch needs an erase: writes stop, storage reports unhealthy after 2 s, nothing is erased (the NOR content stays the same). Disarm: the erase runs and the waiting lines are written; values survive a reboot.
- [ ] ECC: after the switch test, the boot console prints no `NOR ECC status` line (CR2 0x800 read after the load; bit 6 is a chunk programmed twice). Cross-check once with `examples/mx25um_test` style reads of CR2 0x800 right after reading the storage blocks.
- [ ] Load time at boot with both sectors used (console timestamps around `Initialised Storage`): each record costs two reads with a status poll each, about 16000 commands for two full 128 KB sectors; estimate under a second (unmeasured).
- [ ] 32 KB layout and backup: after a parameter change and a reboot, the parameter backup area (StorageManager `StorageParamBak`, the last 5262 bytes) holds the same values (`@SYS` or a debugger read of `storageDriver`'s RAM copy at offsets 27506-32767), and the last bytes up to 32767 survive a reboot (the AP_FlashStorage last-block fix).
- [ ] Re-init limit: with a debugger, make `_extflash_program` fail (e.g. break and force its return false) while disarmed: the console shows `Storage: failed at ... - re-init 1` at most three times, 5 s apart, then `Storage: NOR writes keep failing, writes stopped`, an internal error (flow_of_control) in the GCS, storage unhealthy; no further erases.
- [ ] Storage thread stack: `@SYS/threads.txt` (MAVFtp) after the switch test shows the storage thread's free stack (2048 bytes given, about 1.2 KB expected at the deepest path).
- [ ] Power loss while writing: cut power while parameters are being written in a loop; after the restart the values load (a half-programmed record is refused, logged as `Storage: failed at ... re-init`, and storage is rewritten while disarmed). Do not cut power during that rewrite: a power loss between its erase and its end loses all parameters (boot.md).

## Phase 4 (crash dumps in the NOR)

Design in boot.md (Crash dumps in the NOR), capture in core-m55.md (CrashCatcher on ARMv8-M). Start with the app booting from the NOR. Force a fault with a debugger (set the PC of a thread to an address in the 0xF0000000 range, or write a `udf` into a function that runs on demand), or with a test build that dereferences a bad pointer on a parameter change.

- [ ] Region ready: on a board whose region at 0x3DD0000 holds old data, the first disarmed boot erases it (35 blocks, about 8 s typical). A CubeProgrammer read of 0x3DD0000-0x3FFFFFF afterwards is all 0xFF. Parameter writes during the erase still complete (they wait in the same thread).
- [ ] Dump after a fault: about 2 s after the fault the watchdog (or the reset in `CrashDump.cpp`) restarts the board. The next boot lists `@SYS/crash_dump.bin` (MAVFTP) with a size of about 2.2 MB.
  - The file starts with the CrashCatcher signature `63 43` ("cC").
  - With a microSD, `APM/crash_dump.bin` appears and the GCS shows "Saved crash_dump.bin".
  - CrashDebug (`arm-none-eabi-gdb` with `CrashDebug --elf arducopter --dump crash_dump.bin`) shows the faulting PC, LR and stack of the forced fault.
  - `g_crashCatcherArmv8m` reads EXC_RETURN 0xFFFFFFED (FP used) or 0xFFFFFFFD, and MSPLIM and PSPLIM are plausible.
- [ ] Arming check: with the dump present, pre-arm fails with "CrashDump data detected". After `ARMING_CRSDP_IGN` = 1 the vehicle arms with that text as a warning, and the GCS also shows "CrashDump: NOR not ready, no dump this flight".
- [ ] Kept across boots: power-cycle twice with `ARMING_CRSDP_IGN` = 0. The file is still listed with the same size each time, and the region is not erased (no erase time at boot, header at 0x3DD0000 unchanged).
- [ ] Acknowledged: set `ARMING_CRSDP_IGN` = 1 and reboot. The console shows "CrashDump: acknowledged, erasing", the region is erased while disarmed, the file disappears, and `ARMING_CRSDP_IGN` reads 0 again a second or so later.
- [ ] Firmware update: with a dump present, upload a different build. The first boot prints "CrashDump: dump from other firmware, erasing", the file is not listed, and the region is erased.
- [ ] Watchdog reboot in flight: arm (with `ARMING_CRSDP_IGN` = 1 and an erased region), force a fault. After the watchdog reboot (still armed), `@SYS/crash_dump.bin` is listed right away, and AP_Logger reports it at about 5 s.
- [ ] ECC: after a dump, CR2 0x800 (ECC status) shows no double-programmed chunk (bit 6) when the dump is read back.
- [ ] Fault timing: time from fault to reset (scope on a GPIO toggled in `crashdump_nor_start`, or the console). Expected about 1.7 s typical (8670 page programs plus the transfer). The watchdog must not fire before the header is written; with `BRD_OPTIONS` watchdog on, check both.
- [ ] Fault during NOR activity: force a fault while parameters are being written (loop on a parameter set). The dump is still complete, and the storage loads at the next boot (a cut record is refused and rewritten).
- [ ] Fault during a storage block erase: force a fault just after a storage sector switch (a 64 KB erase, up to 2 s). The watchdog does not fire during the wait (it is patted), and the dump follows the erase.
- [ ] Armed boot: arm right after boot (before the region check ends, about 1.2 s). The GCS shows "CrashDump: NOR not ready, no dump this flight" once (not again until the next arming). Force a fault: no dump is written, and the board resets normally.
- [ ] ES_28 on the crash reset: after the dump, the ROM boots again (no hang at reset with USB connected), both with the watchdog on (`BRD_OPTIONS`, watchdog reset) and off (`NVIC_SystemReset`).

## `@SYS/flash.bin`, I2C ES_8, MCU monitoring

- [ ] `@SYS/flash.bin` over MAVFTP: the size equals the app `.bin` from the build (`build/Nucleo-N657X0-Q/bin/arducopter.bin`), and the bytes are identical (`cmp`). It reads the running image at 0x34200000.
- [ ] I2C bus-error recovery (ES_8): run the BMP280 on I2C1 for an hour. `I2C_BUS_ERROR` failures and retries stay at zero; before the fix, spurious BERRs would have shown as retries. With a debugger, a breakpoint on the BERR clear in the I2Cv4 interrupt shows whether spurious BERRs occur at all; transfers in progress complete normally.
- [ ] MCU temperature: `MCU.MTemp` in the log (and the `MCU_STATUS` MAVLink message) reads room temperature plus a few degrees at idle (25-45 °C on the bench), and rises with load or a warm air blower. Compare against a thermocouple on the package.
- [ ] VREFINT: `MCU.MVolt` (and `MVmin`/`MVmax`) reads 1.80 V ± 3 % on the Nucleo (VREF+ is VDDA1V8). Log the fuse value: `n6_vrefint_cal` (debugger) should lie in 1640-2000, near 1820; if it fell back to 1820, the fuse read failed (check BSEC SRLOCK and OTPSR).
- [ ] DTS registers: `DTS_Sensor0->TSSDIFDONER` SMPL_DONE set and `TSSDIFDATAR` changing between reads, with TYPE and FAULT clear and bits 15:12 zero (the code keeps TS_DATA[11:0]).

## Phase 3 memory (TCM, caches, MPU)

- [ ] `SYSCFG_CM55TCMCR` (0x56008008) reads 0x00000087 in dev boot after power-on, i.e. the boot ROM has not written it, and is writable then (with `RCC_APB4ENSR2` bit 0 set first).
- [ ] Writing 0x99 then a system reset (`-rst`) gives ITCMCR.SZ 0x9 and DTCMCR.SZ 0x9 (0xE001E010/14), FLEXRAM gone, and 256 KB at 0x10000000 and 0x30000000. Then a second write is ignored, and the loader stops with "power-cycle the board".
- [ ] Which resets keep the split: NRST, software, watchdog (expected: all); a VDD power cycle with VBAT kept (the register is reset by the VSW domain's power-on reset only, RM 14.5.1).
- [ ] ITCMCR.EN and DTCMCR.EN at reset in dev boot and flash boot (INITTCMEN pin, PM0273 6.8.5; not documented for the N6). crt0 sets them before any stack use (`CRT0_TCM_ENABLE`), so this only tells whether that was needed. Also: what a CPU access to 0x30000000 does with DTCMCR.EN 0 (M-AXI: loops back to the TCM, or bus error?).
- [ ] Debugger start (`-g`) with the initial MSP in DTCM (vector 0 = 0x30000600): loading MSP touches no memory, and crt0 enables the TCMs before the first push, so this only matters if a fault hits in the first instructions (its stacking would go to a possibly disabled DTCM: lockup, not a clean fault). Check `-g` starts at `Reset_Handler` from vector 1, not at 0x34200000 itself, and that halting there shows DTCMCR.EN.
- [ ] Extended TCM (above 64/128 KB) works at 600 MHz with the wait-state disable bits left clear (DS14791 Table 25).
- [ ] An image linked for another split stops in `stm32n6_tcm_check()` (debugger shows the PC there) instead of crashing in the ITCM copy.
- [ ] Interrupts run from ITCM: the copy at 0x10000400 matches the image, and the I-cache is coherent after it.
- [ ] Null pointer writes: 0x0 is the ITCM's non-secure alias; does a secure write to 0x0 reach ITCM (it would corrupt nothing, as code starts at +1 KB, but no fault either)?
- [ ] D-cache on: DMA through AHBSRAM (MPU region 5, non-cacheable) and through cacheable AXISRAM with bouncebuffer cache maintenance; DMA3 link lists at 0x38000000 are read correctly.
- [ ] GPDMA1 reach to DTCM and ITCM (RM shows only HPDMA1's AXI port and the NPU; TCM is not flagged DMA-capable until this is known).
- [ ] AHBSRAM's 31 KB is enough for the DMA heap once SPI, I2C, UART and SD use DMA (H7 has 64 KB SRAM4 + SRAM1-3); otherwise mark AXISRAM non-cacheable windows too.
- [ ] `--debug` build: D-cache off and debugger memory views correct (ES_17).
- [ ] Measure for the TCM decision: CPU load and loop time at 64/128 and 256/256, and with more hot code in ITCM.

## Phase 5 (backup registers, ADC, RNG)

Values and sources in peripherals.md (ADC, RNG, RTC backup registers).

- [ ] Backup registers: write BKP0-19 from ArduPilot, then a software reset and a watchdog reset; the values survive (`TAMP->BKPxR` at 0x56004500 + 4x, secure alias), the watchdog report after the reset shows the saved data, and fast reboot skips the delay.
- [ ] After a reset `PWR_DBPCR.DBP` reads 0 and is 1 after the first write; `TAMP_SECCFGR.BHKLOCK` (bit 30) is 0 in dev boot and flash boot (else BKP0-7 read 0); `TAMP_SR` shows no tamper flags (with one, all backup registers read 0).
- [ ] ES0620 ES_20: nothing in ArduPilot or the dev-boot loader sets `RCC_BDCR.VSWRST`.
- [ ] RNG: `RNG_CR` reads 0x00F00D04 (config C and RNGEN) and `RNG_HTCR` 0x0000AAC7 after `__late_init` (configuration C on purpose: AN4230's N6 values 0x08F00D00/0x6A93 are for a 48 MHz RNG clock, peripherals.md RNG); `RNG_SR` has no SECS/CECS and SEIS/CEIS stay clear over a long run (CED is 0, so clock error detection is on); `stm32_rand_generate_blocking()` returns varying values; seeds (e.g. MAVLink signing, `AP_Math::get_random16`) differ between boots.
- [ ] ADC start: `adcStart` returns, `ADC1->CALFACT` holds a small non-zero factor (CALADDOS bit 31 usually 0), `ADC1->CR` shows ADEN with ADCAL clear, and the conversions keep running (DMA GPDMA1 ch 1, circular).
- [ ] ADC readings: a known voltage (0, 1.0 and 3.0 V from a supply, through a resistor) on A0 and A1 reads within 2 % as `BATT_VOLTAGE` and `BATT_CURRENT`. This checks the 1.84 scale (divider and follower gain read from the schematic text) and VREF+ = 1.8 V. With the pins open, note the reading (the follower should pull to a defined level).
- [ ] ADC kernel clock: `RCC_CCIPR1` ADC12SEL 5 and ADCPRE 1 (32 MHz); conversion rate matches 47 µs per channel.

## Phase 5 (SDMMC)

Values and sources in peripherals.md (SDMMC). Needs a 3.3 V microSD breakout on Morpho CN3 (nucleo.md). Run on a release build (D-cache on), not `--debug`.

- [ ] Supply and pins: CN3 pin 31 (VDDIO5) measures 3.3 V; `PWR_SVMCR2.VDDIO5SV` 1 and `VDDIO5VRSEL` 0; PC2/PC3/PC4/PC5/PC0/PE4 in AF11 with pull-ups on CMD and D0-D3.
- [ ] Clock and RIF read back after boot: `RCC_CCIPR8.SDMMC2SEL` 0 (HCLK), `RCC_AHB5ENR.SDMMC2EN` 1 once the card is started; RIFSC (secure 0x54024000) `RISC_SECCFGR1` (+0x14) and `RISC_PRIVCFGR1` (+0x34) bit 22 set, `RIMC_ATTR3` (+0xC1C) 0x310.
- [ ] Card init and speed modes: identification at 400 kHz (`SDMMC2_CLKCR` CLKDIV 250, CK on PC2 by scope), then CLKDIV 4 (25 MHz) or 2 (50 MHz, high speed, for cards that support it); the boot console shows "Successfully mounted SDCard (slowdown=0)". Repeat with an SDHC and an SDXC card. If 50 MHz fails over the breakout wires, note the lowest `BRD_SD_SLOWDOWN` that works.
- [ ] IDMA with the D-cache on: write a file and read it back (log download from the GCS and compare, or a Lua script that writes, reads and compares patterns), with transfer sizes that are and are not multiples of 32 bytes; no corrupt or stale data. Check the bounce buffer (`SDCD2.bouncebuffer->dma_buf`) is in AXI SRAM (0x34...), not AHBSRAM (0x38...).
- [ ] RIF with no silent drops: after transfers `SDMMC2_STA.IDMATE` (bit 27) is 0 (the driver does not treat it as an error, so check by hand), IAC (secure 0x54025000) `ISR0-4` (+0x80) show no new flags, and data read from the card is not zero-filled. Optional negative test: clear `RIMC_ATTR3.MSEC` from the debugger and confirm reads come back as zeros or IDMATE, which proves the setting matters.
- [ ] No card: boot completes without hanging, logging reports no SD card; inserting a card and rebooting mounts it.
- [ ] Log write throughput: `LOG_BACKEND_TYPE` 1 (file), `LOG_DISARMED` 1, `LOG_FILE_RATEMAX` 0; the `DSF` messages show no dropped blocks (`Dp` 0) and the write rate; record kB/s and compare with an H7 board at the same settings. Also time a large log download over USB.
- [ ] Interrupt: `Vector2FC` (SDMMC2, IRQ 175) fires during transfers; no spurious SDMMC1 interrupt.

## Phase 5 (USB, FDCAN)

Values and sources in peripherals.md (USB and FDCAN).

- [ ] PHY lock and core reset: after `usbStart`, `RCC_CCIPR6` shows OTGPHY1CKREFSEL 1, `RCC_HSECFGR.HSEDIV2SEL` 1, `USBPHYC_CR` (0x5803FC00) FSEL 010, the three AHB5 resets released, and `GRSTCTL` (0x58040010) with CSRST clear and AHBIDL set; the bounded waits did not time out (break on their `return`). Also read `GRSTCTL.CSRSTDONE` (bit 29): if it stays set, check whether it must be cleared by hand (RM0486 73.14.5).
- [ ] Enumeration on a PC through CN8 with the TCPP03 untouched (PA7 low): the PC supplies VBUS, the device enumerates at full speed as a CDC ACM port with ArduPilot's VID/PID, and MAVLink runs on it as SERIAL0. Check `DSTS.ENUMSPD` is 01 (FS on the HS PHY) and `GUSBCFG.TRDT` 9 after ENUMDNE; long transfers (log download, parameter fetch) show no data loss with TRDT 9.
- [ ] VBUS forced valid (ES_4): unplug and replug the cable; the device re-enumerates without a reboot (no VBUS sensing: watch for a stuck session after unplug).
- [ ] Secure access with RIFSC at reset values: the secure CPU reads and writes OTG1 (0x58040000) and USBPHYC through the secure aliases, and the OTG core's FIFO accesses work (no silent drops).
- [ ] OTG during WFI: with idle WFI on, USB keeps working (OTG1LPEN and OTGPHY1LPEN set in `RCC_AHB5LPENR`).
- [ ] Reboot after USB use: a reboot from the GCS while USB is connected (ArduPilot does not stop USB, OTGPHY1CKREFSEL is still 1) boots again through the boot ROM (ES_28); repeat ten times, in dev boot and later flash boot. If it fails, the Phase 4 ES_28 restore must cover OTGPHY1CKREFSEL.
- [ ] USB33SV: `PWR_SVMCR3` bit 10 set after `usbStart`; ES_35 says USB33RDY may not reflect the supply, note its value.
- [ ] FDCAN kernel clock: `RCC_IC19CFGR` reads IC19SEL 0 (PLL1) and IC19INT 14, `RCC_DIVENR.IC19EN` 1, `RCC_CCIPR3.FDCANSEL` 2; bit timing at 1 Mbit/s matches 80 MHz (scope on PH2, or a second node).
- [ ] FDCAN1 without a transceiver: set `CCCR.TEST` and `TEST.LBCK` (internal loopback, with `CCCR.MON` for no TX pin activity) from a debugger or a test build; a frame sent is received in RX FIFO0, and the IT0/IT1 interrupts (`Vector310/314`) fire.
- [ ] FDCAN1 on a bus: a transceiver on PD0 (RX, Arduino D2) and PH2 (TX, Morpho) with a DroneCAN node: node seen, CAN FD frames at the default bitrates.

## Phase 6 (gyro FFT)

Helium by default, scalar with `define HAL_DSP_HELIUM 0` (README Phase 6). Checked on QEMU only: FFT numbers and instruction counts (`Tools/qemu_fft_m55`), MVE context switching (core-m55.md). Needs a gyro (the ICM-42688 on SPI5).

- [ ] VPR at thread start (ChibiOS `2555d6f2d`): break in a newly created thread's entry (`__port_thread_start`) and read VPR (`info registers vpr` in GDB, or `VMRS r0, VPR` in a test build; on QEMU only the frame word shows it, core-m55.md): 0, not 0x55555555. Optional negative test on the old ChibiOS commit `2ee6a2ea6` shows what a thread does in a VPT block.
- [ ] FFT starts: `FFT_ENABLE` 1, reboot; no "Failed to allocate" or "FFT self-test failed" message, and `FFT_WINDOW_SIZE` 64 (the default here, as on the H7) passes the arming self-test; then 128, 256 and 512.
- [ ] Log messages: `FTN1` (average peak `PkAvg`, bandwidth, SNR, health, cycle time `Tc`) and `FTN2` (per-peak frequency, bandwidth, SNR, energy) appear in the log: Copter writes them at 10 Hz with the CTUN bit of `LOG_BITMASK`, at loop rate with bit 21 (FTN_FAST). (`FTN3` is SITL-only.)
- [ ] Known frequency: drive one motor (prop off) at fixed throttle, or hold a vibration source of known frequency against the board, and compare `FTN1.PkAvg` with the frequency from ESC telemetry or a tachometer; within one bin (sample rate / window size).
- [ ] Notch tracks: `INS_HNTCH_ENABLE` 1, `INS_HNTCH_MODE` 4 (Dynamic FFT), `INS_HNTCH_REF` 1; the notch centre in the log follows `FTN1` as the motor speed changes.
- [ ] CPU time, Helium and scalar fallback (`define HAL_DSP_HELIUM 0`): `FTN1.Tc` (one frame's analysis, µs) for windows 32 to 512; build with `DEBUG_FFT 1` (`AP_HAL_ChibiOS/DSP.h`) and record the per-step timers next to the H7 figures in `DSP.cpp`'s comments and the QEMU instruction counts (`Tools/qemu_fft_m55/README.md`); record the fast-loop load (`PM` messages: `NLon`, `MaxT`, `Load`) with FFT off, Helium and fallback. The N6 has the H7 limits (window up to 512, default 64, overlap 0.75) from instruction counts only: lower them if the fallback or Helium overruns.
- [ ] FFT output on the board equals QEMU's: run `Tools/qemu_fft_m55`'s inputs (or a recorded gyro window) through the Helium and fallback builds on the board and compare the bins with the QEMU run (same tolerances: 1e-5 of full scale).
- [ ] MVE context switching on silicon: build the ChibiOS demo's `mve_test.c` checks into the N6 demo (or run the FFT with other threads preempting it) and check Q registers and VPR survive; on silicon a VPT block left open by a stale VPR is visible, unlike QEMU (core-m55.md).
