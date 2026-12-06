#pragma once

// known values loaded before each fault (faults.S), checked in the dump (main.c)
#define BAD_ADDRESS 0xF0000000
#define FAULT_LR 0xC0DE00E1
#define FP_PATTERN 0x3F800000
#define FPSCR_VALUE 0x00C00011
#define VPR_VALUE 0x0000A5C3

#if !defined(__ASSEMBLER__)
#include <stdint.h>

extern volatile uint32_t g_fault_sp, g_fault_psplim, g_fault_fpscr, g_fault_vpr;
void fault_bad_load(void *arg);
void fault_udf(void *arg);
void fault_fp_udf(void *arg);
void fault_nofpca_udf(void *arg);
extern const uint8_t fault_bad_load_pc[], fault_udf_pc[], fault_fp_udf_pc[], fault_nofpca_udf_pc[];
#endif
