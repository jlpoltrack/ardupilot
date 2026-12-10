# STM32N6 port: handoff

Start here when picking the port up on another machine or in a new session. State as of 2026-12-05, after Phase 4 job J6, the gyro FFT on Helium (Phase 6), and `@SYS/flash.bin`, I2C ES_8, MCU monitoring and crash dumps in the NOR.

## Read first

1. `AGENTS.md` (repo rules: commit format, `check_branch_conventions.py`, vendor docs, ChibiOS fork).
2. `docs/stm32n6/README.md`: phases, status, open questions.
3. The topic docs as the job needs them: `boot.md` (boot ROM, FSBL, XSPI, NOR layout), `memory-security.md` (RAM map, TCM split, caches, RIF), `clocks-power.md`, `peripherals.md`, `ardupilot-hooks.md` (every ArduPilot change and what is left), `nucleo.md` (board, pins, programming), `hardware-checks.md` (the queue of board tests), `vendor-docs.md`.

## Repos and branches

| Repo | Remote | Branch |
|---|---|---|
| ArduPilot | `jlpoltrack/ardupilot` (`origin`) | `stm32n6` |
| ChibiOS (submodule `modules/ChibiOS`) | `jlpoltrack/ChibiOS` (`origin`); `ArduPilot/ChibiOS` as `upstream` | `stm32n6` |

`.gitmodules` already points ChibiOS at the fork. Clone with `git clone -b stm32n6 --recurse-submodules`, or after a plain clone run `git submodule update --init --recursive`, then check out `stm32n6` inside `modules/ChibiOS` (the submodule commit is on that branch). Never edit `modules/` without committing in the fork's branch and bumping the submodule in a `modules:` commit; ChibiOS code uses 2-space indentation.

## Machine setup

- Toolchain: Arm GNU Toolchain 15.3.Rel2 (`arm-none-eabi-gcc` 15.3.1, Homebrew `/opt/homebrew/bin`). Owner decision 2026-12-05: the fork builds with current GCC and no longer rechecks with ArduPilot's GCC 10.2.1; upstream candidates are still kept (below) and judged after the fact, each built with upstream's toolchain at that time.
- Emulator: QEMU 11.1.4 (`brew install qemu`), machine `mps3-an547` (Cortex-M55, Helium emulated, no timing or caches); ChibiOS demo `modules/ChibiOS/demos/various/RT-ARMCM55-QEMU-AN547`.
- Python: system python lacks the build modules. Make a venv and run waf with it: `python3 -m venv <venv>`, then `<venv>/bin/pip install empy==3.3.4 pymavlink pyserial future lxml intelhex dronecan pexpect fastcrc pytest flake8`; build with `<venv>/bin/python ./waf ...`.
- Vendor documents: not in git (`vendor/` is excluded through `.git/info/exclude`; add `/vendor/` there on the new clone). Copy the `vendor/` folder from the old machine (`Forks/ardupilot/vendor/`), or get each document again by hand from st.com (list and folder names in `vendor-docs.md`). ST blocks scripted downloads; ST's GitHub repos (`STM32CubeN6`, `cmsis-device-n6`) may be fetched.
- STM32CubeProgrammer 2.21 with `STM32_SigningTool_CLI` and the external loader `MX25UM51245G_STM32N6570-NUCLEO.stldr`, for writing the bootloader to the NOR (boot.md). Paths per machine: `~/.claude/docs/debug-probes.md`.
- FSBL header test reference: `Tools/ardupilotwaf/tests/test_stm32n6_fsbl.py` compares against ST's OpenBootloader pair from `STM32CubeN6` (`Projects/STM32N6570-DK/Applications/OpenBootloader/Binaries/NOR_Binary/`: the `.bin` and `-trusted.stm32`). Fetch them outside the repo and point `STM32N6_FSBL_REF` at the `.bin`; without it the comparison is skipped.

## Build commands

