# bootloader settings shared by all WeActH743 variants

include common.inc

FLASH_RESERVE_START_KB 0
FLASH_BOOTLOADER_LOAD_KB 128

EXT_FLASH_SIZE_MB 8

define HAL_USE_EMPTY_STORAGE 1

SERIAL_ORDER OTG1 USART1

# blue LED, driven high through an NPN transistor
PE3 LED_BOOTLOADER OUTPUT LOW
define HAL_LED_ON 1

# NCS delay of 2 clocks (16.7ns): one clock at 120MHz is only 8.3ns
# IFace  Device Name  Bus      QSPI Mode  Clk Freq  Size (Pow2)  NCS Delay
QSPIDEV  w25q         QUADSPI1 MODE3      120*MHZ   23            2
