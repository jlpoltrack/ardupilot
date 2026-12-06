# Cortex-M55 kernel port

Paths: `CH` = `modules/ChibiOS`, `TZ` = `CH/os/common/ports/ARMv8-M-ML-TZ`, `ALT` = `CH/os/common/ports/ARMv8-M-ML-ALT`, `HC` = `libraries/AP_HAL_ChibiOS/hwdef/common`. PM = PM0273 Rev 3.

## Which port: ARMv8-M-ML-ALT (decided 2026-12-04)

- ChibiOS here is RT 7.0.6 / HAL 9.1.0. Licence switch `CH_CUSTOMER_LIC_PORT_CM55` is TRUE.
- Run `PORT_KERNEL_MODE_NORMAL`-style (secure, never switches to non-secure), build without `-mcmse`; IRQs stay secure.
- **ALT is backported** into the fork (ChibiOS `stm32n6`): verbatim from upstream ChibiOS `fd2e59c3` (2026-05-31) in commit `6eb9904a8`, then `4ad832085` adds an in-tree `port.mk`, `PORT_WORKING_AREA` (RT 7.0.6 needs it) and FPDSCR/FPSCR = 0x00040000 for model 55. `mpu_v8m.h` sits flat in `CH/os/common/ports/ARM-common/`.
- Why not TZ: confirmed on QEMU, TZ halts "SV#4" at the first context switch with `CH_DBG_SYSTEM_STATE_CHECK` (`__dbg_check_lock` called with the kernel already locked) and fails to link with `CH_DBG_STATISTICS` (`chcoreasm.S:261` typo). By inspection it also lacks the preemption recheck in PendSV, has an empty `port_extctx` (ArduPilot's fault handlers won't compile), and upstream no longer maintains it. ALT's `port_extctx` matches ARMv7-M's.
- ALT exists only on upstream trunk (RT 8 in development) and was still being fixed in 2026; it uses nothing newer than RT 7.0.6.

## Tested on QEMU (mps3-an547, Cortex-M55)

Demo `CH/demos/various/RT-ARMCM55-QEMU-AN547` (commit `383417e1f`, README there): RT and OSLIB suites plus an FPU context check, exit status via semihosting.

