# Clocks and power

RM = RM0486 ch13 (PWR), ch14 (RCC). DS = DS14791. A different design from H7: nothing in the H7 `hal_lld.c` clock code carries over.

## Tree (RM 14.6)

- Oscillators: HSI 64 MHz (/1, /2, /4, /8), MSI 4 or 16 MHz, HSE 16-48 MHz (ES_33: not 8-14), LSE, LSI. HSIS clocks BSEC only.
- PLL1-4: reference /DIVM (1-63), x DIVN (16-640 integer), post-dividers PDIV1/PDIV2 (set both to 1). PFD below 50 MHz. Do not change DIVN while enabled.
- IC1-IC20: each picks a PLL and divides by 1-256 (ICxCFGR), enabled in DIVENR.
- CPU = CFGR1.CPUSW (HSI, MSI, HSE, IC1). System buses = CFGR1.SYSSW (selects IC2/IC6/IC11 together). HCLK = sysb / HPRE. PCLKx = HCLK / PPREx, but ES_1: PPREx stuck at /1.
- IC map: IC1 CPU, IC2 AXI/AHB/APB/timers, IC6 NPU, IC11 AXISRAM3-6, IC3/IC4 FMC/XSPI/SDMMC, IC9/IC14 USART/SPI, IC19 FDCAN; per_ck from PERSEL.

## Limits (DS Table 25)

| | VOS low | VOS high (overdrive) |
|---|---|---|
| CPU | 600 MHz | 800 MHz |
| AXI | 400 MHz | 400 MHz |
| HCLK, PCLK | 200 MHz | 200 MHz |

Kernel maxima: USART/I2C 100 MHz, SPI 200 (SPI4/5 133), SDMMC 208, FDCAN 150, ADC 125, timers 400 MHz. No flash or RAM wait-state setting.

## Sequence to full speed (ST HAL and Nucleo templates)

1. (800 MHz only) BSP drives PB12 to select the SMPS overdrive voltage; wait 1 ms.
2. PWR_CR1.SDEN = 0 (external supply), once after POR; wait PWR_VOSCR.ACTVOSRDY.
3. PWR_VOSCR.VOS (0 = 600 MHz, 1 = 800 MHz); wait VOSRDY. Raise voltage before frequency.
4. If CPU or system clocks are on IC1/IC2, switch them to HSI first and wait for CPUSWS/SYSSWS. The firmware cannot assume the state left by the boot ROM or an FSBL.
5. HSE on (RCC_CSR.HSEONS), wait HSERDY then 2 ms more (ES_30).
6. PLL1: off and wait; MODSSDIS=1, clear BYP; write SEL/DIVM/DIVN, PDIV1/PDIV2, DIVNFRAC=0; MODSSRST=1, PDIVEN=1; on and wait PLL1RDY.
7. IC1/IC2/IC6/IC11 source and divider, enable in DIVENSR.
8. HPRE /2, PPREx /1.
9. CPUSW = IC1, wait; SYSSW = IC2, wait.

| Config | PLL1 | IC1 CPU | IC2 | IC6 | IC11 | HCLK |
|---|---|---|---|---|---|---|
| ST 600 MHz (HSI 64, M4 N75) | 1200 | /2 = 600 | /3 = 400 | /4 = 300 | /3 = 400 | 200 |
| ST 800 MHz (HSI 64, M2 N25) | 800 | /1 = 800 | /2 = 400 | /2 = 400 | /2 = 400 | 200 |
| Nucleo HSE 48, 600 MHz | M4 N100 = 1200 | /2 | /3 | /4 | /3 | 200 |
| Nucleo HSE 48, 800 MHz | M6 N100 = 800 | /1 | /2 | /2 | /2 | 200 |

The HSE rows are derived, not from ST code.

## Enable, reset and kernel clocks

