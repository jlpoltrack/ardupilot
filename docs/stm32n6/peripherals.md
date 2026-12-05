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
| USB OTG HS (73), USBPHYC (74) | OTGv1 | core identical, PHY glue new | No PHYSEL, different GCCFG, VBUS valid via GOTGCTL overrides (ES_4: VBUS sense unusable), USBPHYC_CR.FSEL. Two instances. |
| SDMMC (30) | SDMMCv2 (H5) | identical | Family guard `hal_sdc_lld.c:45`. Internal IDMA, no GPDMA channel. |
| FDCAN (71) | ArduPilot `AP/CANFDIface.cpp` (H7 path) | identical to H7 | Guards `defined(STM32H7)` at :52, 66, 588; RCC at :474-481; 80 MHz assert :93; message RAM 0x5000C000 secure. |
| ADC (32) | ADCv7 (U3) | minor | No ADVREGEN (LLD writes it), no PRESC/TSEN in CCR, 12-bit, ADC1/2 only. `AP/AnalogIn.cpp:570-600`. MCU temperature via DTS (ch33). |
| RTC (61) | RTCv3 (H5) | identical by offsets | ArduPilot uses only backup registers. |
| IWDG (59) | ArduPilot `watchdog.c` | identical core | Base address table, reset cause. |
| RNG (47) | direct | minor | May need conditioning-reset sequence. |
| ETH (76) | MACv2 | minor-moderate | Two queues, gigabit. Later. |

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

- **SPI driver: SPIv4 with the SPI v2 API** (decision to confirm, owner). SPIv4 is ChibiOS's maintained driver for this SPI block on DMA3 (H5, U3) and needs no change to SPIv3, which every H7 board uses. Extending SPIv3 to DMA3 would mean either a second DMA path inside an H7-critical driver or a ChibiOS driver depending on ArduPilot's `stm32_dma3_compat.h`. The cost is a v2 path in `AP/SPIDevice.cpp`, keyed on `HAL_LLD_SELECT_SPI_V2`, which no other ArduPilot platform defines:
  - Mode and divisor in CFG2/CFG1 as on H7; `data_cb`/`error_cb` instead of `end_cb`; no `dummytx`/`dummyrx`: SPIv4 keeps its own fill and sink words (`__dma3_spiN`, linked into `.dma3`, so non-cacheable AHBSRAM at 0x38000000 in ArduPilot).
  - Waits with `spiSynchronizeS()`. A v2 error wakes the waiter and leaves the driver active, so any result other than `MSG_OK` aborts (`spiAbort` = `spiStopTransfer`). v1 boards keep the timeout-only check.
- **Kernel clocks: hsi_div_ck, 64 MHz, for SPI1-6 and I2C1-4** (RCC_CCIPR9 SPIxSEL = 5, RCC_CCIPR4 I2CxSEL = 5; RM0486 14.10.53, 14.10.58). PCLK (200 MHz) is above the SPI4/5 limit of 133 MHz (RCC kernel clock table; 200 MHz for SPI1/2/3/6, 100 MHz for I2C). HSI is already on for the UARTs (HSIDIV /1), and gives exact SPI rates 32, 16, 8, 4, 2, 1, 0.5, 0.25 MHz: ArduPilot's 1/2/4/8/16 MHz requests are met exactly, 20 and 24 MHz requests run at 16 MHz. 64 MHz also meets the 10 MHz Fast-mode minimum of ES0620 I2C ES_7. Build-time checks: ChibiOS against the RCC limits, ArduPilot that the I2C clock is 64 MHz (the TIMINGR values assume it).
- **I2C TIMINGR at 64 MHz** (RM0486 63.4 "I2C timings" and controller initialization; worst-case tr/tf from Table 607, tAF 50-230 ns from DS14791 Table 116, DNF 0, analog filter on):

  | Speed | TIMINGR | PRESC | tPRESC | SCLDEL (min) | SDADEL (range) | SCLH / SCLL | tHIGH / tLOW (min) | fSCL |
  |---|---|---|---|---|---|---|---|---|
  | 100 kHz | 0xF0421115 | 15 | 250 ns | 4 (4.0) | 2 (0.81-8.63) | 17 / 21 | 4.5 / 5.5 µs (4.0 / 4.7) | 98.4 kHz |
  | 400 kHz | 0x7032060B | 7 | 125 ns | 3 (2.2) | 2 (1.62-2.46) | 6 / 11 | 0.875 / 1.5 µs (0.6 / 1.3) | 394 kHz |

  SDADEL range: {tf + tHD;DAT(min) - tAF(min) - 3·tI2CCLK} / tPRESC to {tVD;DAT(max) - tr - tAF(max) - 4·tI2CCLK} / tPRESC. SCLDEL ≥ (tr + tSU;DAT) / tPRESC - 1. fSCL is the upper bound, with the shortest sync delay 2·(tAF(min) + 2·tI2CCLK) = 162.5 ns. Slow rise times lengthen the sync delay and lower it: about 91 kHz and 320 kHz with the RM example's sync figures.
