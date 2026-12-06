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

/* CMSIS-DSP v1.18.0's one-shot real FFT, built with MVE and its headers */
#include <arm_math.h>
#include "fft_variants.h"

static arm_rfft_fast_instance_f32 S;

void helium_ref_init(uint16_t window_size)
{
    (void)arm_rfft_fast_init_f32(&S, window_size);
}

void helium_ref_rfft(float *in, float *out)
{
    arm_rfft_fast_f32(&S, in, out, 0);
}
