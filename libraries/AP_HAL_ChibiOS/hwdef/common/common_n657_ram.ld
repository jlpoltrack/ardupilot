/*
    ChibiOS - Copyright (C) 2006..2015 Giovanni Di Sirio

    Licensed under the Apache License, Version 2.0 (the "License");
    you may not use this file except in compliance with the License.
    You may obtain a copy of the License at

        http://www.apache.org/licenses/LICENSE-2.0

    Unless required by applicable law or agreed to in writing, software
    distributed under the License is distributed on an "AS IS" BASIS,
    WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
    See the License for the specific language governing permissions and
    limitations under the License.
*/

/*
    this file is included by the board specific ldscript.ld which is
    generated from hwdef.dat

    STM32N657 RAM image: no internal flash, the debugger or the bootloader
    loads vectors, code, constants and initialisers into ramimage, run in
    place. Sizes of instram (ITCM) and dataram (DTCM) follow the board's
    TCM split (TCM_SIZE_KB in hwdef.dat).
*/

/* RAM region to be used for Main stack. This stack accommodates the processing
   of all exceptions and interrupts*/
REGION_ALIAS("MAIN_STACK_RAM", dataram);

/* RAM region to be used for the process stack. This is the stack used by
   the main() function.*/
REGION_ALIAS("PROCESS_STACK_RAM", dataram);

/* RAM region to be used for data segment.*/
REGION_ALIAS("DATA_RAM", ram0);

/* RAM region to be used for BSS segment.*/
REGION_ALIAS("BSS_RAM", ram0);

/* RAM region to be used for the default heap.*/
REGION_ALIAS("HEAP_RAM", ram0);

/* RAM region to be used for DMA3 link structures: AHBSRAM, non-cacheable
   (MPU, board.c) and reached by GPDMA1 and HPDMA1.*/
REGION_ALIAS("DMA3_RAM", dma3ram);

/* The ChibiOS crt code looks at all of the __ramx_xxxx__ sections
   it will copy from __ramx_init_text__ to __ramx_init__ until __ramx_clear__ is hit
   it will then clear from __ramx_clear__ to __ramx_no_init__
   the number of areas actually used is determined by CRT0_AREAS_NUMBER
 */

/* AXISRAM1 */
__ram0_start__          = ORIGIN(ram0);
__ram0_size__           = LENGTH(ram0);
__ram0_end__            = __ram0_start__ + __ram0_size__;

/* ITCM for RAM functions */
__ram1_start__          = ORIGIN(instram);
__ram1_size__           = LENGTH(instram);
__ram1_end__            = __ram1_start__ + __ram1_size__;

ENTRY(Reset_Handler)

