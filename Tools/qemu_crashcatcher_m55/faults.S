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

/* Faults with known register contents, run as thread functions: R0-R11
   are 0xC0DE0000 + n, R12 the address used, LR 0xC0DE00E1. Assembled with
   MVE for the VPR. See main.c.*/

#include "faults.h"

    .syntax unified
    .thumb
    .text

    /* SP at the fault and a PSPLIM 512 bytes below it, for the checks */
    .macro save_sp_set_psplim
    ldr     r0, =g_fault_sp
    mov     r1, sp
    str     r1, [r0]
    sub     r1, r1, #512
    bic     r1, r1, #7
    msr     psplim, r1
    ldr     r0, =g_fault_psplim
    str     r1, [r0]
    .endm

    .macro load_known addr
    ldr     r0, =0xC0DE0000
    ldr     r1, =0xC0DE0001
    ldr     r2, =0xC0DE0002
    ldr     r3, =0xC0DE0003
    ldr     r4, =0xC0DE0004
    ldr     r5, =0xC0DE0005
    ldr     r6, =0xC0DE0006
    ldr     r7, =0xC0DE0007
    ldr     r8, =0xC0DE0008
    ldr     r9, =0xC0DE0009
    ldr     r10, =0xC0DE000A
    ldr     r11, =0xC0DE000B
    ldr     r12, =\addr
    ldr     lr, =FAULT_LR
    .endm

    /* load from an address with nothing behind it: BusFault, escalated */
    .global fault_bad_load
    .type fault_bad_load, %function
    .thumb_func
fault_bad_load:
    save_sp_set_psplim
    load_known BAD_ADDRESS
    .global fault_bad_load_pc
fault_bad_load_pc:
    ldr     r0, [r12]
    b       .
    .pool
    .size fault_bad_load, .-fault_bad_load

    /* permanently undefined instruction: UsageFault, escalated */
    .global fault_udf
    .type fault_udf, %function
    .thumb_func
fault_udf:
    save_sp_set_psplim
    load_known 0xC0DE000C
    .global fault_udf_pc
fault_udf_pc:
    udf     #0
    b       .
    .pool
    .size fault_udf, .-fault_udf

    /* S0-S31 = FP_PATTERN + n, a known FPSCR and VPR */
    .macro load_fp
    .irp n, 0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
    ldr     r0, =(FP_PATTERN + \n)
    vmov    s\n, r0
    .endr
    ldr     r0, =FPSCR_VALUE
    vmsr    fpscr, r0
    vmrs    r0, fpscr
    ldr     r1, =g_fault_fpscr
    str     r0, [r1]
    ldr     r0, =VPR_VALUE
    vmsr    p0, r0
    vmrs    r0, vpr
    ldr     r1, =g_fault_vpr
    str     r0, [r1]
    .endm

    /* the same with the FP registers and VPR live: extended frame */
    .global fault_fp_udf
    .type fault_fp_udf, %function
    .thumb_func
fault_fp_udf:
    save_sp_set_psplim
    load_fp
    load_known 0xC0DE000C
    .global fault_fp_udf_pc
fault_fp_udf_pc:
    udf     #1
    b       .
    .pool
    .size fault_fp_udf, .-fault_fp_udf

    /* CONTROL.FPCA cleared: basic frame, the dump reads S0-S31 and VPR live */
    .global fault_nofpca_udf
    .type fault_nofpca_udf, %function
    .thumb_func
fault_nofpca_udf:
    save_sp_set_psplim
    load_fp
    mrs     r0, control
    bic     r0, r0, #4
    msr     control, r0
    isb
    load_known 0xC0DE000C
    .global fault_nofpca_udf_pc
fault_nofpca_udf_pc:
    udf     #2
    b       .
    .pool
    .size fault_nofpca_udf, .-fault_nofpca_udf

    .end
