# Memory and security

RM = RM0486. Secure alias = non-secure alias + 0x10000000.

## RAM (RM 2.3.2, 10, 14.10.78)

| Region | NS address | Size | At reset |
|---|---|---|---|
| ITCM | 0x00000000 | 64 KB (+64/192 KB from FLEXMEM) | on |
| DTCM | 0x20000000 | 128 KB (+128 KB from FLEXMEM) | on |
| FLEXRAM | 0x24000000 | 400 KB minus what goes to TCM | on |
| AXISRAM1 | 0x24064000 | 624 KB | on |
| AXISRAM2 | 0x24100000 | 1024 KB | on |
| AXISRAM3-6 | 0x24200000, 0x24270000, 0x242E0000, 0x24350000 | 448 KB each | off (shut down) |
| AXISRAM7 (CACHEAXI RAM) | 0x243C0000 | 256 KB | off |
| VENCRAM | 0x24400000 | 128 KB | off |
| AHBSRAM1/2 | 0x28000000, 0x28004000 | 16 KB each | on |
| BKPSRAM | 0x2C000000 | 8 KB | on |

- TCM split is set once per reset in SYSCFG_CM55TCMCR (reset 0x87: ITCM 64 KB, DTCM 128 KB). Options: ITCM 64/128/256 KB, DTCM 128/256 KB, the extra taken from FLEXRAM (RM 10 Table 36: ITCM +64 or +192 KB, DTCM +128 KB); a reboot is needed to change it. The extended part has 1 wait state; DS14791 Table 25 rates 600/800 MHz with "Base-TCM 0 wait states, Flex-TCM 1 wait state", so keep ITCMWSDISABLE/DTCMWSDISABLE clear. As TCM, FLEXMEM spends a quarter of its cells on ECC (ITCM +64 KB uses 80 KB, +192 KB uses 240 KB; DTCM +128 KB uses 160 KB); the whole 400 KB as TCM leaves no FLEXRAM. Baseline equals H743 (ITCM 64, DTCM 128); growing ITCM resembles H723/H730's option-byte TCM sharing.
- TCM plan: reset split first (owner, 2026-12-05). The owner leans towards giving all of FLEXRAM to TCM (ITCM 256 + DTCM 256), to be measured on hardware; the split is one hwdef line, see [TCM split](#tcm-split-phase-3-2026-12-05).
- AXISRAM3-6: clear RAMCFG_AXISRAMxCR.SRAMSD, read back, then set the RCC_MEMENR bit. Clocked by sysd (IC11).
- AXISRAM7 (CACHEAXI RAM): no SRAMSD; its clock (RCC_MEMENR.CACHEAXIRAMEN, bit 10) is off at reset, so it is usable only once that is set (RM 14 "Memory handling"; RAMCFG 10.4's "operates as internal RAM" means SRAM mode, not cache). Keep CACHEAXI_CR1.EN 0: cache mode hides it.
- VENCRAM (0x34400000, 128 KB, contiguous after AXISRAM7): usable by the system when the video encoder is unused, after SYSCFG_VENCRAMCR.VENCRAM_EN = 1 and RCC_MEMENR.VENCRAMEN (bit 11) (RM 45.4.10). Not used yet.
- Any access to AXISRAM3-7 or VENCRAM with its clock off freezes the system until a power cycle.
- App image: AXISRAM3-7 (decided 2026-12-05, boot.md). Free for data: AXISRAM1, FLEXRAM, AXISRAM2 above 0x3410E000, TCMs, AHBSRAM. Bootloader: [Bootloader RAM map](#bootloader-ram-map-phase-4-j4-2026-12-05).
- ECC only on TCM and BKPSRAM. AXISRAM1/2 are erased by hardware on reset.
- An access to a peripheral or RAM with its clock off freezes the system (RCC 14.6.9).
- DMA reach (RM 2.1.2 and its Figure 1, the interconnect top view): there is no table, but the figure and text say:
  - AXISRAM1/2 and FLEXRAM are slaves of the STNoC AXI interconnect, so every AXI master reaches them: HPDMA1's AXI port, SDMMC1/2, OTG1/2, ETH1, and GPDMA1 through the AHB matrix (AHBM) and its AHB2AXI bridge into the STNoC.
  - AHBSRAM1/2 (and BKPSRAM) hang on AHBM: GPDMA1 and HPDMA1's AHB port reach them directly, the AXI masters through the STNoC to AHBM bridge (XHB400).
  - AXISRAM3-6 and the TCMs sit behind the NPU NIC, which the STNoC reaches; the figure labels that port "AXISRAM3/4/5/6 + NPU CACHE RAM + TCMs (DMA3)" and the TCM link "ITCM & DTCM for DMA3", ending at the CPU's S-AHB slave port. The text names only HPDMA1's AXI port and the NPU as TCM users. RISAF1 filters TCM accesses (RM Table 3).
  - Used here: TCM not DMA-capable (GPDMA1 reach to TCM unstated; ArduPilot only allocates GPDMA1 channels). Hardware checks list the open points.

## TCM split (Phase 3, 2026-12-05)

- Selection: `TCM_SIZE_KB <itcm> <dtcm>` in hwdef.dat (Nucleo: `64 128`, the reset split). `tcm_split()` in `STM32N657xx.py` turns it into the RAM map, `INSTRUCTION_RAM` (ITCM from +1 KB, as H7), `DATA_RAM` (DTCM first 16 KB, stacks) and `HAL_CM55TCMCR_SIZE`; the generator writes the linker regions and `HAL_MEMORY_REGIONS` from them. Unsupported pairs are a configure error.

| ITCM, DTCM (KB) | CM55TCMCR sizes | FLEXRAM left (RM Table 36) | Heap regions (KB) |
|---|---|---|---|
| 64, 128 (reset) | 0x87 | 0x34000000, 400 KB | 2167 |
| 128, 128 | 0x88 | 0x34014000, 320 KB | 2087 |
| 256, 128 | 0x89 | 0x3403C000, 160 KB | 1927 |
| 64, 256 | 0x97 | 0x34028000, 240 KB | 2135 |
| 128, 256 | 0x98 | 0x3403C000, 160 KB | 2055 |
| 256, 256 | 0x99 | none | 1895 |

- How the split is applied (RM 16.1.3, RM 10.3.2, PM0273 6.8.5):
  - `SYSCFG_CM55TCMCR` (secure 0x56008008, reset 0x00000087, needs the SYSCFG clock, `RCC_APB4ENSR2` bit 0): CFGITCMSZ[3:0] and CFGDTCMSZ[7:4] are write-once ("rwo") and locked together: write both in one access; writing one blocks the other until the next power-on reset. Encodings: ITCM 0x7/0x8/0x9 = 64/128/256 KB, DTCM 0x8/0x9 = 128/256 KB.
  - The register is reset only by `pwr_vsw_rstn`, the power-on reset of the VSW (backup) domain (RM 14.5.1), so the value survives NRST, software and watchdog resets. If VBAT stays up it may survive a VDD power cycle too (hardware check). ES_20: the RCC_BDCR VSWRST software reset is broken, so it is no way out.
  - The core takes its TCM sizes at reset: ITCMCR/DTCMCR.SZ are read-only with the reset value derived from CFGITCMSZ/CFGDTCMSZ (PM0273 6.8.5), and RAMCFG says a reboot is needed (RM 10.3.2). So: write the register, then a system reset.
  - ITCMWSDISABLE (bit 23) and DTCMWSDISABLE (bit 24) stay 0: FLEXMEM as TCM needs its wait state at 600/800 MHz (DS14791 Table 25).
  - Changing the split after the register was written (any firmware since the last power-on) needs a power cycle.
- TCM enable (separate from the sizes): ITCMCR/DTCMCR.EN (0xE001E010/14, bit 0) reset from the core's INITTCMEN pin, and a disabled TCM's addresses go to the M-AXI port instead (PM0273 6.8.5). Neither RM0486 nor UM3234 says how the N6 ties that pin or whether the boot ROM sets EN, in dev boot or before jumping to an FSBL. RM 2.1.2 lists the TCM as an AXI target only "when accessed by the HPDMA1 AXI and the NPU", so whether a CPU M-AXI access to 0x30000000 loops back to the TCM through the S-AHB port or ends in a bus error is not stated either. The stacks are in DTCM, so crt0 sets both EN bits before anything touches a stack: ChibiOS option `CRT0_TCM_ENABLE` in `crt0_v8m-ml.S` (default off), turned on by `startup_stm32n6xx.mk`. The first instructions after `cpsid i` are the enable; the first stack use is the call to `__cpu_init()`.
- Who applies it: not the app. A reset from the app in dev boot loses the image (AXISRAM3-6 power down, the ROM waits for the debugger), and in flash boot the bootloader must have it set before it uses FLEXRAM.
  - App (`board.c`, `stm32n6_tcm_check()`, first thing in `__early_init`, before the ITCM copy): requires both the register (sizes and wait-state bits) and the core's SZ fields to equal `HAL_CM55TCMCR_SIZE`; otherwise it spins there. It never writes the register.
  - Dev boot: `Tools/scripts/stm32n6_devboot_load.sh` reads `HAL_CM55TCMCR_SIZE` from the build's hwdef.h (or a third argument), writes the register and resets the chip through CubeProgrammer if it differs, then powers AXISRAM3-7 and loads. It stops with "power-cycle the board" if the register holds another value.
  - Bootloader (Phase 4, J5 done 2026-12-05, builds only; `board.c`, `stm32n6_tcm_apply()`): built with the same `TCM_SIZE_KB`; in its `__early_init`, after replacing the ROM's MPU and before touching FLEXRAM or the DTCM above its stacks, if `stm32n6_tcm_split_ok()` fails: if the register differs from `HAL_CM55TCMCR_SIZE`, write it (both fields, one access) and read it back; if it took (or it already held the value but the core did not, and the reset was not a software one: `RCC_RSR.SFTRSTF`, so no reset loop), restore the ES_28 clock muxes and reset. Otherwise it runs on, and `main()` and `jump_to_app()` refuse the app (LED_BAD_FW, "TCM split not applied, power-cycle the board").
- Placement (both splits): vectors, code, constants and initialisers in the RAM image (0x34200000); ITCM from 0x10000400: interrupt handlers (`PORT_IRQ_ATTRIBUTES` = `__FASTRAMFUNC__`), `__FASTRAMFUNC__` and `__RAMFUNC__` code and H7's hot-code list (`common_extf.ld`: ChibiOS kernel and HAL, DMA, malloc, libm, AP_Math, ...), 34.4 KB, copied by crt1's `__init_ram_areas()` (area 1, `CRT0_AREAS_NUMBER 2`); the clock setup (`hal_lld.o`, `hal_safety.o`) stays out as it runs before the copy. DTCM: main stack 0x30000000 (1.5 KB), process stack 0x30000600 (7 KB), the rest from 0x30004000 a fast heap (flag 2). AXISRAM1: `.data`, `.bss` and the first heap. AHBSRAM: DMA3 link window (1 KB, `__dma3_base__` 0x38000000) and the DMA heap.
- Not moved: the vector table stays in the image (H7's external-flash builds copy it to DTCM; here it is already in RAM and cached); hot constants (H7's `.ramdata` in DTCM) stay in the image. ITCM left after the code is not a heap (it would need the code size at generation time); with `256 256` that is about 220 KB to fill with hot code once measured.

## Bootloader RAM map (Phase 4, J4, 2026-12-05)

The bootloader runs as the boot ROM's FSBL (boot.md, Bootloader as FSBL). `tcm_split()` in `STM32N657xx.py` returns its `RAM_MAP_BOOTLOADER`; `RAM_IMAGE_BOOTLOADER` is its image. Builds only.

| Region | Address | Size | Use |
|---|---|---|---|
| AXISRAM2 (ROM's FSBL window) | 0x34180000 | 1 KB | header, copied by the ROM, unused |
| `ramimage` | 0x34180400 | 255 KB | vectors, code, constants, `.data` initialisers (link limit) |
| DTCM | 0x30000000 | 16 KB | main stack 0x30000000 (1.5 KB), process stack 0x30000600 (7 KB) |
| AXISRAM1 (`ram0`) | 0x34064000 | 624 KB | `.data`, `.bss`, first heap (flag 4) |
| DTCM after the stacks | 0x30004000 | 112 KB | heap (flag 2) |
| AHBSRAM | 0x38000000 / 0x38000400 | 1 + 31 KB | DMA3 link window / DMA heap (flag 1, non-cacheable) |

- Avoided: the ROM context 0x34100000-0x34106000 and the rest of AXISRAM2 below the window (UM Table 19's other download address, see boot.md Unresolved), the app image 0x34200000+ (AXISRAM3-7, unpowered at reset: any access hangs; ChibiOS's clock init powers AXISRAM3-6 through `STM32_AXISRAMx_ENABLED`, and `stm32n6_load_app()` makes sure of 3-6 and adds AXISRAM7 before it copies the app there, J5), FLEXRAM and the DTCM above 128 KB (their size depends on the TCM split, which the bootloader applies first, J5). The DTCM heap is 112 KB whatever `TCM_SIZE_KB` says.
- `HAL_RAM0_START` is 0x34064000 in both bootloader and app: the generator takes it from the first `RAM_MAP_BOOTLOADER` entry for both, so a `RAM_RESERVE_START` block for bootloader-app comms would line up.
- Stacks in DTCM need `CRT0_TCM_ENABLE` (set for every N6 build by `startup_stm32n6xx.mk`). `CRT0_AREAS_NUMBER` is 1: no ITCM code to copy.

## External windows (RM 2.3.2, 27, 28)

XSPI2 0x70000000 (Nucleo NOR), XSPI3 0x80000000, XSPI1 0x90000000, 256 MB each, memory-mapped read and write with prefetch. FMC at 0x60000000 and SDRAM at 0xC0000000/0xD000000. Each window has its own RISAF (11-14), secure-only by default.

## Secure state (RM 3.5)

- The CPU boots secure; the SAU covers nothing so everything is secure. IDAU: 0x1/0x3/0x5 secure, 0x0/0x2/0x4 non-secure.
- All-secure is the simple path: empty SAU, link at secure aliases, CMSIS with `CPU_IN_SECURE_STATE` (selects `_S` bases), peripherals at 0x5....
- P-AHB: enable PAHBCR and map peripherals as device, execute-never; else data goes over M-AXI.
- Illegal data accesses are silently dropped (only instruction fetches fault). Status in IAC (RM 8).

## RIF defaults and what must be set (RM 6, 7)

| Item | Reset state |
|---|---|
| Ordinary peripherals (UART, SPI, I2C, TIM, SDMMC, OTG, ETH, FDCAN) | non-secure, unprivileged |
| Bus-master attributes RIMC_ATTRx (SDMMC1/2, OTG1/2, ETH1, ...) | non-secure, unprivileged, CID 0 |
| RISAF-protected RAM and external windows | secure, privileged, CID 1 only |
| GPDMA/HPDMA channels | non-secure, unprivileged |

Untouched, every non-CPU master is blocked from RAM: reads return zero, writes vanish, no fault. Minimal all-secure setup:

- SDMMC1/2, OTG1/2, ETH1: set the peripheral bit in RIFSC_RISC_SECCFGRx and PRIVCFGRx; set RIMC_ATTRx MSEC=1, MPRIV=1, MCID=1 (indexes SDMMC1=2, SDMMC2=3, OTG1=4, OTG2=5, ETH1=6).
- GPDMA1: each channel secure and privileged, SSEC/DSEC set (ST's UART DMA example does this, no RISAF change). GPDMA has no CID register: AHB carries no CID and counts as CID 1 (RM 3.5.4).
- HPDMA1: same, plus CxCIDCFGR.SCID=1 (supported by RM 3.5.4, 18.8.7).
- There is no RIMC entry for GPDMA/HPDMA: RIMC_ATTRx covers only 13 masters (RM 6.3.4 table 22). The DMA units are RIF-aware and their master attributes are the per-channel settings above. All of this is implemented in DMA3v1 (`STM32_DMA3_SECURE_MODE`), see peripherals.md.
- Enable a RISAF's clock before writing it (ES_3: debug link drops otherwise).
- SDMMC: done 2026-12-05 for the instance the SDC driver uses (ChibiOS `hal_lld_init`, RIFSC clock `RCC_AHB3ENR.RIFSCEN`): RISC_SECCFGR1/PRIVCFGR1 bit 21 (SDMMC1, RISUP 53) or 22 (SDMMC2, RISUP 54), RIMC_ATTR2 or RIMC_ATTR3 = 0x310 (MPRIV, MSEC, MCID 1). The RISUP SEC bit is required: if nonsecure software may configure the peripheral, MSEC is ignored and the master's AXI accesses are forced nonsecure (RM 6.3.4, "secure guard"). No RISAF is written: the RISAF default (secure, privileged, CID 1 only, RM 7.4.3) lets these attributes through, so ES_3 does not apply. RIFSC registers are left unlocked (no RLOCK/GLOCK). OTG1 still runs without RIF setup (no OTG DMA). Details in peripherals.md (SDMMC).

## Caches (RM 12; PM0273)

- CACHEAXI is on the NPU path only; leave it off and its 256 KB is RAM.
- CPU L1 caches: no hardware coherency with DMA. Use non-cacheable MPU regions for DMA buffers, as ArduPilot's H7 port does (ST examples do the same).
- ES_17: D-cache on breaks debugger views.
- Done (Phase 3, 2026-12-05): ChibiOS `crt1.c` enables I- and D-cache for Cortex-M55 in `__cpu_init()` (CMSIS functions, invalidate first; MSCR.ICACTIVE/DCACTIVE reset to 1, FORCEWT to 0, PM0273 6.8.2). `--debug` builds of N6 boards get `HAL_DISABLE_DCACHE` (waf `chibios.py`, for ES_17), which `board.c` already honours on H7. DMA coherency as on H7: AHBSRAM1/2 is the only DMA-capable heap (flag 1) and is non-cacheable through MPU region 5 (MAIR attribute 2, normal non-cacheable, execute-never); `malloc.c` aligns DMA allocations to 32 bytes and `bouncebuffer.c` does H7's cache maintenance. AXISRAM1/2 and FLEXRAM carry flag 4 (reached by SDMMC and the other AXI masters, cacheable). SDMMC (2026-12-05) cannot reach AHBSRAM (it is on the AXI interconnect only, RM 2.1), so SD transfers take H7's flag-4 path: bounce buffer and FATFS buffers from AXI SRAM, filesystem buffers accepted for direct IDMA only when 32-byte aligned in address and size, cache clean before writes and invalidate after reads in `bouncebuffer.c`. The MPU is cleared of boot ROM regions and enabled with PRIVDEFENA: peripherals keep the default map's Device-nGnRE, execute-never (PM0273 4.2.5 Table 23).

## Peripheral bases (NS; RM Table 3, CMSIS)

| Block | Base |
|---|---|
| GPIOA..H | 0x46020000 + 0x400 each; GPION..Q 0x46023400.. 0x46024000 |
| PWR, EXTI, RCC | 0x46024800, 0x46025000, 0x46028000 |
| TIM2-5 | 0x40000000 + 0x400 each; TIM6/7 0x40001000/1400 |
| USART2/3, UART4/5 | 0x40004400, 4800, 4C00, 5000 |
| I2C1-3 | 0x40005400, 5800, 5C00 |
| SPI2/3 | 0x40003800, 3C00 |
| FDCAN1/2/3 | 0x4000A000, A400, E800; message RAM 0x4000C000 |
| TIM1/8 | 0x42000000, 0x42000400 |
| USART1/6, UART9, USART10 | 0x42001000, 1400, 1800, 1C00 |
| SPI1/4/5 | 0x42003000, 3400, 5000 |
| GPDMA1 | 0x40021000 |
| ADC1/2 | 0x40022000, 0x40022100 (common 0x40022300) |
| LPUART1, SPI6, I2C4 | 0x46000C00, 0x46001400, 0x46001C00 |
| RTC, TAMP, SYSCFG | 0x46004000, 0x46004400, 0x46008000 |
| RIFSC, IAC, RISAF1.. | 0x44024000, 0x44025000, 0x44026000.. |
| HPDMA1 | 0x48020000 |
| XSPI1/2/3, XSPIM | 0x48025000, 0x4802A000, 0x4802D000, 0x4802B400 |
| SDMMC1/2 | 0x48027000, 0x48026800 |
| OTG1/OTG2, PHY ctrl | 0x48040000, 0x48080000; 0x4803FC00, 0x480C0000 |
| ETH1 | 0x48036000 |

The RM export's Table 3 is scrambled in places: prefer `stm32n657xx.h`.

## Errata (system)

ES_1 APB prescalers stuck at /1; ES_3 RISAF clock first; ES_6 DBGMCU_IDCODE wrong (read 0x18001004 on rev B); ES_17 D-cache vs debug; ES_24 NRST; ES_25/26 I/O compensation: set VDDIOxSV in PWR_SVMCRx, then SYSCFG_VDDCCCR and VDDIOxCCCR = 0x287 (ST FSBL does this); ES_28 clock muxes before software reset.

## Unresolved

- FMC default SDRAM/NAND windows overlap XSPI2/3.
- Which RISAF filters GPDMA/HPDMA AHB traffic; what CID an HPDMA channel drives with the CID filter off.
