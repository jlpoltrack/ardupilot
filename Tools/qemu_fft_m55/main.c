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

/* Gyro FFT on QEMU mps3-an547 (Cortex-M55): the STM32N6 Helium steps
   (AP_HAL_ChibiOS/DSP_Helium.cpp on CMSIS-DSP v1.18.0) against CMSIS-DSP's
   one-shot arm_rfft_fast_f32, the scalar CMSIS_5 5.6.0 steps (M55 and M7
   libraries) and a double precision DFT, with instruction counts per step.
   Output and exit status through semihosting. See README.md.*/

#include <math.h>
#include <string.h>

#include "ch.h"
#include "hal.h"
#include "fft_variants.h"

#define SYSTEM_CLOCK 32000000U
#define MAX_WINDOW 1024U
#define NUM_SIGNALS 8U

/* Tolerances, relative to the largest DFT magnitude of the signal (|X|max):
   complex outputs Helium vs scalar and each vs the double DFT 1e-5, squared
   magnitudes 2e-5 of |X|max^2, interpolated peak 1e-3 bin.*/
#define TOL_COMPLEX 1e-5
#define TOL_MAG 2e-5
#define TOL_PEAK_BINS 1e-3

CH_IRQ_HANDLER(SysTick_Handler) {

  CH_IRQ_PROLOGUE();

  chSysLockFromISR();
  chSysTimerHandlerI();
  chSysUnlockFromISR();

  CH_IRQ_EPILOGUE();
}

/*===========================================================================*/
/* Semihosting output.                                                       */
/*===========================================================================*/

static int semihost_call(int op, void *arg) {
  register int r0 __asm__("r0") = op;
  register void *r1 __asm__("r1") = arg;

  __asm__ volatile ("bkpt 0xAB" : "+r" (r0) : "r" (r1) : "memory");
  return r0;
}

static void put_c(char c) {

  (void)semihost_call(0x03, &c);                /* SYS_WRITEC */
}

static void put_s(const char *s) {

  (void)semihost_call(0x04, (void *)s);         /* SYS_WRITE0 */
}

static void semihost_exit(int code) {
  uint32_t args[2] = {0x20026U, (uint32_t)code}; /* ApplicationExit */

  (void)semihost_call(0x20, args);              /* SYS_EXIT_EXTENDED */
  while (true) {
  }
}

/* unsigned decimal, right aligned in width characters */
static void put_u(uint32_t v, unsigned width) {
  char buf[11];
  unsigned n = 0U;

  do {
    buf[n++] = (char)('0' + (v % 10U));
    v /= 10U;
  } while (v != 0U);
  while (width > n) {
    put_c(' ');
    width--;
  }
  while (n > 0U) {
    put_c(buf[--n]);
  }
}

/* v >= 0 as d.dde-XX */
static void put_e(double v) {
  int e = 0;

  if (v <= 0.0) {
    put_s("0       ");
    return;
  }
  e = (int)floor(log10(v));
  double m = v / pow(10.0, e);
  unsigned d = (unsigned)lround(m * 100.0);
  if (d >= 1000U) {
    d /= 10U;
    e++;
  }
  put_c((char)('0' + d / 100U));
  put_c('.');
  put_c((char)('0' + (d / 10U) % 10U));
  put_c((char)('0' + d % 10U));
  put_c('e');
  put_c(e < 0 ? '-' : '+');
  if (e < 0) {
    e = -e;
  }
  put_c((char)('0' + e / 10));
  put_c((char)('0' + e % 10));
}

/*===========================================================================*/
/* Instruction counts: SysTick at 0xFFFFFF reload, QEMU run with -icount     */
/* (virtual time per instruction fixed), calibrated on a loop of known size. */
/*===========================================================================*/

enum {ST_NONE, ST_HANNING, ST_CFFT, ST_BITREV, ST_STAGE, ST_MAG, ST_NUM};
static const char *const step_names[ST_NUM] = {
  "", "Hanning", "cfft", "bitrev", "rfft", "mag"
};

struct variant_ops {
  const char *name;
  void (*init)(uint16_t window_size);
  void (*hanning)(const float *in, const float *window, float *out, uint32_t n);
  void (*cfft)(float *buf);
  void (*bitrev)(float *buf);
  void (*stage)(const float *buf, float *out);
  void (*mag)(const float *rfft, float *bins, uint32_t window_size);
};