- ALT passes with defaults (FPU fast switching 3), with ArduPilot's debug options (system state check, statistics, checks, asserts, stack check, fill threads), and with `PORT_USE_FPU_FAST_SWITCHING=1`. About 500k context switches/s under QEMU (TZ: 337k); timing is not meaningful in QEMU.
- QEMU reads FPDSCR.LTPSIZE as 4 even after a write of 0, so the LTPSIZE fix is unproven until the board.
- PMSAv8 MPU tested (ChibiOS `35698c373`), including with `PORT_MPU_INITIALIZE=FALSE` and the MPU programmed by the application as ArduPilot will: 16 regions, regions 8-15 usable, a non-cacheable region (MAIR attribute 2) stays read/write while the suites run, a write to a read-only region gives MemManage (MMFSR 0x82) not HardFault, `mpuDisable` really disables.
- Not tested in QEMU: caches (so the non-cacheable attribute's effect), execute-never on fetch, unprivileged access, real interrupt load.
- `mpu_v8m.h` naming trap: `MPU_RBAR_AP_RW_RO` is AP 0b00, i.e. privileged RW with NO unprivileged access. Use `MPU_RBAR_AP_RO_NA` for a privileged read-only region (the null guard).

## FPSCR/FPDSCR (fixed)

FPDSCR resets to 0x00040000 (LTPSIZE = 4, no tail predication; PM 6.12.2, 6.12.6); `crt0_v8m-ml.S` wrote 0. New crt0 option `CRT0_FPDSCR_INIT` (default 0, commit `accbc3c93`): the N6 startup makefile must pass `-DCRT0_FPDSCR_INIT=0x00040000` to the assembler. ALT sets the same value itself for model 55.

## ALT follow-ups (from the port review, 2026-12-04)

- Start with `PORT_USE_FPU_FAST_SWITCHING 1` and `PORT_MPU_INITIALIZE FALSE`; keep `PORT_SWITCHED_REGIONS_NUMBER 0` (by inspection, mode 3 with switched regions stores and loads the MPU block at different offsets).
- Kernel IRQ priorities 1..14 in the N6 mcuconf: ALT reserves 15 for PendSV. ALT pends PendSV at every ISR exit (one extra exception per interrupt; cost unmeasured).
- Stack overflow (owner, 2026-12-04: keep ArduPilot's non-fatal report): done. New ALT option `PORT_ENABLE_THREAD_PSPLIM`; ArduPilot sets it FALSE, so thread PSPLIM is 0 and, with `CH_DBG_ENABLE_STACK_CHECK`, a software check calls `CH_CFG_STACK_OVERFLOW_HOOK` at voluntary switches (`port_switch`) and at preemption (`__port_schedule_next`, which ARMv7-M's check also covers since it preempts through `port_switch`). Passes an intentional overflow test on QEMU. As on ARMv7-M, an overflow that unwinds before the next switch is not seen, and the hook runs with the kernel locked (on preemption: inside PendSV).
- `mpu_v8m.h` defects fixed (`c7b30742d`): `MPU_REGION_8..15` were all 7; `mpuEnable` now sets MEMFAULTENA, `mpuDisable` clears `MPU->CTRL`. `PORT_IRQ_ATTRIBUTES` added in the same commit.
- VPR (fixed 2026-12-05, ChibiOS `2555d6f2d`): with MVE implemented the word after FPSCR in the extended frame is VPR (PM0273 Figure 18), and exception return loads it whatever the code was compiled for. `PORT_SETUP_CONTEXT` left it unset, so with `CH_DBG_FILL_THREADS` a thread started with VPR 0x55555555 (MASK01/MASK23 nonzero: inside a VPT block); now zeroed with FPSCR. `struct port_extctx` still calls it `reserved` (upstream name). Running threads keep VPR: preemption uses the hardware frame, and GCC treats VPR as call-clobbered, so voluntary switches need not save it (README Phase 6).
- MVE context-switch test (2026-12-05, QEMU 11.1.4; ChibiOS demo `RT-ARMCM55-QEMU-AN547`, `make MVE=yes`, results in its README): a thread holding Q0-Q7 and P0 in a VPT-block loop is preempted every tick by two threads with their own Q registers and P0 that sleep a tick (voluntary switch) and check Q4-Q7; a new thread on a 0x55-filled stack must have VPR 0 in its first frame. Passes in the ALT default (FPU mode 3) and ArduPilot configuration (mode 1, debug options, no PSPLIM), with 98 and 175 of 3000 ticks landing inside the VPT block (QEMU `-accel tcg,one-insn-per-tb=on -icount shift=6`; without one-insn-per-tb none did); with the VPR fix removed the frame word is 0x55555555 and the test fails. QEMU gaps: no beat-wise execution, so an exception between the beats of one instruction (ECI) is untested; and QEMU resets VPR at a new thread's first FP or MVE instruction, so the stale VPT block itself cannot be seen running there (gdb shows VPR 0x55555555 at the thread's first instruction without the fix). Board check in hardware-checks.md (Phase 6).
- `USB_Debug.cpp:909-965` reads `ctx.sp`/`port_intctx`: rewrite for ALT's `ctx.regs`, or disable for N6.
- Open: CONTROL.SFPA handling in secure state (ALT writes CONTROL with SFPA clear) was not analysed; `svc` with PRIMASK set escalates to HardFault on v8-M (unverified).

## MPU: PMSAv7 to PMSAv8 (PM 6.6.2)

- RBAR (base, SH, AP, XN) + RLAR (limit, AttrIndx, EN), attributes in MAIR0/1; 32-byte granularity; overlapping regions fault; no "no access" AP; 16 regions per security state.
- Sites to change: `CH/os/common/ports/ARMv7-M/mpu.h`, `CH/os/hal/ports/common/ARMCMx/mpu_v7m.h`, `HC/board.c:251-271` (no-cache DMA regions), `HC/stm32h7*_mcuconf.h` region numbers, `HAL_ChibiOS_Class.cpp:213-230` (null guard at 0x0: becomes read-only execute-never, traps writes only), `MemProtect.cpp` (redesign or disable).
- CMSIS `mpu_armv8.h` is in the tree.

## Caches (PM 6.5)

