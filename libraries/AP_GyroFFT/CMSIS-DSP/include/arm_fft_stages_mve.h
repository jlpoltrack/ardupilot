/******************************************************************************
 * @file     arm_fft_stages_mve.h
 * @brief    Helium stages of arm_rfft_fast_f32, for running the FFT step by step
 ******************************************************************************/
/*
 * Added by ArduPilot to CMSIS-DSP v1.18.0 (SPDX-License-Identifier: Apache-2.0).
 *
 * arm_rfft_fast_f32() (forward) is, with ARM_MATH_MVEF:
 *   arm_cfft_f32(&S->Sint, p, 0, 0);   complex FFT without bit reversal
 *   arm_bitreversal_32_mve((uint32_t *)p, S->Sint.bitRevLength, S->Sint.pBitRevTable);
 *   stage_rfft_f32(S, p, pOut);        real FFT from the complex one
 * Upstream, both functions below are static (or static inline).
 */

#ifndef ARM_FFT_STAGES_MVE_H_
#define ARM_FFT_STAGES_MVE_H_

#include "arm_math_types.h"
#include "dsp/transform_functions.h"

#ifdef   __cplusplus
extern "C"
{
#endif

#if defined(ARM_MATH_MVEF) && !defined(ARM_MATH_AUTOVECTORIZE)

/* in-place bit reversal of 64-bit complex values, Helium gather/scatter */
void arm_bitreversal_32_mve(
        uint32_t * pSrc,
  const uint16_t   bitRevLen,
  const uint16_t * pBitRevTab);

/* real FFT output (pOut, fftLenRFFT floats) from the complex FFT in p; not in place */
void stage_rfft_f32(
  const arm_rfft_fast_instance_f32 * S,
  const float32_t * p,
        float32_t * pOut);

#endif

#ifdef   __cplusplus
}
#endif

#endif /* ARM_FFT_STAGES_MVE_H_ */
