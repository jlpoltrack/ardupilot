# CMSIS-DSP v1.18.0 - ArduPilot

This directory holds a Cortex-M55 Helium (MVE) build of CMSIS-DSP v1.18.0 for the gyro FFT on the STM32N6, and the headers it needs.
CMSIS-DSP moved out of CMSIS_5 after 5.9.0; the other boards keep the CMSIS_5 5.6.0 libraries in `../CMSIS_5`, and so does the STM32N6 with `define HAL_DSP_HELIUM 0` in its hwdef.

- Source: https://github.com/ARM-software/CMSIS-DSP, tag v1.18.0 (commit 4b6f26593e9d3b24a9bc93b3646a3a859238eae2), with the CMSIS-Core headers of CMSIS_5 5.9.0 (commit 2b7495b8535bdcb306dac29b9ded4cfb679d7e5c).
- `lib/libarm_cortexM55lfdp_mve_math.a`: built by `Tools/scripts/build_cmsis_dsp_lib.py` with `-mcpu=cortex-m55 -mfloat-abi=hard -mthumb -DARM_MATH_MVEF` and Arm's GCC options, `_f16` sources left out. Reproducible for a given compiler (built with Arm GNU Toolchain 15.3.Rel2).
- Patch `Tools/scripts/build_cmsis_dsp_lib_v1.18.0.patch`, applied before the build: makes the Helium `stage_rfft_f32` non-static, adds `arm_bitreversal_32_mve` (a function wrapping the static inline in-place bit reversal), and declares both in `include/arm_fft_stages_mve.h`. ArduPilot runs the real FFT as separate steps (complex FFT, bit reversal, real stage) and needs to call them one by one.
- `include/`: the headers `arm_math.h`, `arm_const_structs.h`, `arm_common_tables.h` and `arm_fft_stages_mve.h` pull in, from the patched tree. Only `libraries/AP_HAL_ChibiOS/DSP_Helium.cpp` is compiled with them (and with MVE), see `Tools/ardupilotwaf/chibios.py`.
- `LICENSE`: CMSIS-DSP is licensed under Apache-2.0.

The QEMU test in `Tools/qemu_fft_m55` checks this library against the 5.6.0 libraries and counts instructions per step.
