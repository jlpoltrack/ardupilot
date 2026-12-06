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

/* CrashCatcher on QEMU mps3-an547 (Cortex-M55): the production fault handler
   (hwdef/common/CrashCatcher_armv7m_asm.S) and CrashCatcher.cpp, with a dump
   backend that writes to RAM in place of the NOR. Each fault runs in its own
   thread with known register values (faults.S); the dump is parsed and
   checked against them. Output and exit status through semihosting.*/

#include <string.h>

#include "ch.h"
#include "hal.h"
#include "CrashCatcher.h"
#include "faults.h"

#define SYSTEM_CLOCK 32000000U
#define FPDSCR_VALUE 0x00040000U  /* CRT0_FPDSCR_INIT in the Makefile */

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

static void put_s(const char *s) {

  (void)semihost_call(0x04, (void *)s);         /* SYS_WRITE0 */
}

static void put_x(uint32_t v) {
  char buf[11] = "0x";

  for (unsigned i = 0U; i < 8U; i++) {
    buf[2U + i] = "0123456789abcdef"[(v >> (28U - 4U * i)) & 0xFU];
  }
  buf[10] = '\0';
  put_s(buf);
}

static void semihost_exit(int code) {
  uint32_t args[2] = {0x20026U, (uint32_t)code}; /* ApplicationExit */

  (void)semihost_call(0x20, args);              /* SYS_EXIT_EXTENDED */
  while (true) {
  }
}

/*===========================================================================*/
/* RAM dump backend, the CrashDump.cpp callbacks.                            */
/*===========================================================================*/

volatile uint32_t g_fault_sp, g_fault_psplim, g_fault_fpscr, g_fault_vpr;

static uint8_t dump[4096];
static size_t dump_len;
static bool dump_truncated;
static uint32_t marker[4] = {0x11111111U, 0x22222222U, 0x33333333U, 0x44444444U};

static void fault_resume(void) {

  chThdExit(MSG_OK);
}

const CrashCatcherMemoryRegion *CrashCatcher_GetMemoryRegions(void) {
  static CrashCatcherMemoryRegion regions[2];

  regions[0].startAddress = (uint32_t)(uintptr_t)marker;
  regions[0].endAddress = (uint32_t)(uintptr_t)marker + sizeof(marker);
  regions[0].elementSize = CRASH_CATCHER_WORD;
  regions[1].startAddress = 0xFFFFFFFFU;
  regions[1].endAddress = 0xFFFFFFFFU;
  regions[1].elementSize = CRASH_CATCHER_BYTE;
  return regions;
}

void CrashCatcher_DumpStart(const CrashCatcherInfo *info) {

  (void)info;
  dump_len = 0U;
  dump_truncated = false;
}

void CrashCatcher_DumpMemory(const void *memory, CrashCatcherElementSizes size,
                             size_t count) {

  for (size_t i = 0U; i < count; i++) {
    uint32_t v;
    if (size == CRASH_CATCHER_WORD) {
      v = ((const volatile uint32_t *)memory)[i];
    }
    else if (size == CRASH_CATCHER_HALFWORD) {
      v = ((const volatile uint16_t *)memory)[i];
    }
    else {
      v = ((const volatile uint8_t *)memory)[i];
    }
    for (unsigned b = 0U; b < (unsigned)size; b++) {
      if (dump_len >= sizeof(dump)) {
        dump_truncated = true;
        return;
      }
      dump[dump_len++] = (uint8_t)(v >> (8U * b));
    }
  }
}

/* resume the faulting thread in fault_resume(), which ends it */
CrashCatcherReturnCodes CrashCatcher_DumpEnd(void) {
  uint32_t *frame = (uint32_t *)__get_PSP();

  frame[6] = (uint32_t)(uintptr_t)fault_resume & ~1U;
  frame[7] = 0x01000000U;
  __set_PSPLIM(0U);
  SCB->CFSR = SCB->CFSR;
  SCB->HFSR = SCB->HFSR;
  return CRASH_CATCHER_EXIT;
}

/*===========================================================================*/
/* Dump parsing and checks.                                                  */
/*===========================================================================*/

static unsigned failures;

static uint32_t word_at(size_t off) {
  uint32_t v;

  memcpy(&v, &dump[off], sizeof(v));
  return v;
}

static void check(const char *what, uint32_t got, uint32_t expected) {

  if (got != expected) {
    failures++;
    put_s("  FAIL ");
    put_s(what);
    put_s(": ");
    put_x(got);
    put_s(", expected ");
    put_x(expected);
    put_s("\r\n");
  }
}

/* data of the dumped memory region starting at address, NULL if absent */
static const uint8_t *region(size_t off, uint32_t address, uint32_t *size) {

  while (off + 8U <= dump_len) {
    uint32_t start = word_at(off), end = word_at(off + 4U);
    if (end < start || off + 8U + (end - start) > dump_len) {
      return NULL;
    }
    if (start == address) {
      *size = end - start;
      return &dump[off + 8U];
    }
    off += 8U + (end - start);
  }
  return NULL;
}

extern uint32_t __main_stack_base__;