- DMA (Nucleo hwdef, generated): all on GPDMA1, none shared. USART1 RX ch 0, SPI5 TX ch 1, USART1 TX ch 2, I2C1 ch 3 (I2Cv4 uses one channel for both directions), SPI5 RX ch 9. SPIv4 and I2Cv4 take `STM32_*_DMA3_CHANNEL` masks from `dma_resolver.py`. ArduPilot's shared-DMA lock uses the stream ids (`STM32_I2C_I2C1_DMA_STREAM`, `STM32_SPI_SPI5_DMA_STREAMS`). I2Cv4 has one DMA switch: `stm32n6_mcuconf.h` turns I2C DMA off if a used bus got no channel.
- RIF: the CPU reaches SPI and I2C through the secure aliases (`CPU_IN_SECURE_STATE`), and the channels run in `STM32_DMA3_SECURE_MODE` (SSEC/DSEC on every transfer). RIFSC is left at reset (secure and non-secure access granted, RM0486 6), so a secure master is allowed. Proven only on the board.
- ChibiOS N6 platform: registry (SPI4/5 "not full feature", frames up to 16 bits, RM0486 Table 657), IRQs 100-107 and 153-158 through the shared `LLD/I2C` and `LLD/SPI` handlers (SPIv4's own ISR suppressed, as for TIM and USART), RCC macros, the CCIPR4/CCIPR9 writes, `HAL_LLD_SELECT_SPI_V2`. DMA request numbers were already right (RM0486 Table 98).
- Found, not fixed: SPIv4 enables the SPI6 vector with `STM32_IRQ_SPI5_PRIORITY` (`hal_spi_v2_lld.c:444`); N6 suppresses that path. ES0620 I2C ES_8 (spurious BERR in controller mode, clear the flag and continue) is not handled by I2Cv4: `i2c_lld_serve_errors()` stops the DMA and fails the transfer with `I2C_BUS_ERROR`, and `I2CDevice` retries (2 by default). A fix would ignore BERR in controller mode on N6; left until the board shows it.

## Order of work (smallest first)

1. IWDG, RNG, RTC backup registers. 2. EXTIv1/SDMMCv2 guards. 3. GPIOv2 ports N-Q, EXTI fix, MCU file. 4. I2Cv4. 5. USARTv3 without DMA. 6. TIMv1 layout, DBSS, TIM18. 7. FDCAN. 8. ADCv7. 9. SPIv4. 10. DMA3v1 for 2 x 16 channels. 11. ArduPilot DMA layer. 12. USB HS PHY. 13. Ethernet.

## Unresolved

GPDMA vs HPDMA memory reach; why G4 works without DBSS; TIM18 basic vs DMA requests; GPDMA CID registers; LPTIM, I3C, RTCv3 source not compared.
