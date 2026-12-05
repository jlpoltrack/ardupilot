# STM32N6 port of ArduPilot

Working notes for the `stm32n6` branch: porting ArduPilot (ChibiOS HAL) to the STM32N657, first board Nucleo-N657X0-Q. Notes only; drop this folder from any upstream PR.

Findings come from ST's documents (kept untracked in `vendor/`, see [vendor-docs.md](vendor-docs.md)), ST's GitHub (`STM32CubeN6`, `cmsis-device-n6`) and the tree as of upstream `372f21f6f5` (2026-12-04). Paraphrased, with section references; check addresses against the PDF before relying on them.

| Note | Covers |
|---|---|
| [boot.md](boot.md) | Boot ROM, boot pins, FSBL header and signing, dev boot, flash layout, boot errata |
| [memory-security.md](memory-security.md) | RAM map, external windows, secure state, RIF/RISAF, caches, peripheral bases |
| [clocks-power.md](clocks-power.md) | RCC tree (PLLs, IC dividers), full-speed sequence, enable/kernel-clock registers, sleep, errata |
| [core-m55.md](core-m55.md) | ChibiOS kernel port for Cortex-M55, MPU v8, caches, startup, toolchain |
| [peripherals.md](peripherals.md) | Each peripheral mapped to a ChibiOS LLD, the DMA (GPDMA/HPDMA) work |
| [nucleo.md](nucleo.md) | Nucleo-N657X0-Q hardware, pins, jumpers, programming tools |
| [ardupilot-hooks.md](ardupilot-hooks.md) | Every ArduPilot place a new family must be added |
| [hardware-checks.md](hardware-checks.md) | Checks waiting for a Nucleo |

## Where things stand (2026-12-04)

- No STM32N6 support exists in ChibiOS: not in ArduPilot's ChibiOS fork, not in upstream ChibiOS (GitHub mirror, last commit 2026-05-31). No `core_cm55.h` either.
- Kernel port chosen: upstream's `ARMv8-M-ML-ALT`, backported into the ChibiOS fork and passing the RT/OSLIB test suites on QEMU's Cortex-M55 machine, including ArduPilot's kernel debug options. The in-tree `ARMv8-M-ML-TZ` port fails those options (see [core-m55.md](core-m55.md)).
- Most N6 peripherals are H5/U3-generation IP that ChibiOS LLDs already drive. The real work is the platform layer (clocks, registry, IRQs), the DMA driver (GPDMA/HPDMA, 2 x 16 channels), the USB HS PHY glue, PMSAv8 MPU, and ArduPilot's ARMv7-M assumptions.
- No internal flash: the boot ROM loads a first-stage loader (FSBL) from the external octal NOR into AXISRAM2. This decides how ArduPilot's bootloader works.

## Design choices (proposed, not yet decided)

- **Run all-secure.** The CPU leaves the boot ROM secure; keep the SAU empty, use the secure aliases (0x34.../0x5...), no TrustZone split. DMA masters then need RIF set to secure/privileged/CID 1, or their RAM accesses are silently dropped.
- **600 MHz first** (VOS low, HSE 48 MHz, PLL1 1200 MHz, IC1 /2). 800 MHz needs the board's overdrive SMPS pin (PB12) and VOS high.
- **Bring-up in dev boot** (JP2 at 2-3): debugger loads the image straight into AXISRAM, no FSBL, no signing.
- **D-cache off in debug builds** (errata ES_17: it breaks debug views).
- **`-mcpu=cortex-m55+nomve`** for first bring-up; both ArduPilot's pinned GCC 10.2.1 and local GCC 15.3 build and pass the M55 kernel test, so no toolchain change is needed (see core-m55.md).

## Plan

No Nucleo yet (owner, 2026-12-04): each phase is done when it builds cleanly and passes checks that need no board (map file and section addresses, vector table, size, generated hwdef headers, unit tests where they exist). The board checks listed under each phase are collected in [hardware-checks.md](hardware-checks.md) for when the Nucleo arrives. QEMU has no N6 machine, but its `mps3-an547` machine emulates a Cortex-M55: the kernel port is tested there with the RT test suite (`modules/ChibiOS/demos/various/RT-ARMCM55-QEMU-AN547`, `make run`; QEMU 11.1.4 from Homebrew). N6 peripherals, clocks and caches can only be proven on the board.