- Each register has set and clear aliases: e.g. AHB4ENR 0x25C, AHB4ENSR 0xA5C, AHB4ENCR 0x125C. Same for RSTR and LPENR. Write the alias, then read ENR back as a delay.
- CMSIS names APB1ENR1/2, APB4ENR1/2 (RM: APB1LENR/APB1HENR...).
- GPIOs in AHB4ENR (A bit 0, N bit 13), PWR bit 18. USART1 APB2ENR bit 4. SDMMC1/2, OTG1/2, ETH1, XSPI in AHB5ENR. RAMs in MEMENR. Bus bridges in BUSENR.
- Kernel clocks: CCIPR13/14 USARTs (0 pclk, 1 per_ck, 2 IC9, 3 IC14, 4 LSE, 5 MSI, 6 HSI), CCIPR9 SPI, CCIPR4 I2C, CCIPR8 SDMMC, CCIPR3 FDCAN, CCIPR6 XSPI and USB PHY (default hse_div2), CCIPR1 ADC, CCIPR12 LPTIM.
- Timers: no x2 rule. Kernel clock = sys_bus_ck / TIMPRE (1, 2, 4, 8) for all APB1/APB2 timers; 400 MHz at TIMPRE /1.
- Both sources must be running during a clock-mux switch (ES_29).
- In use (Phase 5): IC19 = PLL1 / 15 = 80 MHz for FDCAN (IC19CFGR written whole, IC19SEL resets to PLL4; enabled with IC1/2/6/11, then CCIPR3 FDCANSEL = 2). USB PHY reference: CCIPR6 OTGPHY1SEL = 0, OTGPHY1CKREFSEL = 1, `RCC_HSECFGR.HSEDIV2SEL` = 1 (hse_div2_osc_ck = HSE / 2 = 24 MHz), set by the USB driver at start and undone at stop. `PWR_SVMCR3.USB33SV` set by the USB driver too.
- In use (Phase 4): IC3 = PLL1 / 24 = 50 MHz for XSPI2 (`STM32_IC3_DIV`; IC3CFGR written whole, IC3SEL 0 = PLL1; RM0486 14.10.29). IC3 runs and CCIPR6 XSPI2SEL = 2 (ic3_ck) is written only when the WSPI driver uses XSPI2, after IC3 is enabled (ES_29); XSPI1SEL and XSPI3SEL are left untouched, so XSPI1SEL stays at its reset value for ES_28. Limit 200 MHz (DS14791 Tables 91-93; RM0486 Table 76 has no XSPI row), checked at build time. 50 MHz is the owner's choice for 1.8 V pads in degraded mode (`VDDIO3VRSEL` 0, no HSLV fuse): DS14791 Table 91 rates SDR at 140 MHz (3.3 V) or 185 MHz (1.8 V) and gives no figure for degraded mode. `PWR_SVMCR3.VDDIO3SV` (port 2, PN) or `VDDIO2SV` (port 1, PO/PP) is set in `hal_lld_init` for the ports in use.

## Sleep and debug

- LPEN bits reset to 0: plain WFI in the idle thread gates peripheral clocks, including the system-tick timer. Set LPENSR bits for the timer, UARTs, DMA and RAMs used, or do not WFI.
- SysTick in Sleep: the PWR and RCC chapters contradict each other.
- DBGMCU_CR (0x44001000 NS): DBG_SLEEP/STOP/STANDBY. Freeze timers when halted via DBGMCU_APBxFZR.
- ES_2: never clear BSECEN (blocks low-power modes).

## Differences from H7 that bite

Two clock switches fed by IC dividers; PLL has no P/Q/R; set/clear aliases; one-bit VOS plus SDEN write-once; LPEN default off; RAMs gated; no TIM x2; secure/privileged gating on RCC registers; a clockless access freezes the system.

## Errata

ES_1 (PPRE stuck), ES_7 (VENC needs APB5 in BUSENR), ES_20 (no backup-domain reset with SMPS), ES_24, ES_26, ES_28 (CCIPR clock switches, among them USART1SEL and OTGPHY1CKREFSEL, must be at reset values before a software reset; done in J5, below), ES_29, ES_30, ES_31 (RTCPRE divides by (v+1)^2), ES_33, ES_35 (PVM not operational on VDDIO2-5, USB33, VDDCORE), LPTIM1_ES_1.

ES_28 restore (Phase 4, J5, builds only): `stm32n6_restore_clock_muxes()` in `stm32_util.c` puts the fields of ES_28's table back to their reset values, writing only fields that differ:

| Register | Fields | Value |
|---|---|---|
| `RCC_CCIPR6` | XSPI1SEL, OTGPHY1CKREFSEL | 0 |
| `RCC_CCIPR7` | PERSEL | 0 |
| `RCC_CCIPR7` | RTCSEL | 0x2 (LSI), with LSI running |
| `RCC_CCIPR8` | SDMMC1SEL, SDMMC2SEL | 0 |
| `RCC_CCIPR13` | USART1SEL, USART2SEL, UART4SEL, UART5SEL | 0 |

The values are ES_28's and RM0486's (14.10.55-60: CCIPR7 resets to 0x00000200, the others to 0); ST's STM32N657 SVD v1.0 has CCIPR7 at 0, which J5 followed and the review fix corrected (RTCSEL 0 selects no clock). The reset sources of the fields cleared to 0 (HCLK, PCLK, HSI, HSE / 2) run at that point (ES_29). RTCSEL: LSI is started if off (`RCC_SR.LSIRDY` within 180 µs, DS14791 Table 58); RTCSEL, normally 0x2 already, is written only if it differs, with the PWR clock on, `PWR_DBPCR.DBP` set for the write (and cleared after if it was clear) and RTCEN off (boot.md, Boot flow, has the reasons). In practice it clears the four UART selections (HSI in `stm32n6_mcuconf.h`) and OTGPHY1CKREFSEL while USB runs, and starts the LSI. Called before the bootloader's TCM reset and in the app's `Scheduler::reboot` (through `stm32_before_software_reset()`). The bootloader also stores `RCC_CCIPR6` as the ROM left it in `stm32n6_boot_ccipr6` (debugger, ES_29) and puts XSPI1SEL back at entry with the XSPI handover (boot.md, Boot flow).

## Unresolved

PLL VCO range (RM says 800-3200 MHz, ST code uses lower); SysTick in Sleep.
