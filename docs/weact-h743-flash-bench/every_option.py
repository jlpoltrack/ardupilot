#!/usr/bin/env python3
'''Print an extra hwdef that turns on every custom-build option, for the image over 2 MB; see README.md

AP_FLAKE8_CLEAN
'''
import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../Tools/scripts"))
from build_options import BUILD_OPTIONS  # noqa: E402

SKIP = {"AP_BOOTLOADER_FLASHING_ENABLED", "AP_CRASHDUMP_FATFS_ENABLED", "AP_DDS_ENABLED",
        "AP_USB_DEBUG_ENABLED", "AP_USB_DEBUG_STARTUP_WAIT_ENABLED"}

for define in dict.fromkeys(f.define for f in BUILD_OPTIONS if f.category != "AP_Periph" and f.define not in SKIP):
    print(f"undef {define}\ndefine {define} 1")

print('''# CAN and motor outputs on unused header pins, so DroneCAN and RCOutput are really built in
PD0 CAN1_RX CAN1
PD1 CAN1_TX CAN1
PB4 TIM3_CH1 TIM3 PWM(1) GPIO(50)
PB5 TIM3_CH2 TIM3 PWM(2) GPIO(51)
PB0 TIM3_CH3 TIM3 PWM(3) GPIO(52)
PB1 TIM3_CH4 TIM3 PWM(4) GPIO(53)
# fonts and the stock Lua scripts, embedded but not started, to take the image past 2 MB
ROMFS_WILDCARD libraries/AP_OSD/fonts/font*.bin
ROMFS_WILDCARD libraries/AP_Scripting/applets/*.lua
ROMFS_WILDCARD libraries/AP_Scripting/drivers/*.lua
ROMFS_WILDCARD libraries/AP_Scripting/examples/*.lua''')
