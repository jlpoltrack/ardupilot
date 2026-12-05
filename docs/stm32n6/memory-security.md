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
- TCM plan (reset split decided by owner 2026-12-05 as the Phase 3 start): reset split first. ITCM: interrupt handlers (`PORT_IRQ_ATTRIBUTES` = `__FASTRAMFUNC__`) and hot code picked from CPU measurements, copied at startup (needs the `CRT0_INIT_RAMFUNCS` block in `crt0_v8m-ml.S`). DTCM: stacks and ArduPilot's fast heap (flag 2), not DMA buffers until GPDMA reach to TCM is known. Grow to ITCM 128/DTCM 256 if measurements justify it; FLEXRAM's 400 KB is otherwise plain RAM.
- AXISRAM3-6: clear RAMCFG_AXISRAMxCR.SRAMSD, read back, then set the RCC_MEMENR bit. Clocked by sysd (IC11).
- AXISRAM7 (CACHEAXI RAM): no SRAMSD; its clock (RCC_MEMENR.CACHEAXIRAMEN, bit 10) is off at reset, so it is usable only once that is set (RM 14 "Memory handling"; RAMCFG 10.4's "operates as internal RAM" means SRAM mode, not cache). Keep CACHEAXI_CR1.EN 0: cache mode hides it.
- VENCRAM (0x34400000, 128 KB, contiguous after AXISRAM7): usable by the system when the video encoder is unused, after SYSCFG_VENCRAMCR.VENCRAM_EN = 1 and RCC_MEMENR.VENCRAMEN (bit 11) (RM 45.4.10). Not used yet.
- Any access to AXISRAM3-7 or VENCRAM with its clock off freezes the system until a power cycle.
- App image: AXISRAM3-7 (decided 2026-12-05, boot.md). Free for data: AXISRAM1, FLEXRAM, AXISRAM2 above 0x3410E000, TCMs, AHBSRAM.
- ECC only on TCM and BKPSRAM. AXISRAM1/2 are erased by hardware on reset.
- An access to a peripheral or RAM with its clock off freezes the system (RCC 14.6.9).
- Which DMA masters reach which RAM is not stated as a table in the RM; TCM reachability by GPDMA/USB/SDMMC is not stated.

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

## Caches (RM 12; PM0273)

- CACHEAXI is on the NPU path only; leave it off and its 256 KB is RAM.
- CPU L1 caches: no hardware coherency with DMA. Use non-cacheable MPU regions for DMA buffers, as ArduPilot's H7 port does (ST examples do the same).
- ES_17: D-cache on breaks debugger views.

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
