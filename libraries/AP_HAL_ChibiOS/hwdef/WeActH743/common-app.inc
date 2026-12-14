# app settings shared by all WeActH743 variants: Copter on simulated sensors

include common.inc

AUTOBUILD_TARGETS None

# reserve 256 bytes for comms between app and bootloader
RAM_RESERVE_START 256

SERIAL_ORDER OTG1 USART1

# one ADC input so the H750 description (no MCU monitoring) has an ADC assigned
PA0 BATT_VOLTAGE_SENS ADC1 SCALE(1)

# microSD slot, for logging, settings and missions
PC8  SDMMC1_D0 SDMMC1
PC9  SDMMC1_D1 SDMMC1
PC10 SDMMC1_D2 SDMMC1
PC11 SDMMC1_D3 SDMMC1
PC12 SDMMC1_CK SDMMC1
PD2  SDMMC1_CMD SDMMC1
define HAL_OS_FATFS_IO 1

# bootloader embedding / bootloader flashing not available
define AP_BOOTLOADER_FLASHING_ENABLED 0

include ../include/SimOnHW.inc
