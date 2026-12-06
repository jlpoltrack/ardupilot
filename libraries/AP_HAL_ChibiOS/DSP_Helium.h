/*
 * This file is free software: you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the
 * Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This file is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * See the GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program.  If not, see <http://www.gnu.org/licenses/>.
 */
#pragma once

// Helium (MVE) gyro FFT for the Cortex-M55 (STM32N6) on CMSIS-DSP v1.18.0 (libraries/AP_GyroFFT/CMSIS-DSP).
// Only DSP_Helium.cpp is built with MVE and sees CMSIS-DSP's headers, so this header uses plain types.
#ifndef HAL_DSP_HELIUM
#define HAL_DSP_HELIUM 0
#endif

#if HAL_DSP_HELIUM

#include <stdint.h>

extern "C" {
// the CMSIS-DSP functions DSP.cpp and DSP.h call directly; DSP_Helium.cpp checks them against arm_math.h
void arm_mult_f32(const float *pSrcA, const float *pSrcB, float *pDst, uint32_t blockSize);
void arm_add_f32(const float *pSrcA, const float *pSrcB, float *pDst, uint32_t blockSize);
void arm_scale_f32(const float *pSrc, float scale, float *pDst, uint32_t blockSize);
void arm_cmplx_mag_squared_f32(const float *pSrc, float *pDst, uint32_t numSamples);
void arm_mean_f32(const float *pSrc, uint32_t blockSize, float *pResult);
void arm_max_f32(const float *pSrc, uint32_t blockSize, float *pResult, uint32_t *pIndex);
}

namespace ChibiOS {

// arm_rfft_fast_f32 (forward) in the three steps DSP.cpp times separately
class HeliumRFFT {
public:
    // set up for a window of 32 to 1024 samples
    void init(uint16_t window_size);
    // complex FFT of the window_size / 2 complex values in buf, in place, without bit reversal
    void cfft(float *buf) const;
    // bit reversal of the complex FFT in buf, in place
    void bitreversal(float *buf) const;
    // real FFT in out (window_size floats) from the bit-reversed complex FFT in buf
    void stage_rfft(const float *buf, float *out) const;

private:
    // arm_rfft_fast_instance_f32 in its Helium layout; DSP_Helium.cpp checks size and alignment
    uint32_t _instance[12];
};

}

#endif // HAL_DSP_HELIUM