SECTIONS
{
    . = 0;
    _text = .;

    startup : ALIGN(16) SUBALIGN(16)
    {
        KEEP(*(.vectors))
    } > ramimage
    __firmware_crc_start__ = LOADADDR(startup);
    __firmware_crc_ext_start__ = 0;
    __firmware_crc_ext_end__ = 0;

    constructors : ALIGN(4) SUBALIGN(4)
    {
        __init_array_base__ = .;
        KEEP(*(SORT(.init_array.*)))
        KEEP(*(.init_array))
        __init_array_end__ = .;
    } > ramimage

    destructors : ALIGN(4) SUBALIGN(4)
    {
        __fini_array_base__ = .;
        KEEP(*(.fini_array))
        KEEP(*(SORT(.fini_array.*)))
        __fini_array_end__ = .;
    } > ramimage

    /* ITCM code, copied from the image by __init_ram_areas(): interrupt handlers
       (PORT_IRQ_ATTRIBUTES), __FASTRAMFUNC__ and __RAMFUNC__, and the hot code list
       of H7's common_extf.ld. Code that runs before the copy (crt0, __cpu_init,
       __early_init and the clock setup it calls) must stay out.*/
    .fastramfunc : ALIGN(4) SUBALIGN(4)
    {
        . = ALIGN(4);
        __ram1_init_text__ = LOADADDR(.fastramfunc);
        __ram1_init__ = .;
        /* performance critical sections of ChibiOS */
        EXCLUDE_FILE (*vectors.o *crt0_v8m-ml.o *crt1.o *board.o *chprintf.o)
        *libch.a:ch*.*(.text*)
        *libch.a:nvic.*(.text*)
        *libch.a:bouncebuffer.*(.text*)
        *libch.a:stm32_util.*(.text*)
        *libch.a:stm32_dma3*.*(.text*)
        *libch.a:memstreams.*(.text*)
        *libch.a:malloc.*(.text*)
        *libch.a:hrt.*(.text*)
        /* not the clock setup, it runs before the copy */
        EXCLUDE_FILE (*hal_lld.o *hal_safety.o)
        *libch.a:hal*.*(.text*)
        /* a selection of performance critical functions driven CPUInfo results */
        lib/lib*.a:Semaphores.*(.text*)
        lib/lib*.a:AP_Math.*(.text*)
        lib/lib*.a:vector3.*(.text*)
        lib/lib*.a:matrix3.*(.text*)
        /* only used on debug builds */
        *libg_nano.a:*memset*(.text*)
        *libg_nano.a:*memcpy*(.text*)
        *libm.a:*(.text*)
        *(.fastramfunc)
        *(.ramfunc*)
        . = ALIGN(4);
    } > instram AT > ramimage

    .ram1 (NOLOAD) : ALIGN(4)
    {
        . = ALIGN(4);
        __ram1_clear__ = .;
        . = ALIGN(4);
        __ram1_noinit__ = .;
        . = ALIGN(4);
        __ram1_free__ = .;
        . = ALIGN(4);
    } > instram

    .text : ALIGN(4) SUBALIGN(4)
    {
        /* we want app_descriptor near the start of the image so a false
           positive isn't found by the bootloader (eg. ROMFS) */
        KEEP(*(.apsec_data));
        KEEP(*(.app_descriptor));
        *(.text)
        *(.text.*)
        *(.rodata)
        *(.rodata.*)
        *(.glue_7t)
        *(.glue_7)
        *(.gcc*)
    } > ramimage

    .ARM.extab :
    {
        *(.ARM.extab* .gnu.linkonce.armextab.*)
    } > ramimage

    .ARM.exidx : {
        __exidx_start = .;
        *(.ARM.exidx* .gnu.linkonce.armexidx.*)
        __exidx_end = .;
     } > ramimage

    .eh_frame_hdr :
    {
        *(.eh_frame_hdr)
    } > ramimage

    .eh_frame : ONLY_IF_RO
    {
        *(.eh_frame)
    } > ramimage

    .textalign : ONLY_IF_RO
    {
        . = ALIGN(8);
    } > ramimage

    /* Legacy symbol, not used anywhere.*/
    . = ALIGN(4);
    PROVIDE(_etext = .);

    /* Special section for exceptions stack, 32 byte alignment as the
       ARMv8-M port's PORT_STACK_ALIGN.*/
    .mstack (NOLOAD) :
    {
        . = ALIGN(32);
        __main_stack_base__ = .;
        . += __main_stack_size__;
        . = ALIGN(32);
        __main_stack_end__ = .;
    } > MAIN_STACK_RAM

    /* Special section for process stack.*/
    .pstack (NOLOAD) :
    {
        . = ALIGN(32);
        __process_stack_base__ = .;
        __main_thread_stack_base__ = .;
        . += __process_stack_size__;
        . = ALIGN(32);
        __process_stack_end__ = .;
        __main_thread_stack_end__ = .;
    } > PROCESS_STACK_RAM

    /* Special section for GPDMA/HPDMA links, the DMA3 driver points the
       link base address (CLBAR) here, it must not exceed 64kB in size.*/
    .dma3 (NOLOAD) : ALIGN(16)
    {
        __dma3_base__ = .;
        *(.dma3)
        *(.dma3.*)
        *(.bss.__dma3_*)
        . = ALIGN(4);
        __dma3_end__ = .;
    } > DMA3_RAM

    .data : ALIGN(4)
    {
        . = ALIGN(4);
        PROVIDE(_textdata = LOADADDR(.data));
        PROVIDE(_data = .);
        __textdata_base__ = LOADADDR(.data);
        __data_base__ = .;
        *(.data)
        *(.data.*)
        *(.ramtext)
        . = ALIGN(4);
        PROVIDE(_edata = .);
        __data_end__ = .;
    } > DATA_RAM AT > ramimage

    .bss (NOLOAD) : ALIGN(4)
    {
        . = ALIGN(4);
        __bss_base__ = .;
        *(.bss)
        *(.bss.*)
        *(COMMON)
        . = ALIGN(4);
        __bss_end__ = .;
        PROVIDE(end = .);
    } > BSS_RAM

    .ram0_init : ALIGN(4)
    {
        . = ALIGN(4);
        __ram0_init_text__ = LOADADDR(.ram0_init);
        __ram0_init__ = .;
        *(.ram0_init)
        *(.ram0_init.*)
        . = ALIGN(4);
    } > ram0 AT > ramimage
    __firmware_crc_end__ = LOADADDR(.ram0_init) + SIZEOF(.ram0_init);

    .ram0 (NOLOAD) : ALIGN(4)
    {
        . = ALIGN(4);
        __ram0_clear__ = .;
        *(.ram0_clear)
        *(.ram0_clear.*)
        . = ALIGN(4);
        __ram0_noinit__ = .;
        *(.ram0)
        *(.ram0.*)
        . = ALIGN(4);
        __ram0_free__ = .;
    } > ram0

    /* The default heap uses the (statically) unused part of a RAM section.*/
    .heap (NOLOAD) :
    {
        . = ALIGN(8);
        __heap_base__ = .;
        . = ORIGIN(HEAP_RAM) + LENGTH(HEAP_RAM);
        __heap_end__ = .;
    } > HEAP_RAM
}
