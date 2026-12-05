# Peripherals: reuse of ChibiOS LLDs

`LLD` = `modules/ChibiOS/os/hal/ports/STM32/LLD`, `AP` = `libraries/AP_HAL_ChibiOS`. Register maps compared from RM0486 tables against H5/H7/U3 CMSIS headers and LLD sources; offsets and key fields only, nothing built.

| Peripheral (RM ch) | LLD (family using it) | Verdict | Deltas and ArduPilot impact |
|---|---|---|---|
| GPIO (15) | GPIOv2 (H5, H7) | identical 0x00-0x28 | Extra SECCFGR/PRIVCFGR/DELAYR/ADVCFGR. Ports A-H, N-Q: `hal_pal_lld.h` defines A-K. |
| EXTI (25) | EXTIv1, H5 settings | identical to H5 | Family guard `stm32_exti.h:48`. Bug: `hal_pal_lld.c:168` derives port index 13-16 for N-Q; EXTICR wants 0x08-0x0B. |
| USART/LPUART (65, 66) | USARTv3 (H5, H7) | identical to H5 | `AP/UARTDriver.cpp:423-961` does its own DMA with `dmaStream*`: move to GPDMA. |
| SPI (67) | SPIv4 (H5) | identical to H5 | SPIv4 implements only the SPI v2 API; `AP/SPIDevice.cpp:485-500` uses v1 config. Adapt, or add DMA3 to SPIv3. |
| I2C (63) | I2Cv4 (H5) | identical | `AP/I2CDevice.cpp:210-243` timing table needs N6. I3C not needed. |
| TIM1-18 (53-57) | TIMv1 | minor | New layout (CCR5 0x48, DCR 0x3DC, DMAR 0x3E0), selected only for G4 at `stm32_tim.h:518`. DCR.DBSS must name the burst trigger. No TIM18 instance. TIM9-14 have no DMA: PWM only. |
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
- `LLD/DMA3v1` is the driver to extend (H5; SPIv4, I2Cv4, ADCv6/7 use it). `LLD/GPDMAv1` is an unused older copy.
  - Channel count capped at 8 per unit (`stm32_dma3.h:294-300`); tables and ISRs hard-coded 0-7.
  - Second unit is GPDMA2 in the driver; HPDMA1 on N6.
  - Bug: allocation loop `i <= STM32_DMA3_NUM_CHANNELS` (`stm32_dma3.c:468`) shifts by 32 with 32 channels.
  - TRIGSEL mask 0x3F, N6 needs 7 bits (`stm32_dma3.h:144`).
  - HPDMA extras: CxCIDCFGR, CxSEMCR, AXI/AHB port per transfer.
  - Never writes SECCFGR/PRIVCFGR or SSEC/DSEC: required when running secure.
  - New N6 request list from RM Table 98.
- Behaviour vs H7: no circular bit (linked-list item in a 64 KB non-cached window); stop = suspend, wait SUSPF, reset (FIFO discarded); count in bytes, max 65535; error flags DTEF/ULEF/USEF/TOF.
- ArduPilot code calling `dmaStream*` directly: `UARTDriver.cpp`, `RCOutput.cpp`, `RCOutput_bdshot.cpp`, `SoftSigReader.cpp`, `CrashDump_SD.cpp`. Proposed: a thin compatibility header in `hwdef/common` mapping these calls onto DMA3, then hand-review the UART idle and bdshot paths.
- `shared_dma.h:21` `SHARED_DMA_MAX_STREAM_ID` 16 -> 32; keep fixed channel ids (one-bit masks) and the locks.
- `dma_resolver.py`: N6 fits the DMAMUX path (`DMA_Map = None`), but 16 channels are hard-coded (`:152-207, :235, :458`) and output names are `STM32_DMA_STREAM_ID`/`STM32_DMAMUXn_*`; drop the H7 DMAMUX2/BDMA case; exclude TIM9-14.
- DShot: burst via DCR/DMAR with DBSS = 0001 (update) or 0010-0101 (CC1-4); bdshot reprograms REQSEL instead of `dmaSetRequestSource`. Risk: reset drops FIFO contents on capture timeout.

## Order of work (smallest first)

1. IWDG, RNG, RTC backup registers. 2. EXTIv1/SDMMCv2 guards. 3. GPIOv2 ports N-Q, EXTI fix, MCU file. 4. I2Cv4. 5. USARTv3 without DMA. 6. TIMv1 layout, DBSS, TIM18. 7. FDCAN. 8. ADCv7. 9. SPIv4. 10. DMA3v1 for 2 x 16 channels. 11. ArduPilot DMA layer. 12. USB HS PHY. 13. Ethernet.

## Unresolved

GPDMA vs HPDMA memory reach; why G4 works without DBSS; TIM18 basic vs DMA requests; GPDMA CID registers; LPTIM, I3C, RTCv3 source not compared.