enum {V_HELIUM, V_S56, V_M7, V_NUM};
static const struct variant_ops variants[V_NUM] = {
  {"Helium v1.18.0 (M55)", helium_init, helium_hanning, helium_cfft,
   helium_bitrev, helium_stage, helium_mag},
  {"scalar 5.6.0 (M55)  ", s56_init, s56_hanning, s56_cfft, s56_bitrev,
   s56_stage, s56_mag},
  {"scalar 5.6.0 (M7 lib)", m7_init, m7_hanning, m7_cfft, m7_bitrev,
   m7_stage, m7_mag},
};

static float x_in[MAX_WINDOW], window[MAX_WINDOW];
static float buf[V_NUM][MAX_WINDOW] __attribute__((aligned(16)));
static float out[V_NUM][MAX_WINDOW + 2] __attribute__((aligned(16)));
static float bins[V_NUM][MAX_WINDOW / 2U + 1U] __attribute__((aligned(16)));
static float windowed[MAX_WINDOW] __attribute__((aligned(16)));
static float ref_in[MAX_WINDOW] __attribute__((aligned(16)));
static float ref_out[MAX_WINDOW] __attribute__((aligned(16)));
static double dft_re[MAX_WINDOW / 2U + 1U], dft_im[MAX_WINDOW / 2U + 1U];
static double cos_tab[MAX_WINDOW], sin_tab[MAX_WINDOW];

static struct {
  const struct variant_ops *ops;
  unsigned step;
  float *buf;
  float *out;
  float *bins;
  uint32_t window_size;
} ctx;

static void __attribute__((noinline)) run_step(void) {

  switch (ctx.step) {
  case ST_HANNING:
    ctx.ops->hanning(x_in, window, ctx.buf, ctx.window_size);
    break;
  case ST_CFFT:
    ctx.ops->cfft(ctx.buf);
    break;
  case ST_BITREV:
    ctx.ops->bitrev(ctx.buf);
    break;
  case ST_STAGE:
    ctx.ops->stage(ctx.buf, ctx.out);
    break;
  case ST_MAG:
    ctx.ops->mag(ctx.out, ctx.bins, ctx.window_size);
    break;
  default:
    break;
  }
}

static void __attribute__((noinline)) calib_loop(uint32_t n) {

  __asm__ volatile ("1: subs %0, %0, #1 \n\t"
                    "   bne  1b         \n\t"
                    : "+r" (n) : : "cc");
}

/* SysTick ticks taken by fn(arg), interrupts masked.*/
static uint32_t ticks_of(void (*fn)(uint32_t), uint32_t arg) {
  uint32_t load, t0, t1;

  chSysLock();
  load = SysTick->LOAD;
  SysTick->LOAD = 0xFFFFFFU;
  SysTick->VAL = 0U;
  t0 = SysTick->VAL;
  fn(arg);
  t1 = SysTick->VAL;
  SysTick->LOAD = load;
  SysTick->VAL = 0U;
  chSysUnlock();
  return (t0 - t1) & 0xFFFFFFU;
}

static void run_step_arg(uint32_t arg) {

  (void)arg;
  run_step();
}

static double ticks_per_insn, overhead_ticks;

static void calibrate(void) {
  double sum = 0.0;

  /* calib_loop(n) runs 2n + c instructions */
  uint32_t a = ticks_of(calib_loop, 1000U);
  uint32_t b = ticks_of(calib_loop, 201000U);
  ticks_per_insn = (double)(b - a) / 400000.0;
  ctx.step = ST_NONE;
  for (unsigned i = 0U; i < 16U; i++) {
    sum += (double)ticks_of(run_step_arg, 0U);
  }
  overhead_ticks = sum / 16.0;
}

/* instructions of one step on the current ctx */
static double measure_step(unsigned step) {

  ctx.step = step;
  return ((double)ticks_of(run_step_arg, 0U) - overhead_ticks) / ticks_per_insn;
}

/*===========================================================================*/
/* Signals and checks.                                                       */
/*===========================================================================*/

struct signal {
  const char *name;
  double k1, a1, k2, a2, dc, noise;
};

