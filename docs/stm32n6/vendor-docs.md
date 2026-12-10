# Vendor documents

Kept in `vendor/` at the repo root, excluded locally via `.git/info/exclude` (copyrighted; never commit). ST blocks scripted downloads: get them by hand from st.com.

| Folder | Document | Form |
|---|---|---|
| `vendor/rm0486-stm32n6/` | RM0486 reference manual, STM32N647/657xx | ST Markdown export, one file per chapter, `index.md` |
| `vendor/ds14791-stm32n657/` | DS14791 datasheet, STM32N657x0 (pinout and AF tables in section 4) | ST Markdown export |
| `vendor/es0620-stm32n6-errata/` | ES0620 errata, one file per item | ST Markdown export |
| `vendor/um3234-boot-rom/` | UM3234 How to proceed with boot ROM on STM32N6 | PDF + `um3234.txt` (pdftotext) |
| `vendor/pm0273-cortex-m55/` | PM0273 STM32 Cortex-M55 programming manual | PDF + `pm0273.txt` |
| `vendor/um3417-nucleo-n657x0-q/` | UM3417 Nucleo-N657X0-Q user manual, MB1940 schematic | PDF + `.txt` |
| `vendor/mx25um51245g-nor/` | Macronix MX25UM51245G 1.8 V 512 Mb octal NOR datasheet v1.6 (Nucleo flash) | PDF + `mx25um51245g.txt` |
| `vendor/w25q128jv-nor/` | Winbond W25Q128JV 3 V 128 Mb quad SPI NOR datasheet Rev F (candidate flight-controller flash; IQ/JQ vs IM/JM variants in 7.1.4 and 11) | PDF + `w25q128jv.txt` |
| `vendor/tcpp03-m20/` | ST DS13618 Rev 5, TCPP03-M20 USB-C port protection (Nucleo CN8): EN low = dead-battery sink, VBUS passed, no PD needed (6.2, Tables 11-12) | PDF + `tcpp03-m20.txt` |
| `vendor/an4230-rng/` | AN4230 Rev 15 (October 2026), STM32 RNG validation; Table 3 gives ST's recommended RNG_CR/HTCR/NSCR values per product at a 48 MHz RNG clock (N6 row not certified) | PDF + `an4230.txt` |

ST's Markdown exports say the PDF is authoritative. Cited but not fetched: AN5967 (hardware design, for a custom board), AN4879 (USB hardware), AN5275 (boot ROM protocol), AN2867 (oscillators).

From GitHub (may be fetched directly): `STMicroelectronics/STM32CubeN6` (HAL, Nucleo templates `Projects/NUCLEO-N657X0-Q/Templates/Template_FSBL_LRUN`, `Template_FSBL_XIP`), `STMicroelectronics/cmsis-device-n6` (`stm32n657xx.h`), `STMicroelectronics/OpenOCD` (`tcl/target/stm32n6x.cfg`), `STM32CubeN6` `Projects/STM32N6570-DK/Examples/SD/SD_ReadWrite_DMA` (SDMMC2 pins, HCLK kernel clock and RIF setup used for the SDMMC port).
