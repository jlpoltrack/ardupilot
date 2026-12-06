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

// The Helium steps as AP_HAL_ChibiOS/DSP.cpp runs them with HAL_DSP_HELIUM; built without MVE, like DSP.cpp
#include "DSP_Helium.h"
#include "fft_variants.h"

static ChibiOS::HeliumRFFT rfft;

void helium_init(uint16_t window_size)
{
    rfft.init(window_size);
}

void helium_hanning(const float *in, const float *window, float *out, uint32_t n)
{
    arm_mult_f32(in, window, out, n);
}

void helium_cfft(float *buf)
{
    rfft.cfft(buf);
}

void helium_bitrev(float *buf)
{
    rfft.bitreversal(buf);
}

void helium_stage(const float *buf, float *out)
{
    rfft.stage_rfft(buf, out);
}

void helium_mag(const float *rfft_data, float *bins, uint32_t window_size)
{
    const uint32_t bin_count = window_size / 2;
    arm_cmplx_mag_squared_f32(&rfft_data[2], &bins[1], bin_count - 1);
    bins[0] = rfft_data[0] * rfft_data[0];
    bins[bin_count] = rfft_data[1] * rfft_data[1];
}
