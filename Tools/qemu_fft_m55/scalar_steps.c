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

/* The scalar steps of AP_HAL_ChibiOS/DSP.cpp (without HAL_DSP_HELIUM) on the
   CMSIS_5 5.6.0 headers and libraries. Built once per library with
   -DVARIANT=<prefix>; the Makefile prefixes the library's symbols and this
   object's references to them with the same prefix. */
#include <arm_math.h>
#include "fft_variants.h"

#define CAT2(a, b) a##b
#define CAT(a, b) CAT2(a, b)
#define FN(name) CAT(VARIANT, name)

void stage_rfft_f32(arm_rfft_fast_instance_f32 *S, float32_t *p, float32_t *pOut);
void arm_cfft_radix8by2_f32(arm_cfft_instance_f32 *S, float32_t *p1);
void arm_cfft_radix8by4_f32(arm_cfft_instance_f32 *S, float32_t *p1);
void arm_radix8_butterfly_f32(float32_t *pSrc, uint16_t fftLen, const float32_t *pCoef, uint16_t twidCoefModifier);
void arm_bitreversal_32(uint32_t *pSrc, const uint16_t bitRevLen, const uint16_t *pBitRevTable);

static arm_rfft_fast_instance_f32 S;
static uint16_t bin_count;

void FN(init)(uint16_t window_size)
{
    bin_count = window_size / 2;
    switch (window_size) {
    case 32:
        arm_rfft_32_fast_init_f32(&S);
        break;
    case 64:
        arm_rfft_64_fast_init_f32(&S);
        break;
    case 128:
        arm_rfft_128_fast_init_f32(&S);
        break;
    case 256:
        arm_rfft_256_fast_init_f32(&S);
        break;
    case 512:
        arm_rfft_512_fast_init_f32(&S);
        break;
    case 1024:
        arm_rfft_1024_fast_init_f32(&S);
        break;
    }
}

void FN(hanning)(const float *in, const float *window, float *out, uint32_t n)
{
    arm_mult_f32((float32_t *)in, (float32_t *)window, out, n);
}

/* DSP::step_arm_cfft_f32 */
void FN(cfft)(float *buf)
{
    arm_cfft_instance_f32 *Sint = &S.Sint;
    Sint->fftLen = S.fftLenRFFT / 2;

    switch (bin_count) {
    case 16:
    case 128:
        arm_cfft_radix8by2_f32(Sint, buf);
        break;
    case 32:
    case 256:
        arm_cfft_radix8by4_f32(Sint, buf);
        break;
    case 64:
    case 512:
        arm_radix8_butterfly_f32(buf, bin_count, Sint->pTwiddle, 1);
        break;
    }
}

void FN(bitrev)(float *buf)
{
    arm_bitreversal_32((uint32_t *)buf, S.Sint.bitRevLength, S.Sint.pBitRevTable);
}

void FN(stage)(const float *buf, float *out)
{
    stage_rfft_f32(&S, (float32_t *)buf, out);
}

void FN(mag)(const float *rfft_data, float *bins, uint32_t window_size)
{
    const uint32_t n = window_size / 2;
    arm_cmplx_mag_squared_f32((float32_t *)&rfft_data[2], &bins[1], n - 1);
    bins[0] = rfft_data[0] * rfft_data[0];
    bins[n] = rfft_data[1] * rfft_data[1];
}