- App: `./waf configure --board Nucleo-N657X0-Q` then `./waf copter`. Text about 1.45 MB (1446460 bytes on 2026-12-05) of the 2048 KB RAM image slot (owner: keep the 2 MB slot for now).
- Bootloader: `Tools/scripts/build_bootloaders.py Nucleo-N657X0-Q` writes `Tools/bootloaders/Nucleo-N657X0-Q_bl.bin` (FSBL header included); it leaves `build/` configured as the bootloader.
- ChibiOS demo: `modules/ChibiOS/demos/STM32/RT-STM32N657X0-NUCLEO144` (`make`; clean it after).
- M55 CMSIS-DSP libraries (committed; rebuild only to change them): `Tools/scripts/build_cmsis_dsp_lib.py --workdir <scratch folder> cortexM55lfdp_nomve` fetches CMSIS_5 5.6.0 and writes `libraries/AP_GyroFFT/CMSIS_5/lib/libarm_cortexM55lfdp_nomve_math.a` (the scalar fallback); `cortexM55lfdp_mve` fetches CMSIS-DSP v1.18.0, applies `Tools/scripts/build_cmsis_dsp_lib_v1.18.0.patch` and writes `libraries/AP_GyroFFT/CMSIS-DSP` (Helium library and headers). Same compiler, same sha256.
- QEMU checks (no board needed): `Tools/qemu_fft_m55` (`make BUILDDIR=<scratch> run`: gyro FFT numbers and per-step instruction counts); `Tools/qemu_crashcatcher_m55` (same run line: four faults through the production CrashCatcher handler, every register checked); the ChibiOS demo `RT-ARMCM55-QEMU-AN547` (`make run`; `make MVE=yes` adds the MVE context-switch test, run line in its README).
- After a ChibiOS change outside `os/hal` (the kernel port, `os/common`): waf neither rebuilds `libch.a` nor relinks; run `./waf clean` or delete `build/<board>/modules/ChibiOS/libch.a`, `build/<board>/unpatched/arducopter` and `build/<board>/bin/arducopter` (found 2026-12-05).
- Dev boot on hardware (no flash boot yet): `Tools/scripts/stm32n6_devboot_load.sh` (TCM split, AXISRAM3-7 power-up, load at 0x34200000, start).

## Checks every job ran (redo them)

The scratch scripts did not move with the repo; rebuild the method:

1. Before/after generator output: run `libraries/AP_HAL_ChibiOS/hwdef/scripts/chibios_hwdef.py` for a set of boards and bootloaders (J2/J4 used 28 boards and 11 bootloader configs, including every QSPI/OSPI board such as SPRacingH7, SPRacingH7RF, CubeRedPrimary) into two folders at the base and the new commit; `diff -r` must be empty except for the N6.
2. Before/after builds: CubeOrange and MatekH743 copter, and two or three H7 bootloaders; text/data/bss identical, and sha256 identical or differing only in the embedded git hashes.
3. `Tools/scripts/check_branch_conventions.py --base-branch <commit before the job>`.
4. No compiler warnings; GCC 15.3's linker notices about an executable stack and an RWX segment are pre-existing (CubeOrange has them too). Pixhawk6X fails under GCC 15 at the base already (`-Werror=address` in ChibiOS MACv2).

## Where it stands

Every result is from builds; nothing has run on a board yet (the Nucleo was not at hand). Board tests queue in `hardware-checks.md`.

