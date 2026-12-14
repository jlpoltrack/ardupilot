# WeAct Studio MiniSTM32H7xx core board (STM32H743VIT6, 8MB W25Q64 on QUADSPI)
# shared by the bootloaders and apps of the internal, mixed and external flash variants

APJ_BOARD_ID AP_HW_DEVEBOXH7

OSCILLATOR_HZ 25000000

# needs chip revision V. The QSPI app runs on the bootloader's clocks: update both together
MCU_CLOCKRATE_MHZ 480
# QSPI peripheral clock 600MHz / 5 = 120MHz, used undivided for the flash. The default 200MHz is halved to 100MHz
define STM32_PLL2_DIVR_VALUE 5

PA11 OTG_FS_DM OTG1
PA12 OTG_FS_DP OTG1

PA10 USART1_RX USART1
PA9  USART1_TX USART1

PA13 JTMS-SWDIO SWD
PA14 JTCK-SWCLK SWD

# QSPI flash, kept configured in the app so execute-in-place keeps working
PD11 QUADSPI_BK1_IO0 QUADSPI1 SPEED_HIGH
PD12 QUADSPI_BK1_IO1 QUADSPI1 SPEED_HIGH
PE2  QUADSPI_BK1_IO2 QUADSPI1 SPEED_HIGH
PD13 QUADSPI_BK1_IO3 QUADSPI1 SPEED_HIGH
PB6  QUADSPI_BK1_NCS QUADSPI1 SPEED_HIGH
PB2  QUADSPI_CLK QUADSPI1 SPEED_HIGH

define HAL_STORAGE_SIZE 16384
