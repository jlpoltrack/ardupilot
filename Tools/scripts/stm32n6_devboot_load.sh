#!/usr/bin/env bash
# Load an STM32N6 RAM image over SWD in development boot (BOOT1 high, no bootloader) and start it.
# The image lives in AXISRAM3-7, which are off at reset: power and clock them first (RM0486 10.4).
# The TCM split the image is linked for is applied first (RM0486 16.1.3, docs/stm32n6/memory-security.md).
#
# usage: Tools/scripts/stm32n6_devboot_load.sh [image.bin] [load-address] [tcm-size]
#   defaults: build/Nucleo-N657X0-Q/bin/arducopter.bin at 0x34200000
#   tcm-size: SYSCFG_CM55TCMCR size value (0x87 reset split, 0x99 ITCM 256 KB and DTCM 256 KB);
#   default HAL_CM55TCMCR_SIZE from the hwdef.h of the image's build, else none.
#   STM32_PROGRAMMER_CLI overrides the CubeProgrammer CLI path.

set -euo pipefail

IMAGE="${1:-build/Nucleo-N657X0-Q/bin/arducopter.bin}"
ADDR="${2:-0x34200000}"
TCM="${3:-}"
CLI="${STM32_PROGRAMMER_CLI:-/Applications/STMicroelectronics/STM32Cube/STM32CubeProgrammer/STM32CubeProgrammer.app/Contents/Resources/bin/STM32_Programmer_CLI}"

if [ ! -f "$IMAGE" ]; then
    echo "image not found: $IMAGE" >&2
    exit 1
fi

HWDEF_H="$(dirname "$IMAGE")/../hwdef.h"
if [ -z "$TCM" ] && [ -f "$HWDEF_H" ]; then
    TCM="$(sed -n 's/^#define HAL_CM55TCMCR_SIZE \(0x[0-9a-fA-F]*\)U$/\1/p' "$HWDEF_H")"
fi

# SYSCFG_CM55TCMCR (0x56008008) needs the SYSCFG clock (RCC_APB4ENSR2 0x56028A78 bit 0). Its size
# fields are write-once until power-on reset (both in one write, wait-state bits left 0) and the
# core takes them at reset, so write, then system reset; AXISRAM3-7 are off again after it.
tcm_is_set() {
    local out
    out="$("$CLI" -c port=SWD mode=HOTPLUG -halt -w32 0x56028A78 0x00000001 -r32 0x56008008 4)"
    grep -qi "0x56008008 *: *$(printf '%08X' "$TCM")" <<< "$out"
}
if [ -n "$TCM" ] && ! tcm_is_set; then
    "$CLI" -c port=SWD mode=HOTPLUG -halt -w32 0x56028A78 0x00000001 -w32 0x56008008 "$TCM" -rst
    if ! tcm_is_set; then
        echo "SYSCFG_CM55TCMCR is not $TCM: written earlier since power-on? Power-cycle the board." >&2
        exit 1
    fi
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
