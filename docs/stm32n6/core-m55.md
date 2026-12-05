# Cortex-M55 kernel port

Paths: `CH` = `modules/ChibiOS`, `TZ` = `CH/os/common/ports/ARMv8-M-ML-TZ`, `HC` = `libraries/AP_HAL_ChibiOS/hwdef/common`. PM = PM0273 Rev 3.

## Which port

- ChibiOS here is RT 7.0.6 / HAL 9.1.0. Licence switch `CH_CUSTOMER_LIC_PORT_CM55` is TRUE.
- `TZ` is the only in-tree port accepting `CORTEX_MODEL 55` (`TZ/chcore.h:320-360`); the plain `ARMv8-M-ML` port accepts only 33.
- Use `PORT_KERNEL_MODE_NORMAL` (secure, never switches to non-secure), build without `-mcmse`; IRQs then stay secure.
- Upstream has a newer `ARMv8-M-ML-ALT` port (accepts 55, static PMSAv8 setup), not in this tree. Review it before choosing.

## State of TZ

- Context in `thread_t.ctx`; switch via `svc #0`, preemption via PendSV.
- FPU lazy stacking on; S16-S31 saved by the switch; VPR is in the hardware FP frame (PM 4.3.7.1) so no MVE state is lost while FPCCR.TS = 0.
- Stack limits MSPLIM/PSPLIM set in crt0; per-thread PSPLIM when `CH_DBG_ENABLE_STACK_CHECK` (ArduPilot: on). An overflow becomes a fault, not the current non-fatal report.
- Gaps: no MPU guard pages; no `PORT_IRQ_ATTRIBUTES` (ArduPilot patch exists only in ARMv7-M); `chcoreasm.S:261` calls `_stats_stop_measure_crit_thd` (should be two leading underscores, breaks `CH_DBG_STATISTICS`); `__port_thread_start` lacks `__dbg_check_unlock` (probably breaks `CH_DBG_SYSTEM_STATE_CHECK`, on in ArduPilot assert builds).

## Bug to fix first

`CH/os/common/startup/ARMCMx/compilers/GCC/crt0_v8m-ml.S:246-253` writes FPSCR = 0 and FPDSCR = 0. FPDSCR resets to 0x00040000 (LTPSIZE = 4, no tail predication; PM 6.12.2, 6.12.6). Write 0x00040000 to both.

## MPU: PMSAv7 to PMSAv8 (PM 6.6.2)

- RBAR (base, SH, AP, XN) + RLAR (limit, AttrIndx, EN), attributes in MAIR0/1; 32-byte granularity; overlapping regions fault; no "no access" AP; 16 regions per security state.
- Sites to change: `CH/os/common/ports/ARMv7-M/mpu.h`, `CH/os/hal/ports/common/ARMCMx/mpu_v7m.h`, `HC/board.c:251-271` (no-cache DMA regions), `HC/stm32h7*_mcuconf.h` region numbers, `HAL_ChibiOS_Class.cpp:213-230` (null guard at 0x0: becomes read-only execute-never, traps writes only), `MemProtect.cpp` (redesign or disable).
- CMSIS `mpu_armv8.h` is in the tree.

## Caches (PM 6.5)

- In-tree CMSIS is Core 5.1: no `core_cm55.h`, no `cachel1_armv7.h`, `core_cm33.h` has no cache functions. Add an N6-only copy of CMSIS 5.9+ rather than upgrading for all boards.
- `crt1.c:143-146, 263-268` enables caches only for model 7; add 55. Caches are unknown at power-up: invalidate first.
- ArduPilot cache call sites (`stm32_util.c`, `bouncebuffer.c`, `flash.c`, `malloc.c`, bootloader) are portable once the functions exist. They assume 32-byte lines: read CCSIDR on hardware to confirm.
- ES_17: keep `HAL_DISABLE_DCACHE` for debug builds.

## Startup and linker

- `crt0_v8m-ml.S` lacks the `CRT0_INIT_RAMFUNCS` block of `crt0_v7m.S`.
- New `cmparams.h`: `CORTEX_MODEL 55`, 4 priority bits, `CORTEX_NUM_VECTORS 200` (196 IRQs rounded to 8).
- `HC/common_extf*.ld` name `*crt0_v7m.o`; `HC/common.ld` aligns stacks to 8, the port wants 32.
- `system.cpp:353-373` DFU jump addresses are H7/F4 ROM addresses.

## Flags and toolchain

- Hard-coded today: ARMv7-M `port.mk` (`HC/chibios_board.mk:116`), `-mfpu=fpv4-sp-d16` default (`HC/chibios_common.mk:32-34`), CrashCatcher ARMv7-M asm, DSP libs for M4/M7, `ARM_MATH_CM4/CM7` only (`chibios_hwdef.py:1313-1319`).
- Needed: `-mcpu=cortex-m55 -mfloat-abi=hard` (no `-mfpu`), `HAL_HAVE_HARDWARE_DOUBLE`. Use `+nomve` for bring-up.
- Local GCC 15.3.1 accepts it (multilib `v8-m.main+dp/hard`). ArduPilot's pinned GCC 10-2020-q4 is not installed here; M55 support unverified.
- Fault/crash glue reading `port_extctx`/`port_intctx` (`system.cpp:99-301`, `USB_Debug.cpp:909-961`, CrashCatcher) will not compile as is; disable at first.

## Ranked changes

1. N6 prerequisites: CMSIS core and device headers, `cmparams.h`, startup makefile, HAL port, MCU script (high effort).
2. Port selection in `chibios_board.mk`; harden TZ or backport ALT (high risk: context-switch code).
3. FPSCR/FPDSCR fix, caches for model 55 (low effort, high impact if missed).
4. PMSAv8 helper and MPU users (medium).
5. Fault and crash glue (medium; disable first).
6. Linker generation for no internal flash, crt0 names, stack alignment (medium).
7. Build flags, DSP lib, CrashCatcher names (low).
8. Watchdog and reset reason, DFU entry (low-medium).
9. Toolchain decision, MVE (low-medium).
10. D-cache policy in debug builds (low).