static void check_dump(const char *name, const uint8_t *pc, uint32_t addr,
                       bool fp, bool basic, uint32_t cfsr_bit) {
  static const char *const rnames[12] = {"R0", "R1", "R2", "R3", "R4", "R5",
                                         "R6", "R7", "R8", "R9", "R10", "R11"};
  const uint32_t main_stack_base = (uint32_t)(uintptr_t)&__main_stack_base__;

  put_s(name);
  put_s(": ");
  put_x((uint32_t)dump_len);
  put_s(" bytes\r\n");
  check("truncated", dump_truncated, 0U);
  check("signature", word_at(0U), 0x00034363U);
  check("FP flag", word_at(4U), 1U);
  for (unsigned n = 0U; n < 12U; n++) {
    check(rnames[n], word_at(8U + 4U * n), 0xC0DE0000U + n);
  }
  check("R12", word_at(56U), addr);
  check("SP", word_at(60U), g_fault_sp);
  check("LR", word_at(64U), FAULT_LR);
  check("PC", word_at(68U), (uint32_t)(uintptr_t)pc & ~1U);
  check("xPSR T", word_at(72U) & 0x01000000U, 0x01000000U);
  check("PSP", word_at(80U), g_fault_sp - (basic ? 8U : 26U) * 4U);

  size_t off = 88U;
  for (unsigned n = 0U; n < 32U; n++) {
    if (fp) {
      check("S0-S31", word_at(off + 4U * n), FP_PATTERN + n);
    }
  }
  /* without an active FP context the handler's first FP instruction makes a
     new one: FPSCR from FPDSCR (CRT0_FPDSCR_INIT) and VPR cleared */
  if (fp) {
    check("FPSCR", word_at(off + 128U), basic ? FPDSCR_VALUE : g_fault_fpscr);
  }
  off += 132U;

  uint32_t size = 0U;
  const uint8_t *m = region(off, (uint32_t)(uintptr_t)marker, &size);
  check("marker region", (m != NULL) && (size == sizeof(marker)) &&
        (memcmp(m, marker, sizeof(marker)) == 0), 1U);

  const uint8_t *fsr = region(off, 0xE000ED28U, &size);
  check("fault status region", (fsr != NULL) && (size == 20U), 1U);
  if (fsr != NULL) {
    uint32_t cfsr, hfsr, bfar;
    memcpy(&cfsr, fsr, 4U);
    memcpy(&hfsr, fsr + 4U, 4U);
    memcpy(&bfar, fsr + 16U, 4U);
    check("CFSR bit", cfsr & cfsr_bit, cfsr_bit);
    check("HFSR FORCED", hfsr & (1U << 30), 1U << 30);
    if (cfsr_bit == (1U << 9)) {
      check("BFAR", bfar, addr);
    }
  }

  const uint8_t *v8 = region(off, (uint32_t)(uintptr_t)&g_crashCatcherArmv8m, &size);
  check("ARMv8-M region", (v8 != NULL) && (size == sizeof(CrashCatcherArmv8mRegisters)), 1U);
  if (v8 != NULL) {
    CrashCatcherArmv8mRegisters r;
    memcpy(&r, v8, sizeof(r));
    /* Secure stack, default callee stacking, thread mode, PSP, Secure */
    check("EXC_RETURN", r.exceptionLR, basic ? 0xFFFFFFFDU : 0xFFFFFFEDU);
    check("MSPLIM", r.msplim, main_stack_base);
    check("PSPLIM", r.psplim, g_fault_psplim);
    if (fp && !basic) {
      check("VPR", r.vpr, g_fault_vpr);
    }
    check("VPR valid", r.flags & CRASH_CATCHER_V8M_VPR_VALID,
          basic ? 0U : CRASH_CATCHER_V8M_VPR_VALID);
    put_s("  EXC_RETURN ");
    put_x(r.exceptionLR);
    put_s(" MSPLIM ");
    put_x(r.msplim);
    put_s(" PSPLIM ");
    put_x(r.psplim);
    put_s(" VPR ");
    put_x(r.vpr);
    put_s("\r\n");
  }
  check("MSPLIM restored", __get_MSPLIM(), main_stack_base);
  check("PSPLIM cleared", __get_PSPLIM(), 0U);
}

static THD_WORKING_AREA(wa_fault, 2048);

static void run_case(const char *name, tfunc_t fn, const uint8_t *pc,
                     uint32_t addr, bool fp, bool basic, uint32_t cfsr_bit) {

  thread_t *tp = chThdCreateStatic(wa_fault, sizeof(wa_fault), NORMALPRIO + 1,
                                   fn, NULL);
  (void)chThdWait(tp);
  check_dump(name, pc, addr, fp, basic, cfsr_bit);
}

int main(void) {

  SysTick->LOAD = SYSTEM_CLOCK / CH_CFG_ST_FREQUENCY - (systime_t)1;
  SysTick->VAL = (uint32_t)0;
  SysTick->CTRL = SysTick_CTRL_CLKSOURCE_Msk | SysTick_CTRL_ENABLE_Msk |
                  SysTick_CTRL_TICKINT_Msk;
  NVIC_SetPriority(SysTick_IRQn, CORTEX_PRIORITY_PENDSV - 1);

  chSysInit();

  /* With lazy FP switching every thread starts with an FP context, so
     extended frames unless CONTROL.FPCA is cleared. CFSR: BusFault
     PRECISERR (bit 9), UsageFault UNDEFINSTR (bit 16).*/
  run_case("bad load", fault_bad_load, fault_bad_load_pc, BAD_ADDRESS,
           false, false, 1U << 9);
  run_case("udf", fault_udf, fault_udf_pc, 0xC0DE000CU, false, false, 1U << 16);
  run_case("udf, FP and VPR in the extended frame", fault_fp_udf, fault_fp_udf_pc,
           0xC0DE000CU, true, false, 1U << 16);
  run_case("udf, FPCA clear, basic frame", fault_nofpca_udf, fault_nofpca_udf_pc,
           0xC0DE000CU, true, true, 1U << 16);

  put_s(failures != 0U ? "RESULT: FAIL\r\n" : "RESULT: PASS\r\n");
  semihost_exit(failures != 0U ? 1 : 0);
  return 0;
}
