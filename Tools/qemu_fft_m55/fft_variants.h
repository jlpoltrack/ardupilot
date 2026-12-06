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

// The gyro FFT steps of AP_HAL_ChibiOS/DSP.cpp for each library under test: helium_ (DSP_Helium.cpp and
// CMSIS-DSP v1.18.0), s56_ (CMSIS_5 5.6.0 M55 scalar library) and m7_ (Arm's CMSIS_5 5.6.0 M7 library)

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FFT_VARIANT_DECL(p)                                                         \
    void p##init(uint16_t window_size);                                             \
    void p##hanning(const float *in, const float *window, float *out, uint32_t n);  \
    void p##cfft(float *buf);                                                       \
    void p##bitrev(float *buf);                                                     \
    void p##stage(const float *buf, float *out);                                    \
    void p##mag(const float *rfft, float *bins, uint32_t window_size);

FFT_VARIANT_DECL(helium_)
FFT_VARIANT_DECL(s56_)
FFT_VARIANT_DECL(m7_)

// CMSIS-DSP v1.18.0's own one-shot arm_rfft_fast_f32 (Helium build); in is changed
void helium_ref_init(uint16_t window_size);
void helium_ref_rfft(float *in, float *out);

#ifdef __cplusplus
}
#endif
