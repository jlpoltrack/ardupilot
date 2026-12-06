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

// Built with MVE and CMSIS-DSP v1.18.0's headers (Tools/ardupilotwaf/chibios.py); includes no
// ArduPilot headers, so no inline ArduPilot code is compiled with MVE here
#include <hwdef.h>
#include "DSP_Helium.h"

#if HAL_DSP_HELIUM

#include <new>
#include <arm_math.h>
#include <arm_fft_stages_mve.h>

#if !defined(ARM_MATH_MVEF)
#error "DSP_Helium.cpp needs MVE with floating point: build it with -mcpu=cortex-m55"
#endif

using namespace ChibiOS;

static const arm_rfft_fast_instance_f32 *rfft(const uint32_t *instance)
{
    return reinterpret_cast<const arm_rfft_fast_instance_f32 *>(instance);
}

void HeliumRFFT::init(uint16_t window_size)
{
    static_assert(sizeof(arm_rfft_fast_instance_f32) == sizeof(_instance), "HeliumRFFT::_instance size");
    static_assert(alignof(arm_rfft_fast_instance_f32) <= alignof(uint32_t), "HeliumRFFT::_instance alignment");
    arm_rfft_fast_instance_f32 *S = new (_instance) arm_rfft_fast_instance_f32;

    switch (window_size) {
    case 32:
        arm_rfft_fast_init_32_f32(S);
        break;
    case 64:
        arm_rfft_fast_init_64_f32(S);
        break;
    case 128:
        arm_rfft_fast_init_128_f32(S);
        break;
    case 256:
        arm_rfft_fast_init_256_f32(S);
        break;
    case 512:
        arm_rfft_fast_init_512_f32(S);
        break;
    case 1024:
        arm_rfft_fast_init_1024_f32(S);
        break;
    }
}

void HeliumRFFT::cfft(float *buf) const
{
    // radix-4 for 16, 64 and 256 points; one radix-2 pass then two radix-4 halves for 32, 128 and 512
    arm_cfft_f32(&rfft(_instance)->Sint, buf, 0, 0);
}

void HeliumRFFT::bitreversal(float *buf) const
{
    const arm_cfft_instance_f32 *Sint = &rfft(_instance)->Sint;
    arm_bitreversal_32_mve(reinterpret_cast<uint32_t *>(buf), Sint->bitRevLength, Sint->pBitRevTable);
}

void HeliumRFFT::stage_rfft(const float *buf, float *out) const
{
    stage_rfft_f32(rfft(_instance), buf, out);
}

#endif // HAL_DSP_HELIUM