/* frequencies in bins for window size w */
static struct signal make_signal(unsigned i, unsigned w) {
  const double h = (double)w;
  struct signal s = {"", 0.0, 0.0, 0.0, 0.0, 0.0, 0.0};

  switch (i) {
  case 0:
    s.name = "on bin";
    s.k1 = h / 8.0;
    s.a1 = 1.0;
    break;
  case 1:
    s.name = "near bin (+0.1)";
    s.k1 = floor(h / 5.0) + 0.1;
    s.a1 = 1.0;
    break;
  case 2:
    s.name = "between bins";
    s.k1 = floor(h / 3.0) + 0.5;
    s.a1 = 1.0;
    break;
  case 3:
    s.name = "two tones + DC";
    s.k1 = floor(h / 10.0) + 0.25;
    s.a1 = 1.0;
    s.k2 = floor(0.37 * h) + 0.6;
    s.a2 = 0.3;
    s.dc = 0.2;
    break;
  case 4:
    s.name = "noise";
    s.noise = 1.0;
    break;
  case 5:
    s.name = "tone in noise";
    s.k1 = floor(h / 4.0) + 0.3;
    s.a1 = 2.0;
    s.noise = 0.5;
    break;
  case 6:
    s.name = "low (1.4 bins)";
    s.k1 = 1.4;
    s.a1 = 1.0;
    break;
  default:
    s.name = "near Nyquist";
    s.k1 = h / 2.0 - 1.3;
    s.a1 = 1.0;
    break;
  }
  return s;
}

static uint32_t lcg_state;
static double lcg_uniform(void) {

  lcg_state = lcg_state * 1664525U + 1013904223U;
  return (double)(lcg_state >> 8) / 8388608.0 - 1.0;
}

static void make_input(const struct signal *s, unsigned w) {
  const double tau = 6.283185307179586;

  lcg_state = 12345U + w;
  for (unsigned n = 0U; n < w; n++) {
    double v = s->dc + s->a1 * sin(tau * s->k1 * n / w + 0.3) +
               s->a2 * sin(tau * s->k2 * n / w + 1.1);
    if (s->noise > 0.0) {
      v += s->noise * lcg_uniform();
    }
    x_in[n] = (float)v;
  }
}

/* double precision DFT of the windowed input, bins 0..w/2 */
static void dft(unsigned w) {

  for (unsigned m = 0U; m < w; m++) {
    cos_tab[m] = cos(6.283185307179586 * m / w);
    sin_tab[m] = sin(6.283185307179586 * m / w);
  }
  for (unsigned k = 0U; k <= w / 2U; k++) {
    double re = 0.0, im = 0.0;
    for (unsigned n = 0U; n < w; n++) {
      unsigned m = (k * n) % w;
      re += (double)windowed[n] * cos_tab[m];
      im -= (double)windowed[n] * sin_tab[m];
    }
    dft_re[k] = re;
    dft_im[k] = im;
  }
}

/* CMSIS packing: [0] = X0, [1] = X(w/2) (both real), then re, im of X1.. */
static void cmsis_bin(const float *o, unsigned k, unsigned w, double *re,
                      double *im) {

  if (k == 0U) {
    *re = o[0];
    *im = 0.0;
  }
  else if (k == w / 2U) {
    *re = o[1];
    *im = 0.0;
  }
  else {
    *re = o[2U * k];
    *im = o[2U * k + 1U];
  }
}

static double max_complex_diff(const float *a, const float *b, unsigned w) {
  double m = 0.0;

  for (unsigned k = 0U; k <= w / 2U; k++) {
    double ar, ai, br, bi;
    cmsis_bin(a, k, w, &ar, &ai);
    cmsis_bin(b, k, w, &br, &bi);
    double d = hypot(ar - br, ai - bi);
    m = d > m ? d : m;
  }
  return m;
}

static double max_dft_diff(const float *a, unsigned w) {
  double m = 0.0;

  for (unsigned k = 0U; k <= w / 2U; k++) {
    double ar, ai;
    cmsis_bin(a, k, w, &ar, &ai);
    double d = hypot(ar - dft_re[k], ai - dft_im[k]);
    m = d > m ? d : m;
  }
  return m;
}