- In-tree CMSIS is Core 5.1: no `core_cm55.h`, no `cachel1_armv7.h`, `core_cm33.h` has no cache functions. Done: CMSIS 5.9.0 Core headers added separately in `CH/os/common/ext/ARM/CMSIS-5.9` (commit `5ba163576`); other boards keep 5.1.
- Done (ChibiOS `077443e86`): `crt1.c` enables I- and D-cache in `__cpu_init()` for models 7 and 55 (CMSIS functions invalidate first; contents are unknown at power-up, PM 6.5.12), and `__init_ram_areas()` cleans the D-cache and invalidates the I-cache after copying code for both. RT and OSLIB suites still pass on QEMU (which does not model caches).
- ArduPilot cache call sites (`stm32_util.c`, `bouncebuffer.c`, `flash.c`, `malloc.c`, bootloader) are portable once the functions exist. They assume 32-byte lines: read CCSIDR on hardware to confirm. `bouncebuffer.c` and `malloc.c` (32-byte DMA alignment) now take their H7 paths for N6 too.
- ES_17: `--debug` builds of N6 boards define `HAL_DISABLE_DCACHE` (waf `chibios.py`); `board.c` turns the D-cache off after clock setup, as on H7.
- MPU (ArduPilot `board.c`, `stm32n6_mpu_init()`): clears all regions, loads the ALT port's MAIR values, region 5 = AHBSRAM non-cacheable (attribute 2) and execute-never, enabled with PRIVDEFENA so the default map covers the rest (peripherals Device-nGnRE, XN; PM 4.2.5 Table 23). The null guard and `MemProtect.cpp` are still to port.

## Startup and linker

- New crt0 option `CRT0_TCM_ENABLE` (default off, ChibiOS `f3e996e32`): sets ITCMCR.EN and DTCMCR.EN first thing in `_crt0_entry`, for stacks in TCM when the SoC's INITTCMEN reset value is unknown (PM 6.8.5). `startup_stm32n6xx.mk` turns it on; the QEMU AN547 demo leaves it off.
- `crt0_v8m-ml.S` lacks the `CRT0_INIT_RAMFUNCS` block of `crt0_v7m.S`; not needed: ArduPilot copies ITCM code through crt1's `__init_ram_areas()` (`CRT0_AREAS_NUMBER 2`), which `crt0_v8m-ml.S` calls, as H7 does.
- New `cmparams.h`: `CORTEX_MODEL 55`, 4 priority bits, `CORTEX_NUM_VECTORS 200` (196 IRQs rounded to 8).
- `HC/common_extf*.ld` name `*crt0_v7m.o`; `HC/common.ld` aligns stacks to 8, the port wants 32.
- `system.cpp:353-373` DFU jump addresses are H7/F4 ROM addresses.

## Flags and toolchain

- Hard-coded today: ARMv7-M `port.mk` (`HC/chibios_board.mk:116`), `-mfpu=fpv4-sp-d16` default (`HC/chibios_common.mk:32-34`), DSP libs for M4/M7 (scalar and Helium M55 libraries added 2026-12-05, README Phase 6), `ARM_MATH_CM4/CM7` only (`chibios_hwdef.py:1313-1319`).
- Needed: `-mcpu=cortex-m55 -mfloat-abi=hard` (no `-mfpu`), `HAL_HAVE_HARDWARE_DOUBLE`. The build stays `+nomve`; only `AP_HAL_ChibiOS/DSP_Helium.cpp` gets MVE (README Phase 6).
- Both compilers work (checked 2026-12-04): local GCC 15.3.1 and ArduPilot's pinned GCC 10.2.1 (10-2020-q4-major, `install-prereqs-mac.sh`) accept `-mcpu=cortex-m55+nomve -mfloat-abi=hard`, both use multilib `thumb/v8-m.main+dp/hard` (generic v8-M), and the GCC 10 build of the QEMU kernel test passes.
- Size, ArduCopter, GCC 15.3 vs 10.2: CubeOrange flash 1636708 vs 1652544 B (-15836, -0.96%), MatekF405 858764 vs 866948 B (-8184, -0.94%); RAM within 24 B. GCC 15 adds 6 `-Woverloaded-virtual` warnings (`AP_HAL/RCOutput.h:183`) and 2 linker warnings (libm `.note.GNU-stack`, RWX LOAD segment); GCC 10 gives none.
- Fault/crash glue: `system.cpp:99-301` should compile against ALT's `port_extctx` (unverified); `USB_Debug.cpp:909-961` will not (USB debug stays off on N6). CrashCatcher is ported ([below](#crashcatcher-on-armv8-m)).

