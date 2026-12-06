# Peripherals: reuse of ChibiOS LLDs

`LLD` = `modules/ChibiOS/os/hal/ports/STM32/LLD`, `AP` = `libraries/AP_HAL_ChibiOS`. Register maps compared from RM0486 tables against H5/H7/U3 CMSIS headers and LLD sources; offsets and key fields only, nothing built.

| Peripheral (RM ch) | LLD (family using it) | Verdict | Deltas and ArduPilot impact |
|---|---|---|---|
| GPIO (15) | GPIOv2 (H5, H7) | identical 0x00-0x28 | Extra SECCFGR/PRIVCFGR/DELAYR/ADVCFGR. Ports A-H, N-Q: `hal_pal_lld.h` defines A-K. |
| EXTI (25) | EXTIv1, H5 settings | identical to H5 | Family guard `stm32_exti.h:48`. Bug: `hal_pal_lld.c:168` derives port index 13-16 for N-Q; EXTICR wants 0x08-0x0B. |
| USART/LPUART (65, 66) | USARTv3 (H5, H7) | identical to H5 | `AP/UARTDriver.cpp:423-961` does its own DMA with `dmaStream*`: move to GPDMA. |
| SPI (67) | SPIv4 (H5) | identical to H5 | Done: SPIv4 with a v2 API path in `AP/SPIDevice.cpp`, see [SPI and I2C](#spi-and-i2c). SPI4/5: frames up to 16 bits, 133 MHz kernel clock limit. |
| I2C (63) | I2Cv4 (H5) | identical | Done: N6 TIMINGR in `AP/I2CDevice.cpp`, see [SPI and I2C](#spi-and-i2c). I3C not needed. |
| TIM1-18 (53-57) | TIMv1 | minor | New layout (CCR5 0x48, DCR 0x3DC, DMAR 0x3E0), now selected for G4 and N6 at `stm32_tim.h:518` (Phase 1). DCR.DBSS must name the burst trigger. TIM18 does exist (IRQ and enable bits in the device header), not yet in the registry. TIM3 is 16-bit (RM Table 502); system tick uses TIM2. TIM9-14 have no DMA: PWM only. |
| GPDMA1 (19), HPDMA1 (18) | DMA3v1 (H5) | GPDMA minor, HPDMA adds registers | See below. |
| USB OTG HS (73), USBPHYC (74) | OTGv1 | core identical, PHY glue new | Done for OTG1 at full speed: see [USB and FDCAN](#usb-and-fdcan). No PHYSEL, different GCCFG, VBUS valid forced (ES_4: VBUS sense unusable), USBPHYC_CR.FSEL. Two instances; OTG2 not supported. |
| SDMMC (30) | SDMMCv2 (H5) | identical | Done: see [SDMMC (microSD)](#sdmmc-microsd). Single `IDMABASER` as H5/U3 (aliased in the N6 registry). Internal IDMA, no GPDMA channel. |
| FDCAN (71) | ArduPilot `AP/CANFDIface.cpp` (H7 path) | identical to H7 | Done: see [USB and FDCAN](#usb-and-fdcan). Kernel clock IC19 80 MHz; message RAM 0x5000C000 secure. |
| ADC (32) | platform-local, from ADCv7 (U3) | moderate | Done: see [ADC, RNG, RTC backup registers](#adc-rng-rtc-backup-registers). No ADVREGEN, software calibration, one IRQ for ADC1/2, no PRESC/TSEN in CCR, 12-bit. MCU temperature via DTS (ch33) and VREFINT done ([below](#mcu-temperature-and-vrefint-ap_hal_chibiosanaloginccpp)). |
| RTC (61) | RTCv3 (H5) | identical by offsets | ArduPilot uses only the backup registers, in TAMP: done, see [ADC, RNG, RTC backup registers](#adc-rng-rtc-backup-registers). |
| IWDG (59) | ArduPilot `watchdog.c` | identical core | Base address table, reset cause. |
| RNG (47) | direct (`board.c`) | minor | Done: configuration C written under CONDRST (AN4230's N6 values need a 48 MHz clock the N6 cannot give the RNG), see [ADC, RNG, RTC backup registers](#adc-rng-rtc-backup-registers). |
| ETH (76) | MACv2 | minor-moderate | Two queues, gigabit. Later. |
| XSPI1-3 (28), XSPIM (29) | XSPIv1, new, from OCTOSPIv1 (H7) | moderate | Done for WSPI by interrupt: see [XSPI](#xspi-external-nor). New CR/DCR1 fields, no SIOO, no clock mode 3, XSPIM I/O manager. `AP/WSPIDevice.cpp` reads `OCTOSPI_SR_BUSY` from `ospi`: needs the `xspi` field. |

## DMA

- No DMAMUX. Each channel picks its request in CxTR2.REQSEL (0-144); GPDMA1 and HPDMA1 share the numbering (RM Tables 98, 86). Any request on any of the 32 channels. Channels 12-15 add 2D addressing.
- Own IRQ per channel: HPDMA1 IRQ 68-83, GPDMA1 84-99.
- No requests for TIM9-14 or SDMMC.
- Done 2026-12-05 (ChibiOS `stm32n6`, merge `ce078654d`; compiles for N6, H5/U3 builds unchanged, nothing run): `LLD/DMA3v1` extended to 16 + 16 channels, the second unit maps to HPDMA1, TRIGSEL width from the device header, allocation-loop off-by-one fixed. New `STM32_DMA3_SECURE_MODE`: at allocation each channel gets SECCFGR/PRIVCFGR set (HPDMA also CCIDCFGR SCID=1, CFEN=1), every transfer ORs in SSEC/DSEC; `dma3RIFInit()` makes both units' RCC controls secure/privileged in RIFSC. N6 data in `STM32N6xx/stm32_dma_registry.h` (IRQs, request list 0-144, masks).
  - HPDMA1 is opt-in: its channels are only in the FIFO3 and FIFO5_2D masks, so plain requests stay on GPDMA1.
  - Open (`TODO(N6)`): whether CFEN is needed; whether `dma3RIFInit` matters when all-secure; HPDMA port 0 = AXI for memory is a guess; HPDMA AXI burst limit (BL at most 15, RM 18.3.2) not enforced; linked-list items that rewrite CTR1 must add the secure bits themselves.
  - Found, not fixed: the U3 registry declares 8 GPDMA channels but its masks and ISR header describe 12.
  - New N6 request list from RM Table 98.
- Behaviour vs H7: no circular bit (linked-list item in a 64 KB non-cached window); stop = suspend, wait SUSPF, reset (FIFO discarded); count in bytes, max 65535; error flags DTEF/ULEF/USEF/TOF.
- ArduPilot DMA layer done 2026-12-05 (`80fbbb8247`, `4880856a5d`, `0c4dc50184`; compiles for N6 with zero warnings, 18 existing hwdefs generate identically, CubeOrange copter same size; nothing run):
  - `hwdef/common/stm32_dma3_compat.h/.c`: `dmaStream*` on DMA3 under `STM32_DMA3_PRESENT`. Stream = DMA3 channel, id 0-15 GPDMA1, 16-31 HPDMA1; fixed allocation by id. `dmaSetRequestSource` writes REQSEL. Per-channel shadow state, everything programmed in `dmaStreamEnable` (a reset needs CBR1/CSAR/CDAR rewritten). No circular or memory-to-memory mode (compile error if used). Transfer count includes the FIFO level and is saved across disable.
  - UART idle: `dma3StreamSuspend` (SUSP + SUSPIE) replaces "clear EN"; `dma3StreamIsActive` for the RX timer.
  - `shared_dma.h`: 32 ids on DMA3, 16 elsewhere unchanged.
  - `dma_resolver.py`: N6 path (`DMA_Map = None`, `STM32N6*`) assigns only GPDMA1's 16 channels; emits `STM32_DMA_STREAM_ID(1, n)` and `STM32_DMA3_REQ_*`, plus `STM32_<x>_DMA3_CHANNEL` masks for SPI/ADC/I2C LLDs; TIM9-14 and SDMMC go to unassigned.
  - Unproven: suspend interrupt on UART idle, FIFO contents at stop (counted as not transferred), a byte arriving during the RX-timer disable window, bdshot REQSEL switching, DMAR bursts without DBSS, HPDMA1.
  - ChibiOS DMA3 driver issues found: `STM32_DMA3_CSR_FIFOL_MASK` is 7 bits (RM 19.8.8: 8); `dma3ChannelSuspend/Enable` use `CCR |=` and can re-enable a channel that just completed; `dma3ChannelDisable` ignores FIFO contents. All three predate our work (pinned `9aebaf4a`) and are still in upstream trunk `fd2e59c34` (2026-05-31), in DMA3v1 and its twin GPDMAv1 (U5). ST's H5, U5 and N6 headers all give FIFOL 8 bits. Candidates to offer upstream once proven on hardware.
- DShot: burst via DCR/DMAR with DBSS = 0001 (update) or 0010-0101 (CC1-4); bdshot reprograms REQSEL instead of `dmaSetRequestSource`. Risk: reset drops FIFO contents on capture timeout.
- Timers and DShot done 2026-12-05 (ChibiOS merge `24b61c308`; ArduPilot `dbed5512b7`, `ea07b5959d`; compiles only; CubeOrange-bdshot image byte-identical, 19 hwdefs identical):
  - TIMv1 `STM32_TIM_DCR_DBSS*`; ArduPilot `HAL_DMAR_BURST_UPD` / `HAL_DMAR_BURST_CC(ch)` (`stm32_util.h`, 0 off N6) ORed into the DCR writes of `send_pulses_DMAR`, `bdshot_receive_pulses_DMAR` and `SoftSigReader`.
  - G4 has no DBSS field at all (only H5/U3/U5/N6 headers define it): that's why G4 works without it.
  - N6 registry: TIM9-18 described (all 16-bit; TIM9/12/15 2 channels, 10/11/13/14/16/17 one, TIM18 basic, no driver uses it), IRQs, RCC, DBGMCU, `STM32_TIM_MAX_CHANNELS 6`. N6 mcuconf needs `STM32_IRQ_TIM9..17_PRIORITY`. `parse_timer` not extended to TIM18 (no channels).
  - DMA3 driver: FIFOL mask 8 bits; `dma3ChannelSuspend` writes EN as 0; new `dma3ChannelSuspendNotify` and `dma3ChannelGetPendingSize`, now used by ArduPilot's compat layer. `GPDMAv1` (U5) not changed.
  - Found: RM Table 98 lists TIM18_CC1/TIM18_COM requests a basic timer can't raise (likely a table error); the CMSIS header calls TIM3 32-bit, RM Table 502 16-bit (registry keeps 16); ChibiOS `stm32_tim_t` uses the old layout for H5 although DCR is at 0x3DC there.

## SPI and I2C

Done 2026-12-05 (ChibiOS `e6c2c9810`; ArduPilot `modules:`, `AP_HAL_ChibiOS:` and `hwdef:` commits after `fd3d6e4e57`; builds and links only, nothing run).

- **SPI driver: SPIv4 with the SPI v2 API** (decided, owner 2026-12-05). SPIv4 is ChibiOS's maintained driver for this SPI block on DMA3 (H5, U3) and needs no change to SPIv3, which every H7 board uses. Extending SPIv3 to DMA3 would mean either a second DMA path inside an H7-critical driver or a ChibiOS driver depending on ArduPilot's `stm32_dma3_compat.h`. The cost is a v2 path in `AP/SPIDevice.cpp`, keyed on `HAL_LLD_SELECT_SPI_V2`, which no other ArduPilot platform defines:
  - Mode and divisor in CFG2/CFG1 as on H7; `data_cb`/`error_cb` instead of `end_cb`; no `dummytx`/`dummyrx`: SPIv4 keeps its own fill and sink words (`__dma3_spiN`, linked into `.dma3`, so non-cacheable AHBSRAM at 0x38000000 in ArduPilot).
  - Waits with `spiSynchronizeS()`. A v2 error wakes the waiter and leaves the driver active, so any result other than `MSG_OK` aborts (`spiAbort` = `spiStopTransfer`). v1 boards keep the timeout-only check.
- **Kernel clocks: hsi_div_ck, 64 MHz, for SPI1-6 and I2C1-4** (RCC_CCIPR9 SPIxSEL = 5, RCC_CCIPR4 I2CxSEL = 5; RM0486 14.10.53, 14.10.58). PCLK (200 MHz) is above the SPI4/5 limit of 133 MHz (RCC kernel clock table; 200 MHz for SPI1/2/3/6, 100 MHz for I2C). HSI is already on for the UARTs (HSIDIV /1), and gives exact SPI rates 32, 16, 8, 4, 2, 1, 0.5, 0.25 MHz: ArduPilot's 1/2/4/8/16 MHz requests are met exactly, 20 and 24 MHz requests run at 16 MHz. 64 MHz also meets the 10 MHz Fast-mode minimum of ES0620 I2C ES_7. Build-time checks: ChibiOS against the RCC limits, ArduPilot that the I2C clock is 64 MHz (the TIMINGR values assume it).
- **I2C TIMINGR at 64 MHz** (RM0486 63.4 "I2C timings" and controller initialization; worst-case tr/tf from Table 607, tAF 50-230 ns from DS14791 Table 116, DNF 0, analog filter on):

  | Speed | TIMINGR | PRESC | tPRESC | SCLDEL (min) | SDADEL (range) | SCLH / SCLL | tHIGH / tLOW (min) | fSCL |
  |---|---|---|---|---|---|---|---|---|
  | 100 kHz | 0xF0421115 | 15 | 250 ns | 4 (4.0) | 2 (0.81-8.63) | 17 / 21 | 4.5 / 5.5 µs (4.0 / 4.7) | 98.4 kHz |
  | 400 kHz | 0x7032060B | 7 | 125 ns | 3 (2.2) | 2 (1.62-2.46) | 6 / 11 | 0.875 / 1.5 µs (0.6 / 1.3) | 394 kHz |

  SDADEL range: {tf + tHD;DAT(min) - tAF(min) - 3·tI2CCLK} / tPRESC to {tVD;DAT(max) - tr - tAF(max) - 4·tI2CCLK} / tPRESC. SCLDEL ≥ (tr + tSU;DAT) / tPRESC - 1. fSCL is the upper bound, with the shortest sync delay 2·(tAF(min) + 2·tI2CCLK) = 162.5 ns. Slow rise times lengthen the sync delay and lower it: about 91 kHz and 320 kHz with the RM example's sync figures.
- DMA (Nucleo hwdef, generated): all on GPDMA1, none shared. Since the ADC (Phase 5): USART1 RX ch 0, ADC1 ch 1, SPI5 TX ch 2, I2C1 ch 3 (I2Cv4 uses one channel for both directions), USART1 TX ch 4, SPI5 RX ch 9. SPIv4 and I2Cv4 take `STM32_*_DMA3_CHANNEL` masks from `dma_resolver.py`. ArduPilot's shared-DMA lock uses the stream ids (`STM32_I2C_I2C1_DMA_STREAM`, `STM32_SPI_SPI5_DMA_STREAMS`). I2Cv4 has one DMA switch: `stm32n6_mcuconf.h` turns I2C DMA off if a used bus got no channel.
- RIF: the CPU reaches SPI and I2C through the secure aliases (`CPU_IN_SECURE_STATE`), and the channels run in `STM32_DMA3_SECURE_MODE` (SSEC/DSEC on every transfer). RIFSC is left at reset (secure and non-secure access granted, RM0486 6), so a secure master is allowed. Proven only on the board.
- ChibiOS N6 platform: registry (SPI4/5 "not full feature", frames up to 16 bits, RM0486 Table 657), IRQs 100-107 and 153-158 through the shared `LLD/I2C` and `LLD/SPI` handlers (SPIv4's own ISR suppressed, as for TIM and USART), RCC macros, the CCIPR4/CCIPR9 writes, `HAL_LLD_SELECT_SPI_V2`. DMA request numbers were already right (RM0486 Table 98).
- Found, not fixed: SPIv4 enables the SPI6 vector with `STM32_IRQ_SPI5_PRIORITY` (`hal_spi_v2_lld.c:444`); N6 suppresses that path.
- ES0620 I2C ES_8, a spurious BERR in controller mode: the workaround is to clear the flag and continue. Done 2026-12-05 (ChibiOS `I2Cv4:` commit; builds only).
  - Before the fix, `i2c_lld_serve_errors()` stopped the DMA and failed the transfer with `I2C_BUS_ERROR`, and `I2CDevice` retried (2 by default).
  - Now `STM32_I2C_HAS_SPURIOUS_BERR` (TRUE in the N6 registry, FALSE by default) makes both I2Cv4 interrupt paths clear BERR through ICR as before and then drop it from the flags they act on. A BERR alone no longer reaches `i2c_lld_serve_errors()`, and the transfer continues.
  - Slave mode (`I2C_ENABLE_SLAVE_MODE`, not used by ArduPilot) keeps BERR, since ES_8 is a controller-mode erratum.
  - Other MCUs compile the same code as before.
  - A genuine bus error is no longer reported in controller mode either. The erratum says a BERR "has no effect on the I2C-bus transfer in controller mode", and its workaround is "No other action is required". So the flag does not tell a spurious error from a genuine one, and a broken transfer still ends by NACK or timeout.

## ADC, RNG, RTC backup registers

Done 2026-12-05 (ChibiOS `3bdff5260`; ArduPilot `AP_HAL_ChibiOS:`, `AP_Bootloader:`, `hwdef:` and `modules:` commits after `06cd4d24b4`; builds and links only, nothing run). Board checks in hardware-checks.md.

### RTC backup registers (`hwdef/common/stm32_util.c`)

- 32 registers `TAMP_BKPxR` at TAMP + 0x100 (RM0486 62.6.19), the G4 code path. ArduPilot uses BKP0 (fast boot) and BKP1-19 (watchdog persistent data); `AP_FASTBOOT_ENABLED 0` is gone from `STM32N657xx.py`.
- Every access first sets `RCC_APB4ENR1.RTCAPBEN` (through APB4ENSR1): the TAMP registers need only the APB clock, not the RTC kernel clock (62.3.2); the enable is reset by a system reset, and any access to an unclocked peripheral freezes the system (RCC 14.6.9).
- Writes first set `PWR_DBPCR.DBP` (13.9.8, 62.3.4), also cleared by every system reset. The PWR clock is on from ChibiOS `hal_lld_pwr_init`.
- Security: after a backup-domain reset TAMP grants secure and non-secure, privileged and unprivileged access (62.3.5, 62.3.7); the CPU uses the secure alias anyway.
- Backup registers are kept across system resets, erased by a tamper event and read as 0 while a tamper flag is set (62.6.19). BKP0-7 can hold the boot hardware key: once `TAMP_SECCFGR.BHKLOCK` is set they read 0 (62.3.8). The boot ROM manual UM3234 never mentions it, so they should be free in dev boot; checked on the board.
- Errata ES0620: ES_20, `RCC_BDCR.VSWRST` (backup domain software reset) does not work with the SMPS, no workaround. ArduPilot never uses it.

### Board ID

`AP_HW_NUCLEO_N657X0Q 1178` in `Tools/AP_Bootloader/board_types.txt`, used by the Nucleo hwdef (was the placeholder 1000). The file's rules (top comment): new IDs in 1001-7199 (`check_board_ids` in `check_branch_conventions.py`), fill gaps, avoid the vendor-reserved blocks. 1178 sits in a gap of the general list after `AP_HW_CrazyF405 1177` and appears in no commit of any branch (`git log -G`). 1153 was the other free gap, but it sits inside VRBRAIN's 1151-1154 run. An upstream PR must claim it.

### ADC (ChibiOS `STM32N6xx/hal_adc_lld.c`)

- **Driver: platform-local, derived from ADCv7** (decided 2026-12-05). Register layout matches U3's ADCv7 (same `ADC_TypeDef`, CFGR1/CFGR2, SMPR codes 1.5-1499.5, SQR, PCSEL, DMA3 with a linked-list circular mode), but five things differ: no `ADVREGEN`/`LDORDY` (ADCv7 writes ADVREGEN), a software calibration (ADCv7 polls ADCAL to clear, which never happens on N6), one IRQ for ADC1 and ADC2 (U3 has two), no `TSEN`/`PRESC` in CCR, and ADCv7's `#error` for anything but U3. Five `#if` branches in a U3 driver would be harder to keep than a 600-line copy, and ADCv7 stays untouched. ChibiOS keeps platform-local ADC drivers for F1, F37x and L1, so the layout has precedent. No dual mode (`#error`).
- **Start sequence** (RM0486 32.4.6, 32.4.8, 32.4.9, ST's `stm32n6xx_hal_adc(_ex).c` on GitHub as cross-check): clear DEEPPWD; ADEN, wait ADRDY (ADEN set again if it reads 0, as ST's HAL does); calibration with ADEN = 1: CFGR1 = 0 (single, 12-bit, no DMA), ADCAL = 1, CALFACT = 0, eight conversions by ADSTART, average; if 0 set CALADDOS and repeat; store CALADDOS and the average in CALFACT_S; clear ADCAL. CALFACT is writable only with ADEN = 1 and ADCAL = 1 (32.6.3). Single-ended only (steps 1-10 and 18): ArduPilot has no differential inputs. If the average is still 0 with CALADDOS, the factor stays 0 without CALADDOS. All polled, as `adcStart` runs locked.
- One microsecond wait after writes that must reach the kernel clock domain before the next step: four kernel cycles are required when HCLK is faster (32.4.3).
- `adc_lld_start_conversion` writes CR with only the bit it sets (ADSTART, ADSTP, ADDIS): ADEN must not be written while set (32.4.10). The group's `ccr` can only add VREFEN/VBATEN, so `adcSTM32EnableVREF()` survives.
- **Kernel clock: hsi_div_ck / 2 = 32 MHz** (RCC_CCIPR1 ADC12SEL = 5, ADCPRE = 1; RM0486 14.10.50). DS14791 Table 98: fADC 0.7-70 MHz. HSI does not depend on the PLL setup and is already on for the UARTs. HCLK (200 MHz) would need /3 or more. Build-time check against 70 MHz in `hal_lld.h`.
- IRQ: `ADC1_2_IRQn` 46, vector `VectorF8`, one handler serving both units. DMA requests ADC1 7, ADC2 8 (RM Table 98, already in the registry). RCC: AHB1ENR bit 5 `ADC12EN`, AHB1RSTR bit 5.
- ArduPilot (`AP/AnalogIn.cpp`): CFGR1 `CONT | RES_12BITS` (12 bits is the maximum, RM Table 238), PCSEL for each channel (32.4.12), sample time 1499.5 cycles (47 µs per channel at 32 MHz; the longest code, as G4 and L4 take theirs, 640.5). `stm32n6_mcuconf.h` turns ADC1 on only when hwdef.h has analog pins, else `HAL_USE_ADC FALSE`; ADC2 in a hwdef would mean H7-style dual mode, which the driver rejects.
- Nucleo (UM3417 Table 17, MB1940 schematic): VREF+ is VDDA1V8 (R146 0 Ω), so the range is 0-1.8 V (`STM32_VDD 180U`). Arduino A0-A5 reach the MCU through a 470 kΩ/560 kΩ divider and a TSZ122 follower (gain 0.544, read from the schematic's text, to confirm on the board), so the hwdef's `SCALE(1.84)` reports header volts. A0 = PA8 (INP5) as battery voltage, A1 = PA9 (INP10) as battery current, both with scale 1.0 and `HAL_BATT_MONITOR_DEFAULT 4`, so BATT voltage and current read the header volts.
- Errata ES0620 ADC items (ADITF6_ES_2 to _11) concern dual, injected or interleaved modes only.
- `ADC_OR` OP0/OP1 (reference buffer, bandgap) are left at reset.

### MCU temperature and VREFINT (`AP_HAL_ChibiOS/AnalogIn.cpp`)

Done 2026-12-05 (builds only). `HAL_WITH_MCU_MONITORING` is on for every N6 (`STM32N657xx.py`). It follows H7's structure: `_mcu_temperature`, `_mcu_voltage` and its min/max, reported through `AnalogIn` and logged as on H7. The N6 measurement is separate code under `STM32N6`.

- VREFINT:
  - ADC1 channel 17 (RM0486 Table 241). The generator appends it as ADC1's last channel instead of H7's ADC3 pair, and rejects a hwdef that already uses pin 254 or ADC2.
  - `adcSTM32EnableVREF` sets CCR VREFEN.
- Calibration:
  - VREFINT_CAL is BSEC fuse word 110, bits 11:0: the raw 12-bit value at VREF+ = 1.8 V (DS14791 Tables 30, 31; nominal 1820 for 0.8 V).
  - The word is not shadowed, so it is reloaded first: OTPCR ADDR = 110 with PROG and PPLOCK clear, nothing programmed. ST's `HAL_BSEC_OTP_Reload` does the same (RM0486 4.3.6).
  - Before reading, the code checks SRLOCK, waits for BUSY to clear, then checks DISTURBF/DEDF/AMEF.
  - The BSEC clock is turned on if it is off, and stays on (ES0620 ES_2).
  - A value outside 1640-2000 falls back to 1820.
- VREF+ = 1.8 V x VREFINT_CAL / VREFINT_DATA (RM0486 32.4.33). This is the H7 formula with 1.8 V and 12 bits in place of 3.3 V and 16 bits; on the Nucleo VREF+ is VDDA1V8.
- Temperature: the N6 has no ADC temperature channel, so it comes from the digital temperature sensor, DTS (RM0486 chapter 33). Sensor 0 runs in continuous 12-bit mode:
  - The sequence is ST's HAL init, config and start: the clock synthesiser makes 4 MHz from hsi_div8; the SDA registers are TIMERR 256, CFGR 0x01 and CR 0x10A.
  - Each 1 kHz tick takes the latest sample if `SMPL_DONE` is set and TYPE/FAULT are clear.
  - It converts with DS14791 Table 102: T = 59.7 + 204.4 x (N / 4094 - 0.5) - 0.16 x 4 (fclk_ts in MHz). N is TS_DATA[11:0] at 12-bit resolution (RM0486 33.3.7), so the sample is masked with 0xFFF; the CMSIS `SAMPLE_DATA` mask covers 16 bits.
- Unverified until the board: the DTS sequence (RM0486 gives no step list, ST's HAL was the source), the fuse value and the plausibility range (hardware-checks.md).

### RNG (`hwdef/common/board.c`)

- Kernel clock: HSIS, 64 MHz, fixed (RCC kernel clock table; HSIS runs from reset). Bus clock `RCC_AHB3ENR.RNGEN`.
- **Configuration C of RM0486 Table 398**: NISTC 0, RNG_CONFIG1 0x0F, CLKDIV 0, RNG_CONFIG2 0, RNG_CONFIG3 0xD, HTCR 0x0000AAC7 (RNG_CR bits 0x00F00D00). The table was validated with rng_clk at 64 MHz and clock error detection on (47.6.2), so CLKDIV stays 0.
- **AN4230's N6 values not used (2026-12-05, for the owner to confirm).** AN4230 Rev 15 Table 3 recommends for STM32N6 RNG_CR 0x08F00D00 and HTCR 0x6A93, NSCR default, "for the entropy source to be compliant with NIST SP 800-90B", and says these configurations "correspond to an RNG clock of 48 MHz". They are ST-recommended, not certified: the Certificate column is "-" for STM32N6 (no SP800-90B certificate). The N6 RNG kernel clock is hsis_osc_ck, a fixed 64 MHz with no selection mux and no divider to 48 MHz (RCC kernel clock table, max 64 MHz), and neither AN4230 nor RM0486 says the 48 MHz values hold at 64 MHz. RM0486 validated configuration C at 64 MHz, so it stays. Decoded, 0x08F00D00 is CONFIG1 0x0F (bits 23:20), CLKDIV 0, CONFIG2 0, NISTC 0, CONFIG3 0xD, plus bit 27, which lies outside RNG_CONFIG1 as RM0486 Table 398 ([25:20]) and the CMSIS header (`RNG_CR_RNG_CONFIG1_Msk` = 0x3F << 20) define it; the RM's register description gives both [27:20] and [25:20]. AN4230 note 4: the OTP `rng_htcr_value` applies only to the boot ROM; set it to 0x6 (HTCR 0xAAC7), the application then writes its own HTCR.
- Sequence (47.3.4, 47.3.5, 47.7.1, 47.7.5): `CR = CONDRST | config`, `HTCR = 0xAAC7`, `CR = config | RNGEN`. Config bits and HTCR are taken only while CONDRST is set. No interrupt enable (H7 sets IE without a handler). ES0620 ES_34 is documentation only (the boot ROM's HTCR value 6 is 0xAAC7).
- `chibios_hwdef.py` sets `HAL_USE_HW_RNG TRUE` for N6 as for H7. `stm32_rand_generate*` in `stm32_util.c` (SEIS/CEIS, DRDY) work unchanged.

## USB and FDCAN

Done 2026-12-05 (ChibiOS `c24bd5923`, `263e72a0f`, `002d66c47`; ArduPilot `AP_HAL_ChibiOS:`, `modules:` and `hwdef:` commits after `6e03040af5`; builds and links only, nothing run). Board checks in hardware-checks.md.

### USB OTG1 (ChibiOS `LLD/OTGv1`, `STM32N6XX` branch)

- **Full speed first, high speed later** (owner, 2026-12-05): the HS core runs at full speed over its embedded HS PHY, `DCFG.DSPD = 01`. High speed would need `DSPD = 00`, `TRDT` for HS, endpoint sizes and descriptors for 512-byte bulk packets, and ArduPilot's `usbcfg` to report HS; to be done once FS works on the board. No OTG internal DMA (as every ArduPilot board). OTG2 is not supported (`#error`).
- **Bring-up in `usb_lld_start`**, the RM0486 72.2.2 reset sequence in the order of ST's `STM32CubeN6` USB examples (`RESET_USB_MACRO`, `cdc_usb_otg.c`):
  1. `RCC_CCIPR6`: OTGPHY1SEL = 00, OTGPHY1CKREFSEL = 1 (PHY reference from hse_div2_osc_ck, RM0486 14.10.55). Both sources come from the running HSE (ES_29).
  2. `PWR_SVMCR3.USB33SV` = 1. USB33RDY is not waited for: ES_35 says the USB33 monitor does not work; ST's `HAL_PWREx_EnableVddUSB` only sets the bit too.
  3. OTG1EN and OTGPHY1EN in AHB5ENR with their LPEN bits (clocks kept in CSleep, so WFI in idle does not stop USB).
  4. OTG1RST, OTGPHY1RST and OTG1PHYCTLRST asserted (AHB5RSTSR).
  5. `RCC_HSECFGR.HSEDIV2SEL` = 1: hse_div2_osc_ck = 48 MHz / 2 = 24 MHz (RM0486 14.10.14).
  6. OTG1PHYCTLRST released, 1 ms.
  7. `USBPHYC_CR.FSEL` = 010 (24 MHz), read-modify-write. The CMSIS `USB_USBPHYC_CR_FSEL_2` is wrong (0x3 << 4), so the driver writes `2U << FSEL_Pos`.
  8. OTGPHY1RST released, 1 ms (RM: at least 50 µs for the PHY PLL).
  9. OTG1RST released.
- The core is then set up as for other families, with these N6 differences: `GUSBCFG` without PHYSEL (bit 6 reserved on this core), `GCCFG` = VBVALEXTOEN | VBVALOVAL (bits 24, 23: RM0486 73.14.18 calls bit 24 VBVALOVEN and says the override is always active on this device) plus the shared `GOTGCTL` BVALOEN | BVALOVAL, so the B-session is forced valid (ES_4). The H7 `rccDisableUSB2_HSULPI()` WFI patch is not used.
- **TRDT 9 at full speed too**: RM0486 Table 745 gives 9 as the minimum for AHB ≥ 30 MHz (HCLK is 200 MHz). ST's HAL (`USB_SetTurnaroundTime`) uses 6 in FS for hclk ≥ 32 MHz; the RM value is kept, the slower setting.
- **Core reset with bounded waits** on N6 (`halRegWaitAllSet32X`/`AllClear32X`, 10 ms each): `GRSTCTL.CSRST` only clears with the PHY's 60 MHz clock running, so a PHY that does not lock leaves USB down instead of hanging `usbStart`. The other families keep the unbounded loops. RM0486 73.14.5 also has `CSRSTDONE` (bit 29, "cleared by the application along with CSRST"); ST's HAL polls CSRST only, as this driver does.
- `usbStart` runs `usb_lld_start` locked: the 2 ms of PHY delays run with interrupts off, once at boot.
- **`usb_lld_stop`** asserts the three resets, stops the clocks, and puts OTGPHY1CKREFSEL, HSEDIV2SEL and USB33SV back to reset values. OTGPHY1CKREFSEL is in the ES_28 list (must be at its reset value before a software reset). ArduPilot's `Scheduler::reboot` does not call `usbStop`, so on a reboot the bit is still 1: the general ES_28 restore before every software reset clears it with USART1SEL (Phase 4 J5, clocks-power.md Errata). The bootloader stops USB before it jumps to the app.
- Registry: 8 endpoints besides EP0 and 1024 words of FIFO RAM (RM0486 Table 736: 9 bidirectional endpoints, 4 KB). `STM32_OTG1_FIFO_MEM_SIZE`/`STM32_OTG2_FIFO_MEM_SIZE` became defaults a registry can override. `OTG_FS_ADDR` = `USB1_OTG_HS_BASE` (0x58040000 secure); USBPHYC at 0x5803FC00. IRQ 177, `Vector304`, priority 14 as on H7.
- RIFSC left at reset, as for UART, SPI and I2C: the secure CPU reaches OTG1 and the USBPHYC registers through the secure aliases.
- Other families: `testhal/STM32/multi/USB_CDC` for F407, F746, H743 and H723 link to the same image before and after (only the `__TIME__` strings differ).
- ArduPilot: hwdef keyword `USB_OTG1 1` (the OTG1 pins are dedicated, not GPIOs; MCU file flag `USB_OTG1_DEDICATED_PINS`), see ardupilot-hooks.md. `stm32n6_mcuconf.h` has the USB settings.
- Nucleo USB-C (CN8): TCPP03-M20 left with EN low (PA7 not driven, no UCPD): dead-battery mode, Rd on CC, so a host sees a sink and supplies VBUS (DS13618 6.2, Tables 11-12).

### FDCAN (ArduPilot `CANFDIface.cpp`)

- **Kernel clock IC19 = PLL1 / 15 = 80 MHz** (ChibiOS `STM32_IC19_DIV`, `STM32_FDCANSEL_IC19`; RM0486 14.10.45, 14.10.52). 80 MHz is what `CANFDIface.cpp` asserts and what H7 and G4 run. IC19SEL resets to PLL4, so the whole IC19CFGR is written; IC19 is enabled with IC1/2/6/11 before the CCIPR3 switch (ES_29). Limit 150 MHz, checked at build time; `HAL_EXPECTED_STM32_FDCANCLK` 80 MHz checked in `system.cpp`.
- Register map and message RAM as H7 (RXESC, TXESC, configurable start addresses), so N6 takes the H7 path: 78 filter, 108 RX FIFO0 and 126 TX FIFO words per interface. `MESSAGE_RAM_END_ADDR` is now `SRAMCAN_BASE + 0x9FC` (H7 value unchanged at 0x4000B5FC): two interfaces fit, a third would need a larger limit (the N6 SRAMCAN is 10 KB like H7's).
- Clock and reset through `RCC_APB1ENR2.FDCANEN`/`RCC_APB1RSTR2.FDCANRST` (ChibiOS `rccEnableAPB1H`, with the sleep clock); no separate message RAM enable exists. The N6 header calls ILS bit 25 `FDCAN_ILS_BOL` (H7: `BOE`).
- IRQs: FDCAN1 IT0/IT1 180/181 (`Vector310/314`), FDCAN2 182/183 (`Vector318/31C`), FDCAN3 184/185 (`Vector320/324`), priority `CORTEX_MAX_KERNEL_PRIORITY` as on H7. FDCAN3's handlers were never mapped to their vectors on any family (G4-ESC's FDCAN3 had no interrupt): fixed in its own commit, to offer upstream.
- CAN FD: `HAL_CANFD_SUPPORTED` 4 by default, as H7.
- ES0620 FDCAN items do not apply to this driver: ES_3 needs edge filtering (CCCR.EFBI, left 0), ES_4 needs dedicated Tx buffers next to the FIFO (TXBC.NDTB is 0), ES_5 needs DAR mode (not used).
- Nucleo: FDCAN1 RX PD0 (Arduino D2), TX PH2 (Morpho), AF6, as ST's FDCAN example; not PA11/PA12 (PA11 is UCPD1_VSENSE). The board has no transceiver.
- DMA: neither uses a DMA channel (OTG FIFOs by the CPU, FDCAN through its message RAM); the Nucleo's GPDMA1 list above is unchanged.

## SDMMC (microSD)

Done 2026-12-05 (ChibiOS `4af40fd9b`, `0d6c4e446`; ArduPilot `AP_HAL_ChibiOS:`, `hwdef:` and `modules:` commits after `b26c06ed02`; builds and links only, nothing run). Board checks in hardware-checks.md.

- **Driver**: ChibiOS `LLD/SDMMCv2` unchanged, included by the N6 `platform.mk`. The N6 has the single `IDMABASER` of H5/U3; the N6 registry defines `IDMABASE0` as `IDMABASER`, so the shared driver's family guard (`hal_sdc_lld.c:45`) stays as it is. SDMMC1 and SDMMC2 in the registry, IRQs 174/175 (`Vector2F8`/`Vector2FC`, priority 9 as on H7), clocks and resets in AHB5 (SDMMC1EN/RST bit 8, SDMMC2EN/RST bit 7, with the sleep clock).
- **Kernel clock: HCLK, 200 MHz** (`STM32_SDMMCxSEL`, RCC_CCIPR8 SDMMC1SEL[1:0] and SDMMC2SEL[5:4] = 00, the reset value, written in `hal_lld_clock_switch`; RM0486 14.10.57 calls source 00 hclk, Table 72 calls it sys_bus2_ck, 200 MHz max; the port takes `STM32_HCLK`). Being the reset value, it also keeps CCIPR8 out of the ES_28 restore before software resets (boot.md). The other sources (per_ck, IC4, IC5) are not handled. SDMMC_CK = kernel clock / (2 x CLKDIV): 400 kHz at CLKDIV 250 for identification, 25 MHz at 4 (default speed), 50 MHz at 2 (high speed, SDR25), all exact. Limit 208 MHz (RM0486 Table 76), checked at build time. `STM32_SDC_MAX_CLOCK` caps the card bus at 50 MHz as on H7. ST's STM32N6570-DK `SD_ReadWrite_DMA` example also clocks SDMMC2 from HCLK.
- **RIF** (ChibiOS `hal_lld_init`, when the SDC driver uses the instance): RIFSC RISC_SECCFGR1/PRIVCFGR1 bit 21 (SDMMC1, RISUP 53) or bit 22 (SDMMC2, RISUP 54) set, and RIMC_ATTR2 (SDMMC1) or RIMC_ATTR3 (SDMMC2) = MPRIV | MSEC | MCID 1 (0x310). Indexes from RM0486 Table 22. The RISUP SEC bit is needed: with a nonsecure RISUP the RIMC MSEC bit is ignored and the IDMA is forced nonsecure ("secure guard", RM0486 6.3.4). The AXI SRAMs are secure, privileged, CID 1 only after reset (RISAF default, RM0486 7.4.3), so the IDMA needs those attributes and no RISAF is written. ST's DK example sets the same (`HAL_RIF_RIMC_ConfigMasterAttributes(..., CID_1, SEC | PRIV)` and the RISC slave SEC | PRIV). The secure peripheral needs secure pins (RM0486 15.3.16): GPIOs are secure after reset and nothing changes that.
- **Memory and caches**: SDMMC1/2 sit on the AXI interconnect only; AHBSRAM1/2 is reached by the CPU, GPDMA1 and HPDMA1, not by SDMMC (RM0486 2.1). So SD transfers use AXI SRAM (`HAL_MEMORY_REGIONS` flag 4, cacheable), as on H7: `sdcard.cpp` takes the H7 branch (bounce buffer of `AP_FATFS_MAX_IO_SIZE`, falling back to `AP_FATFS_MIN_IO_SIZE`, from `malloc_axi_sram`), `malloc_axi_sram` and `MEM_FILESYSTEM` allocations use flag 4, and `mem_is_dma_safe` accepts filesystem buffers only in flag-4 regions with 32-byte aligned address and size (whole cache lines). `bouncebuffer.c` already does H7's maintenance on N6: clean before an IDMA write to the card, invalidate after a read. DTCM (flag 2) is not reachable and never used for SD. Non-filesystem DMA on N6 is unchanged (AHBSRAM, non-cacheable). The driver's own 512-byte buffers (`__nocache_sd2_buf`) are plain `.bss` in AXISRAM1 but only reach the IDMA through the bounce buffer. One gap shared with H7: if every AXI heap is full, `malloc_flags` falls back to the DMA reserve heap (AHBSRAM), which the IDMA cannot reach; with about 2 MB of AXI heap this is not expected.
- **ArduPilot**: SDMMC2 pins in the hwdef give `HAL_USE_SDC`, `STM32_SDC_USE_SDMMC2` and FATFS through the generator's generic SDMMC2 path; the board adds `FATFS_HAL_DEVICE SDCD2` and `HAL_OS_FATFS_IO 1` as H7 SDMMC2 boards do. The generator no longer passes SDMMC to the DMA resolver on N6 (IDMA, as H7). Crash dump to SD stays off: the N6 dumps to the NOR (boot.md, Crash dumps in the NOR), and the generator's `supported_sdc` list (H7, F7, L4) is left without N6. USB mass storage (`supported_mcu` F4, F7, H7) is not extended either: not asked for, and untested.
- **Signal levels**: 3.3 V only, default and high speed. No UHS-I (the 1.8 V switch needs a level shifter and `SDMMC_POWER.VSWITCH` handling that the driver lacks).
- **Nucleo**: SDMMC2 4-bit on Morpho CN3 (fitted; UM3417 8.6, Table 20): CK PC2 (pin 3), CMD PC3 (pin 25), D0 PC4 (pin 13), D1 PC5 (pin 15), D2 PC0 (pin 17), D3 PE4 (pin 21), all AF11 (DS14791, `STM32N657xx.py`), the pins ST's DK example uses. 3V3 on CN3 pin 16, GND on pins 19, 20, 22. These six pins are the VDDIO5 group (CN3 pin 31), fed from the board's 3.3 V VDDIO supply (UM3417 power tree), VDDIO5VRSEL left at 0 (3.3 V range), VDDIO5SV set at startup (`hal_lld_iocomp_init`). The board has no card socket: a microSD breakout with pull-ups on CMD and D0-D3 is wired to CN3 (the hwdef also turns on the internal pull-ups, as for every SDMMC board). PC3/PC4 in UM3417's USB-PD table belong to the ST-LINK MCU, not the N657. SDMMC1 was not used: its D1/D3 (PC9/PC11) are on CN2, not fitted, and its CMD (PH2) is the hwdef's FDCAN1 TX.
- **Pin speed**: the generator's default (medium), as the H7 SDMMC boards. With wires to a breakout, 50 MHz may need `BRD_SD_SLOWDOWN`.

## XSPI (external NOR)

Done 2026-12-05 (ChibiOS `66f44471e` driver, `2ee6a2ea6` platform; builds only, nothing run). Owner decisions and the NOR layout in boot.md (XSPI driver); board checks in hardware-checks.md (Phase 4).

- **Driver**: new `LLD/XSPIv1/hal_wspi_lld.{c,h}`, from `OCTOSPIv1`, WSPI API unchanged (`wspiCommand/Send/Receive`, `wspiMapFlash`). Instances XSPI1-3 (`STM32_WSPI_USE_XSPIx`), IRQs 170-172 (`Vector2E8/2EC/2F0`), CMSIS secure aliases. Config fields `cr` (only CSSEL, MSEL, NOPREF, NOPREF_AXI are taken), `dcr1`-`dcr4`; the driver field is `xspi` (was `ospi`). `STM32_DCR1_MTYP_MACRONIX` (MTYP 001), 6-bit CSHT, DEVSIZE = 2^(n+1) bytes. No `STM32_DCR1_CK_MODE`: clock mode 3 does not exist on the XSPI, so `WSPIDEV_MODE3` fails at compile time. `WSPI_CFG_SIOO` (CCR bit 31) is masked off: reserved on the XSPI.
- **Data by interrupt, no DMA**: FIFO threshold 32 bytes (half of 64). Read: FTIE on, the ISR drains `SR.FLEVEL` bytes per interrupt. Write: the FIFO is filled before returning to the HAL (the first DR write starts the transfer, RM0486 28.4.10), FTIE refills it. TCF with no bytes left calls `_wspi_isr_code`; TCF while bytes remain is left set so the interrupt comes back. Commands without data finish on TCF the same way (`wspiCommand` waits for the interrupt). TEF (address beyond DEVSIZE) aborts and calls `_wspi_error_code`. Each operation first waits for BUSY = 0 (FMODE, CCR, TCR, DCRx are writable only then).
- **Stop and abort**: `wspiStop` waits for BUSY = 0 before clearing EN (ES0620 ES_62/64); aborts are preceded by a DSB and bounded to 1 ms (`halRegWaitAllClear32X`). Unmap: DSB, ABORT, clear flags (RM0486 28.4.21).
- **XSPIM**: at `wspiInit`, if `XSPIM_CR` differs from `STM32_WSPI_XSPIM_CR` (direct mode by default), every XSPI whose clock is on is idled (abort when BUSY, EN = 0, RCC reset) and the XSPIM is reset and written (it may change only with all XSPIs off, RM0486 29.4.3). Not done when the setting already matches, so a system running from another XSPI is not disturbed. XSPI3 is allowed only in multiplexed mode (direct mode leaves it no port). The XSPIM clock stays on.
- **Fixes over OCTOSPIv1** (H7 `LLD/OCTOSPIv1` left unchanged): SSHIFT/DHQC per instance (OCTOSPIv1 builds WSPID2's from OCTOSPI1's settings); the prescaler is set on every `wspiStart`, so a restart in READY state (as `WSPIDevice.cpp` does) no longer writes an uninitialised value to DCR2.
- **Clocks and supplies**: see clocks-power.md (IC3 50 MHz, CCIPR6 XSPI2SEL, VDDIO3SV).
- **RIF: none needed.** XSPI1/2/3 and XSPIM are RISUP 86/87/88/89 (RM0486 Table 20), slaves only, not in the RIMU master list (Table 22). The RIFSC resets all RISUPs to SEC = 0, which grants secure and nonsecure access (RM0486 6.3.1, 6.4.2), so the secure CPU reaches the registers as with UART and SPI. Not covered: the memory-mapped window (RISAF on the XSPI ports) and DMA (would need `dma3RIFInit` and the HPDMA secure mode), both unused.
- **Not done**: DMA, octal, DTR/DQS, the delay-block calibration (SDR at 50 MHz needs none), memory-mapped mode beyond porting the code (untested; not used: no XIP), HyperBus.
- **Nucleo pins** (XSPIM port 2, AF9, `STM32N657xx.py`, set in the Nucleo hwdef): PN1 NCS1, PN6 CLK, PN2 IO0, PN3 IO1 for 1-line; PN4/5/8-11 IO2-7 and PN0 DQS0 for octal later; PN7 (NCLK) unused. All eleven are on AF9 at high speed, as ST's BSP sets them for every mode. No contention in 1-line SPI: the XSPI drives IO2 low, IO3 high and IO4-7 low (RM0486 28.4.6), and the flash uses SIO2-7 only in 8-line mode (no WP# or HOLD# function) and drives DQS only with DOS or DTR on (datasheet pin description). NCS1 has the pull-up, so CS# stays high while the pin is reconfigured (choice, safer than floating).
- **ArduPilot layer** (2026-12-05, builds only, ardupilot-hooks.md): `HAL_USE_XSPI` in `AP_HAL/board/chibios.h` from `STM32_WSPI_USE_XSPIx`; `WSPIDevice.h` takes the OCTOSPI CCR layout for XSPI with `CFG_SIOO` 0; `WSPIDevice.cpp` reads `xspi->SR.BUSY`, sets DCR1 to MTYP Macronix (`HAL_XSPI_MTYP` overrides it), DEVSIZE, CSHT and the clock mode, checks the requested clock against `STM32_XSPIxCLK`, and skips the DMA bounce buffer (the driver moves data with the CPU). `stm32n6_mcuconf.h`: IC3 / 24, XSPI2SEL IC3, prescaler = `STM32_XSPI2CLK / HAL_XSPI2_CLK` (1 at 50 MHz), XSPI IRQ priority 10.
- **Nucleo device** (`XSPIDEV mx25um XSPI2 MODE1 50*MHZ 31 3`): mode 0 (`MODE1` is CPOL 0 CPHA 0 in `WSPIDevice.h`), 50 MHz, CS# high 3 clocks = 60 ns (tSHSL 40 ns after program or erase, datasheet Table 24). DEVSIZE 31 (4 GB) instead of 25 (64 MB): the XSPI sets TEF on an indirect address beyond DEVSIZE, and RDCR2 needs the addresses 0x40000000 (OTP boot-mode bits) and 0x80000000; the driver checks the 64 MB array bounds itself. No memory-mapped mode is used, so the window size does not matter.
- **Flash driver `AP_FlashIface_MX25UM`** (`libraries/AP_FlashIface/`, fixed parameters, no SFDP; `AP_FlashIface_JEDEC` unchanged), datasheet v1.6 command tables 6-9:
  - `init`: RSTEN `66h` + RST `99h`, 40 µs, then RDID `9Fh` until `C2 80 3A` and WIP 0, up to 100 ms (tREADY2 after an interrupted chip erase); warns if WPSEL (OTP) is set.
  - `read`: READ4B `13h`, 1-line, 4-byte address, no dummy (66 MHz limit, we run 50), 4 KB per command.
  - Program: WREN `06h`, RDSR `05h` must show WEL, PP4B `12h` up to the page end (256 B), WIP polled (timeout 1.5 ms = 2 x tPP max), then RDSCUR `2Bh` P_FAIL. Blocking: returns with `delay_us` 0.
  - Erase: BE4B `DCh` 64 KB (the sector unit, 1024 sectors) or SE4B `21h` 4 KB (`min_erase_size`), after WREN and WEL; non-blocking, delay/timeout 220/4000 ms and 25/800 ms (typical, 2 x max). `is_device_busy` polls WIP and, when a pending erase ends, records RDSCUR E_FAIL (`last_erase_failed()`, also checked by `verify_sector_erase`). A `start_erase_offset` overload sends E_FAIL to the caller's own flag instead (crash dumps), so the two users of the flash cannot overwrite each other's result.
  - `read_cr2(addr)`: RDCR2 `71h`, read only. Never sent: WRSR, WRCR2, WRSCUR, chip erase (`start_mass_erase` returns false: it would erase the FSBL). XIP returns false.
  - ECC covers 16-byte chunks; programming a chunk twice between erases turns its ECC off until erased (datasheet 12-1). Callers should program whole aligned chunks once.
  - A flash left in octal mode by another tool fails RDID (the reset commands are sent in 1-line only); a power cycle recovers it.
  - App: the device is `hal.wspi->get_device("mx25um")`, each public call holds the bus semaphore. Bootloader: a static `WSPIDeviceManager`, no semaphore, as JEDEC. Built into an app when the hwdef has a WSPI device (`WITH_FLASHIFACE`, ardupilot-hooks.md). Test: `examples/mx25um_test` (hardware-checks.md, Phase 4).

## Order of work (smallest first)

1. IWDG, RNG, RTC backup registers. 2. EXTIv1/SDMMCv2 guards. 3. GPIOv2 ports N-Q, EXTI fix, MCU file. 4. I2Cv4. 5. USARTv3 without DMA. 6. TIMv1 layout, DBSS, TIM18. 7. FDCAN. 8. ADCv7. 9. SPIv4. 10. DMA3v1 for 2 x 16 channels. 11. ArduPilot DMA layer. 12. USB HS PHY. 13. Ethernet.

## Unresolved

GPDMA vs HPDMA memory reach; why G4 works without DBSS; TIM18 basic vs DMA requests; GPDMA CID registers; LPTIM, I3C, RTCv3 source not compared.