/* peak bin in 1..w/2-1 (the FFT's search range), and whether it is a tie */
static unsigned peak_bin(const float *b, unsigned w, bool *tie) {
  unsigned best = 1U;
  float second = 0.0f;

  for (unsigned k = 2U; k < w / 2U; k++) {
    if (b[k] > b[best]) {
      second = b[best];
      best = k;
    }
    else if (b[k] > second) {
      second = b[k];
    }
  }
  *tie = (b[best] - second) < 1e-4f * b[best];
  return best;
}

/* DSP::calculate_candans_estimator on the CMSIS output */
static double candan(const float *o, unsigned k, unsigned w) {

  if ((k <= 1U) || (k >= w / 2U - 1U)) {
    return 0.0;
  }
  const double pi_n = 3.141592653589793 / 32.0;
  const double factor = tan(pi_n) / pi_n;
  const unsigned km1 = (k - 1U) * 2U, kp1 = (k + 1U) * 2U, kk = k * 2U;
  double npr = o[km1] - o[kp1];
  double npc = o[km1 + 1U] - o[kp1 + 1U];
  double dpr = 2.0 * o[kk] - o[km1] - o[kp1];
  double dpc = 2.0 * o[kk + 1U] - o[km1 + 1U] - o[kp1 + 1U];
  double reald = dpr * dpr + dpc * dpc;
  if (reald == 0.0) {
    return 0.0;
  }
  double d = factor * (npr * dpr + npc * dpc) / reald;
  return d < -0.5 ? -0.5 : (d > 0.5 ? 0.5 : d);
}

static double insn_sum[6][V_NUM][ST_NUM];

static bool run_window(unsigned wi, unsigned w) {
  bool failed = false;
  double e_hs = 0.0, e_mag = 0.0, e_peak = 0.0;
  double e_dft[V_NUM] = {0.0, 0.0, 0.0};
  unsigned not_exact = 0U, peak_diff = 0U, ties = 0U;

  for (unsigned n = 0U; n < w; n++) {
    window[n] = (0.5f - 0.5f * cosf(2.0f * (float)M_PI * n / ((float)w - 1)));
  }
  for (unsigned si = 0U; si < NUM_SIGNALS; si++) {
    struct signal s = make_signal(si, w);
    make_input(&s, w);

    for (unsigned v = 0U; v < V_NUM; v++) {
      variants[v].init((uint16_t)w);
      ctx.ops = &variants[v];
      ctx.buf = buf[v];
      ctx.out = out[v];
      ctx.bins = bins[v];
      ctx.window_size = w;
      for (unsigned st = ST_HANNING; st < ST_NUM; st++) {
        if (st == ST_CFFT) {
          memcpy(windowed, buf[v], w * sizeof (float));
        }
        insn_sum[wi][v][st] += measure_step(st);
      }
    }

    /* CMSIS-DSP's own one-shot FFT on the same windowed input */
    memcpy(ref_in, windowed, w * sizeof (float));
    helium_ref_init((uint16_t)w);
    helium_ref_rfft(ref_in, ref_out);
    if (memcmp(ref_out, out[V_HELIUM], w * sizeof (float)) != 0) {
      not_exact++;
    }

    dft(w);
    double peak = 0.0;
    for (unsigned k = 0U; k <= w / 2U; k++) {
      double a = hypot(dft_re[k], dft_im[k]);
      peak = a > peak ? a : peak;
    }
    double d = max_complex_diff(out[V_HELIUM], out[V_S56], w) / peak;
    e_hs = d > e_hs ? d : e_hs;
    for (unsigned v = 0U; v < V_NUM; v++) {
      d = max_dft_diff(out[v], w) / peak;
      e_dft[v] = d > e_dft[v] ? d : e_dft[v];
    }
    for (unsigned k = 0U; k <= w / 2U; k++) {
      d = fabs((double)bins[V_HELIUM][k] - (double)bins[V_S56][k]) /
          (peak * peak);
      e_mag = d > e_mag ? d : e_mag;
    }
    bool tie_h, tie_s;
    unsigned ph = peak_bin(bins[V_HELIUM], w, &tie_h);
    unsigned ps = peak_bin(bins[V_S56], w, &tie_s);
    if (tie_h || tie_s) {
      ties++;
    }
    else if (ph != ps) {
      peak_diff++;
    }
    else {
      d = fabs(candan(out[V_HELIUM], ph, w) - candan(out[V_S56], ps, w));
      e_peak = d > e_peak ? d : e_peak;
    }
  }

  failed = (not_exact != 0U) || (peak_diff != 0U) || (e_hs > TOL_COMPLEX) ||
           (e_mag > TOL_MAG) || (e_peak > TOL_PEAK_BINS);
  for (unsigned v = 0U; v < V_NUM; v++) {
    failed |= e_dft[v] > TOL_COMPLEX;
  }

  put_s("window ");
  put_u(w, 4U);
  put_s(": Helium vs scalar ");
  put_e(e_hs);
  put_s(", mag ");
  put_e(e_mag);
  put_s(", peak bins differ ");
  put_u(peak_diff, 1U);
  put_s(" (ties ");
  put_u(ties, 1U);
  put_s("), interp ");
  put_e(e_peak);
  put_s(" bin; vs DFT: Helium ");
  put_e(e_dft[V_HELIUM]);
  put_s(", scalar ");
  put_e(e_dft[V_S56]);
  put_s(", M7 lib ");
  put_e(e_dft[V_M7]);
  put_s("; steps vs one-shot: ");
  put_s(not_exact == 0U ? "identical" : "DIFFER");
  put_s(failed ? "  FAILED\r\n" : "  OK\r\n");
  return failed;
}

