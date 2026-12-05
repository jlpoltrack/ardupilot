# Nucleo-N657X0-Q (MB1940)

UM = UM3417, SCH = MB1940 schematic.

| Item | Detail |
|---|---|
| MCU | STM32N657X0H3Q, VFBGA264, 4.2 MB SRAM, no internal flash, SMPS |
| HSE | 48 MHz crystal X3 on PH0/PH1 (or 8 MHz MCO from ST-LINK via SB37) |
| LSE | 32.768 kHz on PC14/PC15 |
| Flash | Macronix MX25UM51245G, 64 MB, 1.8 V octal DTR, 200 MHz, on XSPI2 (XSPIM port 2, 0x70000000): CLK PN6, DQS PN0, NCS PN1, IO0-3 PN2-PN5, IO4-7 PN8-PN11, AF9, VDDIO3 1.8 V |
| External RAM | none fitted |
| ST-LINK | STLINK-V3EC on USB-C CN10; SWD PA13/PA14, SWO PB5 |
| VCP | USART1 TX PE5, RX PE6 (AF7) |
| LEDs | red PG10, green PG0, blue PG8, active low |
| Button | B1 PC13, active high |
| USB | USB-C CN8, OTG1 HS with internal PHY; TCPP03 protection (I2C2 PB10/PB11, INT PD2, PWR_EN PA7, OCP PN7). The hwdef leaves PA7 undriven (EN low): dead-battery mode, Rd on CC, the host supplies VBUS, no UCPD or I2C needed (DS13618 6.2, Tables 11-12). ArduPilot runs OTG1 at full speed as SERIAL0 |
| Boot | JP1 = BOOT0, JP2 = BOOT1. Dev boot: JP2 2-3. Flash boot: JP1 1-2, JP2 1-2 |
| Ethernet | LAN8742A RMII: REF_CLK PF7, MDIO PF4, MDC PG11, CRS_DV PF10, RXD0/1 PF14/PF15, TX_EN PF11, TXD0/1 PF12/PF13 |
| SD card, CAN transceiver | none on the board; the hwdef has SDMMC2 on Morpho CN3 for a microSD breakout (below) |
| Power | ST-LINK USB 5 V by default (CN9 1-2); VIN 7-12 V or USB-C CN8. PB12 selects core voltage (0.81/0.89 V, overdrive) |

## Header pins for testing

- UART: USART3 D1 TX PD8, D0 RX PD9.
- SPI5: SCK PE15 (D13), MISO PG1 (D12), MOSI PG2 (D11), CS PA3 (D10).
- I2C1: SDA PC1, SCL PH9; needs SB2/SB4 on, SB3/SB5 off.
- FDCAN1 (hwdef CAN1): RX PD0 = Arduino D2 (CN13 pin 3), TX PH2 = Morpho CN3 pin 38 next to PC8 (UM3417 Table 20; CN3 is fitted), AF6 as ST's FDCAN example. No transceiver on the board: wire a 3.3 V CAN transceiver to these pins, or test with the FDCAN internal loopback. PA11/PA12 are not used (PA11 is UCPD1_VSENSE).
- PWM: PE9 TIM1_CH1 (D3), PD7 TIM1_CH2 (D9), PG2 TIM14_CH1 (D11, no DMA), PA3 TIM16_CH1 (D10).
- ADC (UM3417 Table 17): A0 PA8 (ADC12_INP5), A1 PA9 (INP10), A2 PA10 (INP11), A3 PA12 (INP13), A4 PF3 (ADC1_INP16), A5 PG15 (INP7). VREF+ is VDDA1V8 (R146 0 Ω), so the ADC reads 0-1.8 V. Each header pin goes through a 470 kΩ (R156) / 560 kΩ (R155) divider and a TSZ122 follower (MB1940 schematic text, gain 0.544), so the header takes about 0-3.3 V. The hwdef uses A0 as battery voltage and A1 as battery current, `SCALE(1.84)` and unit battery scales: both read the header volts.
- microSD (hwdef SDMMC2, 4-bit, AF11): CK PC2 = CN3 pin 3, CMD PC3 = pin 25, D0 PC4 = pin 13, D1 PC5 = pin 15, D2 PC0 = pin 17, D3 PE4 = pin 21; 3V3 on CN3 pin 16, GND on pins 19, 20, 22 (UM3417 Table 20). The board has no card socket: wire a 3.3 V microSD breakout (card supply and pull-ups on CMD and D0-D3; no level shifter needed, VDDIO5 is 3.3 V) to CN3 with short wires. These are the pins of ST's STM32N6570-DK SD example. SDMMC1 is not usable here: two of its data pins are on CN2 and its CMD is PH2 (FDCAN1 TX).
- Morpho CN3/CN15 are fitted; CN2/CN16 are not soldered by default (UM3417 8.6).

## Programming

- STM32CubeProgrammer 2.21.0 is installed (path in `~/.claude/docs/debug-probes.md`), with `STM32_SigningTool_CLI` and the external loader `ExternalLoader/MX25UM51245G_STM32N6570-NUCLEO.stldr` (selected with `-el`). Exact CLI line untested.
- OpenOCD: Homebrew 0.12.0 and upstream have no N6 target; ST's fork has `tcl/target/stm32n6x.cfg` (would need building).
- pyOCD: no built-in N6 target.
- Dev boot needs only SWD load into RAM (CubeProgrammer or GDB via ST's GDB server). ArduPilot: `Tools/scripts/stm32n6_devboot_load.sh` (powers AXISRAM3-7, loads at 0x34200000, starts).

## Conflicts in the sources

- UM:1033 puts LD3 on PB15/D13; Table 18 has D13 = PE15 and the BSP LED3 = PG0.
- BSP COM2 (USART3 PD5/PF6) disagrees with UM Table 19 (PD8/PD9); trust the UM.
- BSP XSPI init enables XSPI1_IRQn for XSPI2.
- UM Fig. 9 shows a PSRAM block that nothing else mentions.
