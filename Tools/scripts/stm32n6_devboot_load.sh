#!/usr/bin/env bash
# Load an STM32N6 RAM image over SWD in development boot (BOOT1 high, no bootloader) and start it.
# The image lives in AXISRAM3-7, which are off at reset: power and clock them first (RM0486 10.4).
#
# usage: Tools/scripts/stm32n6_devboot_load.sh [image.bin] [load-address]
#   defaults: build/Nucleo-N657X0-Q/bin/arducopter.bin at 0x34200000
#   STM32_PROGRAMMER_CLI overrides the CubeProgrammer CLI path.

set -euo pipefail

IMAGE="${1:-build/Nucleo-N657X0-Q/bin/arducopter.bin}"
ADDR="${2:-0x34200000}"
CLI="${STM32_PROGRAMMER_CLI:-/Applications/STMicroelectronics/STM32Cube/STM32CubeProgrammer/STM32CubeProgrammer.app/Contents/Resources/bin/STM32_Programmer_CLI}"

if [ ! -f "$IMAGE" ]; then
    echo "image not found: $IMAGE" >&2
    exit 1
fi

# RAMCFG_AXISRAMxCR (x = 3..6): write 0 to leave shutdown (SRAMSD, bit 20), then read back.
# RCC_MEMENSR (set alias of RCC_MEMENR): AXISRAM3-6 bits 0-3, CACHEAXIRAM (AXISRAM7) bit 10.
# Never touch AXISRAM3-7 before their MEMENR bits are set: the access freezes the system.
"$CLI" -c port=SWD mode=HOTPLUG -halt -nv \
    -w32 0x52023100 0x00000000 -r32 0x52023100 4 \
    -w32 0x52023180 0x00000000 -r32 0x52023180 4 \
    -w32 0x52023200 0x00000000 -r32 0x52023200 4 \
    -w32 0x52023280 0x00000000 -r32 0x52023280 4 \
    -w32 0x56028A4C 0x0000040F -r32 0x5602824C 4 \
    -d "$IMAGE" "$ADDR" -v \
    -g "$ADDR"