0. **Infrastructure.** Fork `ArduPilot/ChibiOS`, branch `stm32n6`, point the submodule at it on this branch (AGENTS.md: never edit `modules/` in place). Add N6-only CMSIS: `core_cm55.h` and cache header (CMSIS 5.9+), ST's `stm32n657xx.h`. Choose the kernel port. Done 2026-12-04 except `stm32n657xx.h`: fork and submodule, CMSIS 5.9, ALT backported and QEMU-tested.
1. **ChibiOS blinky + shell** on the Nucleo, no ArduPilot. New `STM32N6xx` platform: `hal_lld` (RCC/PWR to 600 MHz, RAM enables, I/O compensation workaround), registry, ISR table, `cmparams.h`, startup makefile; GPIOv2 with ports N-Q (fix EXTI port index); USARTv3 serial on USART1 (VCP) without DMA; system tick on a 32-bit timer. Kernel: pass `-DCRT0_FPDSCR_INIT=0x00040000` to the assembler, ALT follow-ups in core-m55.md. Done when the RT test suite image builds and links at AXISRAM addresses (board check: suite passes over the VCP).
   - **Done 2026-12-05 (builds and links only):** ChibiOS `stm32n6` merge `bfdc31b8b`, demo `demos/STM32/RT-STM32N657X0-NUCLEO144`, board `os/hal/boards/ST_NUCLEO144_N657X0`, platform `os/hal/ports/STM32/STM32N6xx`, device headers cmsis-device-n6 v1.4.0. Image at 0x34180400 (AXISRAM2, the ROM's FSBL window), data and stacks in AXISRAM1 at 0x34064000. Clocks as ST's RCC_SwitchClock example: HSE 48 MHz, PLL1 1200 MHz, CPU 600, bus 400, HCLK/PCLK 200 MHz, UART kernel clocks HSI 64 MHz (100 MHz limit, RM Table 76), tick on TIM2. All-secure through `CPU_IN_SECURE_STATE` without `-mcmse`. Builds clean with the DMA3 driver forced on too. Open items: `TODO(N6)` markers in the code, and hardware-checks.md.
2. **DMA, MPU, caches.** Extend `DMA3v1` to GPDMA1 + HPDMA1 (16 + 16 channels, security bits, N6 request list), RIF setup for DMA masters, PMSAv8 no-cache region, cache enable for model 55. Then SPI (SPIv4) and I2C (I2Cv4) with DMA. Done when SPI and I2C build against the extended DMA driver (board check: SPI loopback and an I2C sensor with DMA and caches on).
3. **ArduPilot on the Nucleo, from RAM.** `STM32N657xx.py` (pins and AF table from DS14791, RAM map), hwdef glue (`mcuconf`, `chibios_board.mk` port selection, flags, linker for a RAM-only image), watchdog, `HAL_USE_EMPTY_STORAGE`, UART DMA on DMA3 (compatibility header for `dmaStream*`), `shared_dma`/`dma_resolver.py` for 32 channels. Done when `./waf configure --board Nucleo-N657X0-Q && ./waf copter` builds (board check: boots and talks MAVLink over the VCP). Then compare the N6 build's flash and RAM under GCC 10.2.1 and 15.3.1, as done for CubeOrange/MatekF405 in core-m55.md (owner, 2026-12-04: GCC 15 saved ~16 KB on H7).
   - Done 2026-12-05: `STM32N657xx.py` (AF table from ST's open pin data, CubeMX 6.19.0, 1362 entries checked against DS14791; dev-boot RAM map placeholders marked `TODO(N6)`), and the DMA layer (peripherals.md).
   - Still to do in `chibios_hwdef.py` and common code: RAM-image linker template (`common_n657_ram.ld`, with `__dma3_base__`); `STM32_DMA3_REQUIRED` and an N6 mcuconf (`STM32_DMA3_SECURE_MODE`, priorities, no `*_DMA3_CHANNEL`); `STM32_SYS_CK` in the N6 `hal_lld.h` for the clock check; `ARM_MATH_CM55`/flags (`:1313-1321`); XSPI/FDCAN labels (`:33, 43`); `mcu_uses_I2Cv4()` and `write_I2C_config` for N6; TIM18 in `parse_timer`; H7-only series lists; `board.c` ports N-Q; `CrashDump_SD.cpp`; reset split ITCM 64/DTCM 128 (memory-security.md).
4. **Boot from flash.** ArduPilot bootloader as the FSBL (unsigned header via `STM32_SigningTool_CLI -nk`, runs from AXISRAM2), XSPI2 octal driver for the MX25UM51245G (`AP_FlashIface`), app stored in the NOR and copied to RAM at boot (load and run, decided 2026-12-05, see boot.md; not XIP), bootloader powers AXISRAM3-7 and copies the app to 0x34200000; parameters in the NOR through a new `Storage.cpp` backend or an SPI FRAM; ES_28 clock-mux restore before every software reset. Done when the bootloader and the signed-header images build (board check: boots on power-up, updates over MAVLink).
5. **Remaining peripherals.** USB OTG HS with USBPHYC (VBUS override, ES_4), timers and DShot/bdshot (DCR.DBSS, no DMA on TIM9-14), FDCAN (H7 path), ADC (ADCv7 minus ADVREGEN), RNG, later Ethernet.
6. **Helium (MVE) for gyro filtering (to explore, owner 2026-12-05).** Drop `+nomve` once the board runs, then measure each step against the scalar build (CPU load of the fast loop):
   - Gyro FFT for dynamic notch tracking: easy, large win expected. CMSIS-DSP has Helium FFT kernels. Today `Tools/ardupilotwaf/chibios.py:903` links a prebuilt library from `libraries/AP_GyroFFT/CMSIS_5/lib`, M4 and M7 only, so an M55 Helium build of it is needed (`ARM_MATH_MVEF`). `AP_HAL_ChibiOS/DSP.cpp` calls CMSIS-DSP's internal stages (`arm_cfft_radix8by2/4_f32`, `stage_rfft_f32`) to spread the FFT over loop steps; the Helium library has different internal stages, so those steps need a Helium path.
   - Harmonic notch and low-pass filters (`libraries/Filter`): good win expected, needs a refactor. Today each axis and each notch runs its own scalar biquad per sample; vectors need the axes (or notches) processed side by side in one filter step.

## Open questions

- Parameter storage location in the 64 MB NOR (boot model decided: load and run, boot.md).
- Unresolved document conflicts are listed at the end of each note.
