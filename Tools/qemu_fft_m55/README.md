# Gyro FFT on QEMU (Cortex-M55)

Checks the STM32N6's Helium (MVE) gyro FFT on QEMU's `mps3-an547` machine (Cortex-M55) before hardware exists, and counts instructions per FFT step.

It runs the steps of `libraries/AP_HAL_ChibiOS/DSP.cpp` (Hanning window, complex FFT, bit reversal, real FFT stage, squared magnitudes) with three libraries:

- Helium: the production `AP_HAL_ChibiOS/DSP_Helium.cpp`, built with MVE, on CMSIS-DSP v1.18.0 (`libraries/AP_GyroFFT/CMSIS-DSP`), called from code built without MVE as `DSP.cpp` is;
- scalar: CMSIS_5 5.6.0 `libarm_cortexM55lfdp_nomve_math.a`, the N6 fallback (`define HAL_DSP_HELIUM 0`);
- M7: Arm's CMSIS_5 5.6.0 `libarm_cortexM7lfdp_math.a`, the library the STM32H7 runs, for instruction counts against the H7.

The two 5.6.0 libraries get prefixed symbol names (`objcopy --redefine-syms`) so the three link together. For each window size (32 to 1024) and eight signals (sines on, near and between bins, two tones with DC, noise, a tone in noise, a low tone, a tone near Nyquist) it checks, against the tolerances printed at the start:

- the Helium step sequence gives exactly the output of CMSIS-DSP's one-shot `arm_rfft_fast_f32` (bit for bit);
- Helium against scalar: complex output, squared magnitudes, peak bin and Candan's interpolated peak (`DSP::calculate_candans_estimator`);
- each library against a double precision DFT.

A sine exactly between two bins gives two equal peaks; such ties are counted and left out of the peak comparison.

## Run

```
make BUILDDIR=/some/scratch/dir run    # QEMU exit status 0 = pass
```

Needs `arm-none-eabi-gcc` with Cortex-M55 support and `qemu-system-arm`. The kernel, startup and device files come from `modules/ChibiOS` and its `demos/various/RT-ARMCM55-QEMU-AN547`.

## Instruction counts

QEMU runs with `-icount shift=6`: each instruction advances virtual time by 64 ns, so SysTick (32 MHz) counts 2.048 ticks per instruction. The test calibrates this on a loop of known length and subtracts the call overhead. These are instruction counts, not cycles: QEMU models no pipeline, caches, memory wait states or MVE beats (the M55 executes a 128-bit vector instruction in two beats), and M7 dual issue is not modelled either. Board timings come from `DEBUG_FFT` and `FTN1.Tc` (`docs/stm32n6/hardware-checks.md`).

## Results (2026-12-05, QEMU 11.1.4, GCC 15.3.1)

All checks pass. Largest differences over the eight signals, relative to the largest DFT magnitude (tolerance 1e-5, magnitudes 2e-5, interpolated peak 1e-3 bin):

| Window | Helium vs scalar | Magnitudes | Peak bin | Interpolated peak | Helium vs DFT | scalar vs DFT | M7 vs DFT |
|---|---|---|---|---|---|---|---|
| 32 | 1.73e-07 | 3.45e-07 | same | 4.3e-08 bin | 1.15e-07 | 1.32e-07 | 1.32e-07 |
| 64 | 1.68e-07 | 2.50e-07 | same | 1.8e-08 bin | 8.84e-08 | 1.45e-07 | 1.45e-07 |
| 128 | 1.08e-07 | 2.00e-07 | same | 3.9e-08 bin | 1.06e-07 | 8.70e-08 | 8.70e-08 |
| 256 | 1.45e-07 | 3.33e-07 | same | 1.8e-08 bin | 1.20e-07 | 9.48e-08 | 9.48e-08 |
| 512 | 1.59e-07 | 1.95e-07 | same | 1.3e-08 bin | 1.59e-07 | 1.15e-07 | 1.15e-07 |
| 1024 | 2.12e-07 | 3.34e-07 | same | 2.6e-08 bin | 1.32e-07 | 1.25e-07 | 1.25e-07 |

Helium steps against the one-shot `arm_rfft_fast_f32`: identical at every size.

Instructions per step (mean over the signals):

| Window | Library | Hanning | cfft | bitrev | rfft | mag | cfft to rfft | total |
|---|---|---|---|---|---|---|---|---|
| 32 | Helium | 71 | 231 | 51 | 237 | 79 | 519 | 669 |
| 32 | scalar M55 | 189 | 489 | 202 | 436 | 145 | 1127 | 1461 |
| 32 | M7 | 194 | 536 | 204 | 452 | 139 | 1192 | 1525 |
| 64 | Helium | 111 | 528 | 81 | 345 | 103 | 954 | 1168 |
| 64 | scalar M55 | 349 | 1152 | 454 | 868 | 253 | 2474 | 3076 |
| 64 | M7 | 362 | 1257 | 470 | 900 | 251 | 2627 | 3240 |
| 128 | Helium | 191 | 874 | 149 | 561 | 151 | 1584 | 1926 |
| 128 | scalar M55 | 669 | 2448 | 526 | 1732 | 469 | 4706 | 5844 |
| 128 | M7 | 698 | 2639 | 546 | 1796 | 475 | 4981 | 6154 |
| 256 | Helium | 351 | 2082 | 268 | 993 | 247 | 3343 | 3941 |
| 256 | scalar M55 | 1309 | 6218 | 1894 | 3460 | 901 | 11572 | 13782 |
| 256 | M7 | 1370 | 6611 | 1990 | 3588 | 923 | 12189 | 14482 |
| 512 | Helium | 671 | 3935 | 540 | 1857 | 439 | 6332 | 7442 |
| 512 | scalar M55 | 2589 | 13940 | 3982 | 6916 | 1765 | 24838 | 29192 |
| 512 | M7 | 2714 | 14737 | 4194 | 7172 | 1819 | 26103 | 30636 |
| 1024 | Helium | 1311 | 9266 | 1050 | 3585 | 823 | 13901 | 16035 |
| 1024 | scalar M55 | 5149 | 28892 | 4054 | 13828 | 3493 | 46774 | 55416 |
| 1024 | M7 | 5402 | 30404 | 4270 | 14340 | 3611 | 49014 | 58027 |
