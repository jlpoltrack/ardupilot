# CrashCatcher on QEMU (Cortex-M55)

Checks ArduPilot's crash dump capture on the STM32N6's core (ARMv8.1-M) on QEMU's `mps3-an547` machine, before hardware exists.

It builds the production fault handler (`libraries/AP_HAL_ChibiOS/hwdef/common/CrashCatcher_armv7m_asm.S`) and `CrashCatcher.cpp` unchanged, with ChibiOS's ARMv8-M-ML-ALT port configured as ArduPilot's N6 build has it (`PORT_USE_FPU_FAST_SWITCHING=1`). Only the dump backend differs: `main.c` implements the CrashDump callbacks into a RAM buffer instead of the NOR (`CrashDump_nor.cpp`).

Each fault runs in its own thread. `faults.S` loads known values into R0-R12, LR, S0-S31, FPSCR and VPR, sets PSPLIM, then faults. The test parses the dump and checks:

- the signature, flags, R0-R12, SP, LR, PC, the xPSR Thumb bit and PSP;
- S0-S31 and FPSCR;
- the memory region it asked for;
- CFSR, HFSR FORCED and BFAR;
- the ARMv8-M additions: EXC_RETURN, MSPLIM and PSPLIM at the fault, and VPR with its valid flag.

After each dump, `DumpEnd` resumes the thread at an exit function. The test then checks that the handler restored MSPLIM.

The four faults:

| Fault | Frame | Checks |
|---|---|---|
| load from 0xF0000000 | extended (EXC_RETURN 0xFFFFFFED) | BusFault PRECISERR, BFAR |
| `udf` | extended | UsageFault UNDEFINSTR |
| `udf` with S0-S31, FPSCR and VPR loaded | extended | all FP registers; VPR 0xA5C3 from the frame |
| `udf` with CONTROL.FPCA cleared | basic (0xFFFFFFFD) | FPSCR reads FPDSCR and VPR is not valid: the handler's first FP instruction opens a fresh FP context |

## Run

```
make BUILDDIR=/some/scratch/dir run    # QEMU exit status 0 = pass
```

Needs `arm-none-eabi-gcc` with Cortex-M55 support and `qemu-system-arm`. The kernel, startup and device files come from `modules/ChibiOS` and its `demos/various/RT-ARMCM55-QEMU-AN547`.

## Results (2026-12-05, QEMU 11.1.4, GCC 15.3.1)

All four pass. Each dump is 0x150 bytes. MSPLIM 0x30000000 (`__main_stack_base__`), PSPLIM 0x30001980, and MSPLIM is restored after each dump.

What QEMU cannot show:

- the NOR backend's page writes;
- a fault taken while the XSPI driver or the NOR is busy;
- watchdog timing.

Those are board checks (`docs/stm32n6/hardware-checks.md`).