static const unsigned windows[6] = {32U, 64U, 128U, 256U, 512U, 1024U};

static void print_counts(void) {

  put_s("\r\nInstructions per step (QEMU -icount, mean of the signals; ");
  put_s("Hanning and mag as in DSP.cpp, CMSIS calls only)\r\n");
  put_s("window variant                 Hanning   cfft bitrev   rfft    mag"
        "  cfft..rfft  total\r\n");
  for (unsigned wi = 0U; wi < 6U; wi++) {
    for (unsigned v = 0U; v < V_NUM; v++) {
      uint32_t s[ST_NUM];
      uint32_t mid = 0U, total = 0U;
      for (unsigned st = ST_HANNING; st < ST_NUM; st++) {
        s[st] = (uint32_t)lround(insn_sum[wi][v][st] / NUM_SIGNALS);
        total += s[st];
        if ((st >= ST_CFFT) && (st <= ST_STAGE)) {
          mid += s[st];
        }
      }
      put_u(windows[wi], 6U);
      put_s(" ");
      put_s(variants[v].name);
      for (unsigned i = strlen(variants[v].name); i < 22U; i++) {
        put_c(' ');
      }
      for (unsigned st = ST_HANNING; st < ST_NUM; st++) {
        put_u(s[st], st == ST_HANNING ? 8U : 7U);
      }
      put_u(mid, 12U);
      put_u(total, 7U);
      put_s("\r\n");
    }
  }
  (void)step_names;
}

int main(void) {
  bool failed = false;

  SysTick->LOAD = SYSTEM_CLOCK / CH_CFG_ST_FREQUENCY - (systime_t)1;
  SysTick->VAL = (uint32_t)0;
  SysTick->CTRL = SysTick_CTRL_CLKSOURCE_Msk | SysTick_CTRL_ENABLE_Msk |
                  SysTick_CTRL_TICKINT_Msk;
  NVIC_SetPriority(SysTick_IRQn, CORTEX_PRIORITY_PENDSV - 1);

  chSysInit();

  calibrate();
  put_s("SysTick ticks per instruction ");
  put_e(ticks_per_insn);
  put_s(", measurement overhead ");
  put_e(overhead_ticks / ticks_per_insn);
  put_s(" instructions\r\n");
  put_s("Tolerances (of |X|max): complex 1.00e-05, mag 2.00e-05 of |X|max^2,"
        " interpolated peak 1.00e-03 bin\r\n");

  for (unsigned wi = 0U; wi < 6U; wi++) {
    failed |= run_window(wi, windows[wi]);
  }
  print_counts();

  put_s(failed ? "RESULT: FAIL\r\n" : "RESULT: PASS\r\n");
  semihost_exit(failed ? 1 : 0);
  return 0;
}