- Phases 0-3 done: ChibiOS platform, DMA3 (GPDMA1/HPDMA1), MPU and caches, ArduPilot running from RAM at 0x34200000.
- Phase 5 done except Ethernet and USB high speed: timers/DShot, SPI, I2C, ADC, RNG (configuration C kept: the RNG clock is a fixed 64 MHz and AN4230's N6 values are for 48 MHz), USB OTG1 full speed (SERIAL0), FDCAN (CAN1), SDMMC2 (Morpho CN3).
- Phase 4 (boot from flash), jobs:
  - J1 done: ChibiOS `XSPIv1` WSPI driver, IC3 50 MHz.
  - J2+J3 done: ArduPilot WSPI/XSPI glue, generator keys `EXT_FLASH_BASE`/`EXT_FLASH_MAX_MB`, `AP_FlashIface_MX25UM`, `examples/mx25um_test`.
  - J4 done: bootloader builds as the FSBL at 0x34180400 with the v2.3 header writer (`Tools/ardupilotwaf/stm32n6_fsbl.py`).
  - J5 done (builds only): the boot flow, below and boot.md (Boot flow); its board proof is in hardware-checks.md (Phase 4, boot flow) and is the first thing to run on the Nucleo. Review fixes (2026-12-05): ES_28 puts RTCSEL to LSI (0x2) with LSI running instead of 0; interrupts off before the jump turns off the APB clocks (TIM2 tick); `uploader.py` waits 70 s for the Nucleo's erase; the XSPI1 abort waits for BUSY = 0; `--boot-delay` unsupported (boot.md).
  - J6 done (builds only): parameter storage in the NOR, below and boot.md (Parameter storage in the NOR); board proof in hardware-checks.md (Phase 4, J6), to run after the J5 list.
  - J6 review fixes (2026-12-05): the `AP_FlashStorage` last-block defect fixed (upstream candidate), 32 KB storage in four NOR blocks (owner), at most three storage re-inits per boot (boot.md, Parameter storage in the NOR).
- Phase 6, gyro FFT without Helium done 2026-12-05 (builds only; README Phase 6): a scalar CMSIS-DSP library for `cortex-m55+nomve` built from CMSIS_5 5.6.0 (the release of the M4/M7 libraries) by `Tools/scripts/build_cmsis_dsp_lib.py`, linked by waf, FFT on in the Nucleo hwdef (copter text +25792).
- Phase 6, gyro FFT on Helium done 2026-12-05 (builds and QEMU; README Phase 6): CMSIS-DSP v1.18.0 built for MVE with a small patch, only `AP_HAL_ChibiOS/DSP_Helium.cpp` compiled with MVE, `DSP.cpp`'s steps kept, `HAL_DSP_HELIUM` on by default (`define HAL_DSP_HELIUM 0` for the scalar fallback). On QEMU: equal to the scalar path within 2.2e-7 of full scale, a quarter of the H7's instructions per frame; MVE registers and VPR survive preemption and voluntary switches (core-m55.md). The N6 now has the H7 FFT limits. Found on the way and fixed: the ALT port started each new thread with VPR 0x55555555 (inside a VPT block), on the `+nomve` build too (ChibiOS `2555d6f2d`, core-m55.md). Board proof in hardware-checks.md (Phase 6).
- `@SYS/flash.bin`, I2C ES_8, MCU monitoring done 2026-12-05 (builds only; README Phase 5):
  - `flash.bin` serves the RAM image at 0x34200000, the length of the linked image.
  - I2Cv4 drops the spurious controller-mode BERR on N6 (ChibiOS `I2Cv4:` commit).
  - MCU temperature comes from the DTS, VREF+ from VREFINT with the fuse calibration (peripherals.md).
- Crash dumps done 2026-12-05 (builds and QEMU; README Phase 4, boot.md, core-m55.md):
  - CrashCatcher captures ARMv8-M faults.
  - The dump goes by polled XSPI to the top of the NOR (below, owner decisions).
  - The ES_28 restore is now before every `NVIC_SystemReset()`, and before the watchdog wait after a dump.
  - QEMU: four faults, all registers checked, pass.
  - Review fixes (2026-12-05): `crash_dump.bin` was missing from the `@SYS` list on the Nucleo (open, stat and FTP failed); the dump is read at boot and kept across boots as on H7 (below, owner decisions); fault-mode NOR waits use CPU-cycle deadlines at twice the datasheet maximum and pat the watchdog; the crash erase has its own E_FAIL result; one GCS warning per arming while the region is not ready; DTS sample masked to TS_DATA[11:0]; the dumped CONTROL is named `handlerControl`.
- Board proof for both items in hardware-checks.md.
- **Next** (owner's order, 2026-12-05):
  1. Gyro FFT on the M55: Helium and scalar done; board proof in hardware-checks.md (Phase 6).
  2. `@SYS/flash.bin`: done.
  3. I2C ES_8 BERR: done.
  4. MCU temperature/VREFINT: done.
  5. Crash dumps (CrashCatcher on ARMv8-M, dump in the NOR): done; region size and dump lifetime confirmed by the owner (2026-12-06).
  6. Ethernet, if a use for it comes up.
  7. Helium notch/LPF, only if board measurements show the fast loop short of time.
  8. USB high speed.
  9. Bootloader octal copy and self-update.
- The branch builds SITL again (J6 fixed a `-Wundef` break from J2/J3 in `WSPIDevice.h`).

## Owner decisions in force

- Never burn the HSLV_VDDIO3 OTP fuse: XSPI2 runs 1-line SDR at 50 MHz (IC3 = PLL1/24). Never run ST's example projects unmodified: they burn it unless built with `NO_OTP_FUSE`.
- Never leave the flash in octal mode and never write CR2 DEFSOPI/DEFDOPI or the WPSEL/T-B OTP bits (flash RESET# seems to reach only TP7).
- NOR layout:
  - FSBL1 at 0x000000 (image with header, at most 256 KB).
  - FSBL2 reserved at 0x040000 (don't rely on it, ES_13/14).
  - App slot 0x100000-0x2FFFFF (2 MB).
  - Storage: 4 x 64 KB at 0x300000-0x33FFFF (two sectors of two blocks).
  - Crash dump at the end of the NOR: the last whole 64 KB blocks below 0x4000000, sized to the dump and block-aligned (owner's choice, 2026-12-05). This keeps the free space after storage contiguous for logs, and the dump sits at a fixed address that is easy to find.
  - The rest, 0x340000-0x3DCFFFF, is free (logs later).
- Crash dump region details (boot.md, Crash dumps in the NOR):
  - It is now 35 blocks, 0x3DD0000-0x3FFFFFF, for 2.2 MB of RAM regions; 34 would leave 9 KB.
  - Lifetime, matching H7 (owner confirmed size and lifetime, 2026-12-06): the header is read at boot, so a dump is visible from boot, also after a watchdog reboot in flight. It is kept across boots, and the `ARMING_CRSDP_IGN` pre-arm check fails until the user sets that parameter. It is erased, only while disarmed, when the firmware changes (the header records the image CRCs) or at the first boot after `ARMING_CRSDP_IGN` was set, which AP_Arming then resets to 0. While a dump is kept, a new crash is not recorded, as on H7.
  - The region is erased ahead while disarmed, so a fault only programs pages.
  - Nothing special applies to the top blocks while BP, TB and WPSEL stay at their defaults.
  - Known gap, accepted: a crash in the second or so between an acknowledged erase and AP_Arming resetting `ARMING_CRSDP_IGN` is erased at the next boot unreported.
- Parameter storage 32 KB (`HAL_STORAGE_SIZE 32768`, `HAL_EXTFLASH_STORAGE_SECTOR_BLOCKS 2`), accepting AP_Param's backup copy and so twice the parameter writes (2026-12-05).
- Parameters live in the NOR permanently; the carrier board has no FRAM (2026-12-05).
- First bootloader install with STM32CubeProgrammer and the external loader; updates afterwards over USB with `uploader.py`.
- App slot and RAM image 2048 KB for now.
- SPI on SPIv4; USB full speed first, high speed later.
- TCM split: reset split 64/128 KB for now; the owner leans to all-TCM 256/256, decided by board measurement.
- Flight controller board (2026-12-10): STM32N657I0H3Q (VFBGA178, 0.8 mm pitch) and a W25Q128JVBIQ/BJQ quad NOR on VDDIO3 at 3.3 V, its /RESET tied to NRST; the Nucleo keeps the MX25UM51245G (boot.md, Flight controller MCU and flash).
- Order: all software first (the ranked list under "Where it stands", Next; gyro FFT ahead of Ethernet, 2026-12-05), then a Nucleo carrier board (sensors, SD, CAN, PWM, UARTs, power; needs the Morpho headers).

## J5: bootloader boot flow

Done 2026-12-05 (builds only): what each step became, the choices where the documents are silent and what is left are in boot.md (Boot flow). The brief as it was:

1. Early init: the ROM leaves its MPU on (execution limited to the loaded image), the I-cache on and TIM2 in use; reprogram or disable the MPU before the jump. TCM split: compare `SYSCFG_CM55TCMCR` with `HAL_CM55TCMCR_SIZE`; if different, write it once, read it back, restore the ES_28 muxes and software-reset; if it didn't take, report that a power cycle is needed (memory-security.md, TCM split). Replace the app's TCM check in `board.c` for the bootloader.
2. Clocks: ChibiOS N6 init already copes with the ROM's running PLL1. Log `RCC_CCIPR6` at entry on the first board run (ES_29).
3. Power up AXISRAM3-7 (RAMCFG SRAMSD bit 20, read back; RCC_MEMENSR) before any access: touching it unpowered hangs the bus.
4. XSPI handover: idle the ROM's XSPI1 (BUSY=0 or ABORT; ES_62/64), RCC-reset XSPI1/XSPI2/XSPIM (XSPIM back to direct mode), then `wspiStart` on XSPI2, soft reset 66h/99h, ID C2 80 3A (`AP_FlashIface_MX25UM`).
5. Copy the app from NOR 0x100000 to 0x34200000 (2 MB at 50 MHz 1-line, about 0.34 s; or read the app descriptor and copy only `image_size`), then clean the D-cache.
6. `check_good_firmware` on the RAM copy (`FLASH_LOAD_ADDRESS` 0x34200000 already set). Hook the copy in before every check: at start (`AP_Bootloader.cpp`) and in `jump_to_app` after an upload (`PROTO_BOOT`).
7. Jump: stop USB, UARTs and XSPI2 (BUSY=0, flash in SPI mode); MPU; clean the D-cache and invalidate the I-cache; VTOR = 0x34200000, MSP = vector[0], branch to vector[1]; give the `rccDisable*` branches an N6 arm.
8. `flash_func_*` over the NOR app slot: 64 KB sectors (32), read by indirect read, program through the MX25UM driver. ECC trap: the EXTF path writes the lead words as 0xFF and programs them again later, and program chunks need not be 16-byte aligned; both program a 16-byte ECC chunk twice and turn its ECC off until erase. Buffer whole aligned chunks and write the lead chunk once (ardupilot-hooks.md).
9. Every software reset in the bootloader and in the app's `Scheduler::reboot` restores the ES_28 muxes first, OTGPHY1CKREFSEL included (USB is not stopped on reboot), with both clock sources running (ES0620 ES_28; clocks-power.md, peripherals.md USB). (RTCSEL's default is 0x2, LSI, not 0: fixed after review.)
10. Chip ID: `get_mcu_id()` returns 0 today; IDCODE needs the debug clock and reads wrong on rev B (ES_6).

Board proof (hardware-checks.md): CubeProgrammer writes `_bl.bin` at 0x70000000; flash boot (JP1 1-2, JP2 1-2) reaches the bootloader on USB; `uploader.py` writes the app; a power cycle boots the app from NOR; a software reboot boots again (ES_28); a wrong TCM split triggers apply-and-reset.

## J6: parameter storage in the NOR

Done 2026-12-05 (builds only): design, choices, size, endurance and an upstream `AP_FlashStorage` defect (now fixed in the fork) in boot.md (Parameter storage in the NOR). J6 shipped 16 KB in two blocks; after its review the owner chose 32 KB in four. The brief as it was:

New `StorageBackend::ExtFlash` in `libraries/AP_HAL_ChibiOS/Storage.{h,cpp}`: `AP_FlashStorage` with H7-type 32-byte write-once records (fits the MX25UM's 16-byte ECC chunks), two 64 KB blocks at 0x300000 through `AP_FlashIface_MX25UM`; read at init only, erase (BE4B, up to 2 s) only when disarmed, with `EXPECT_DELAY`. Remove `HAL_USE_EMPTY_STORAGE` from the Nucleo hwdef. Keep `HAL_NO_FLASH_SUPPORT` and `AP_BOOTLOADER_FLASHING_ENABLED 0`. Board proof: a parameter survives a reboot, a forced block switch, and erase is refused while armed.

## Later

Ethernet (LAN8742A on RMII; N6 MAC is a newer version of the H7's, a bus master needing RIF setup), USB high speed, Phase 6 Helium notch/LPF if the board shows the need (the gyro FFT is on Helium), octal copy in the bootloader and bootloader self-update (optional), a W25Q128JV flash driver and NOR layout for the flight controller (boot.md, Flight controller MCU and flash), the remaining `TODO(N6)` items (ITCM hot-code measurement), the Nucleo hwdef's XSPI2 `DEVSIZE` (31, a 4 GB device, where the 64 MB MX25UM51245G is 25; RM0486 `XSPI_DCR1`, bytes = 2^(DEVSIZE+1); the driver's bounds checks cover the end meanwhile). Upstream candidates once proven on a board: the FDCAN3 handler mapping fix (`6785198d90`), the DMA3 bugs (forum report), the ALT port VPR fix (ChibiOS `2555d6f2d`; check upstream ChibiOS trunk first). Upstream now, no board needed: the `AP_FlashStorage` last-block fix (fixed in the fork; a record for a last block reaching past the end of storage wiped storage at init; exposed upstream on G4/L4 AP_Periph boards with 800 or 2000 bytes of flash storage, not on the H7 internal-flash boards, whose layouts never reach the end; boot.md, J6), and the `HAL_USE_XSPI` default for non-ChibiOS builds.

## Working conventions

- One subsystem per commit, `Subsystem: description`; no `Co-Authored-By: Claude` trailer.
- Docs move with code: each job updates README status, the topic doc, `ardupilot-hooks.md` and `hardware-checks.md`.
- Jobs went to subagents at the Opus tier (senior-coder for code, senior-researcher for read-only research) with a written brief; the orchestrator reviewed shared-code diffs before pushing.
- After each job, before pushing: a small independent review (senior-researcher, read-only) of the job's commits, given the code and the risky areas but not the implementer's conclusions; its confirmed findings are fixed first. Reason: the J5 and J6 reviews each found a real bug the implementer had missed.
- Before a release: a Fable code review (principal-researcher) of the changes since the last review.

## Rules for every job brief

A brief names its task, the base commit and the job's scope; these rules apply without being repeated in it:

- Read `AGENTS.md`, this handoff and the topic docs first; cite vendor documents for every register fact; never write in `vendor/`.
- Build with the venv python (Machine setup); after ChibiOS changes force the rebuild (Build commands).
- One simple command per shell call (no `;`/`&&` chains, loops or heredocs); longer steps go in a script in the session's scratch folder.
- Every long run (builds, QEMU, tests) gets a hard timeout that fires without output, and streams progress to a log in the scratch folder.
- Run the checks in "Checks every job ran"; report sizes and any new warnings.
- ChibiOS changes go on the fork's `stm32n6` branch with 2-space indent, then a `modules:` bump.
- Commit locally, one subsystem per commit; never push: the orchestrator pushes after its review.
- Update the docs listed above and `hardware-checks.md` with what the board must prove.
- Report concisely: commits, what each item became and its document basis, check results, what is unverified.