## CrashCatcher on ARMv8-M

Done 2026-12-05 (builds and QEMU). The dump goes to the NOR (boot.md, Crash dumps in the NOR). Basis: PM0273 (Cortex-M55 programming manual): EXC_RETURN in Table 29, the stack frames in Figures 17 and 18.

- One source for both architectures: `hwdef/common/CrashCatcher_armv7m_asm.S` and `CrashCatcher.cpp` take an ARMv8-M branch on `__ARM_ARCH_8M_MAIN__` or `__ARM_ARCH_8_1M_MAIN__` (`CRASH_CATCHER_ARMV8M`). Every addition sits under that condition, so the H7 code is unchanged (H7 builds compared by symbols).
- Stack limits:
  - crt0 sets MSPLIM to the main stack's base. The handler reads MSPLIM and clears it before moving SP to `g_crashCatcherStack`, which lies outside the main stack and would otherwise raise STKOF.
  - The handler saves MSPLIM and PSPLIM and restores MSPLIM on its way out, in case CrashCatcher returns (breakpoints).
- EXC_RETURN:
  - S (bit 6): the app runs Secure only; a Non-secure stack is not handled.
  - DCRS (bit 5) = 0: the frame carries the integrity signature, a reserved word and R4-R11 (10 words) below the state context. R4-R11 are then taken from the frame, not from the live registers.
  - FType (bit 4) = 0: extended frame. Its word after FPSCR holds VPR, the "reserved" word on ARMv7-M.
  - With FPCCR.TS = 1 on the Secure stack, S16-S31 follow (16 more words). They are taken from there, and the frame size counts them.
- FP and MVE:
  - ArduPilot's N6 build switches FP context lazily (`PORT_USE_FPU_FAST_SWITCHING=1`), so threads that have used FP fault with an extended frame (EXC_RETURN 0xFFFFFFED). VPR is then read from the frame and flagged valid.
  - With no active FP context (CONTROL.FPCA = 0, basic frame), the handler's first FP instruction opens a new one. FPSCR then reads FPDSCR and VPR reads 0, so VPR is flagged not valid. The old values are lost; the architecture keeps no copy.
- Extra dump content: `g_crashCatcherArmv8m` holds EXC_RETURN, MSPLIM, PSPLIM, the handler's CONTROL (`handlerControl`), VPR and flags. CONTROL is read inside the handler, so it is not the faulting code's: that code's SPSEL is EXC_RETURN bit 2, and its FPCA is the inverse of EXC_RETURN bit 4 (FType). It is dumped as a memory region along with SFSR/SFAR (0xE000EDE4) and FPCCR/FPCAR (0xE000EF34). CrashDebug's ARMv7-M format is otherwise unchanged, so the tools still read R0-R15, xPSR and S0-S31.
- Test: `Tools/qemu_crashcatcher_m55` runs four faults on QEMU and checks every register; all pass.

## Ranked changes

1. N6 prerequisites: CMSIS core and device headers, `cmparams.h`, startup makefile, HAL port, MCU script (high effort).
2. Port selection in `chibios_board.mk` (ALT backported and QEMU-tested; follow-ups above).
3. Caches for model 55 (low effort, high impact if missed). FPSCR/FPDSCR fix done; the N6 makefile must set `CRT0_FPDSCR_INIT`.
4. PMSAv8 helper and MPU users (medium).
5. Fault and crash glue (medium; CrashCatcher done 2026-12-05).
6. Linker generation for no internal flash, crt0 names, stack alignment (medium).
7. Build flags, DSP lib (low).
8. Watchdog and reset reason, DFU entry (low-medium).
9. MVE (low-medium); the pinned GCC 10 already handles M55. Gyro FFT on Helium done (README Phase 6); filters only if the board needs them.
10. D-cache policy in debug builds (low).
