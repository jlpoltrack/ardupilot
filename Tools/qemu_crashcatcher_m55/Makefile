##############################################################################
# CrashCatcher fault capture on QEMU mps3-an547 (Cortex-M55), on the ChibiOS
# AN547 demo's device files. See README.md.
#   make BUILDDIR=<dir> run
#

USE_OPT = -O2 -ggdb -fomit-frame-pointer -falign-functions=16
USE_COPT =
USE_CPPOPT = -fno-rtti -fno-exceptions
USE_LINK_GC = yes
USE_LDOPT =
USE_LTO = no
USE_VERBOSE_COMPILE = no
USE_SMART_BUILD = yes
USE_PROCESS_STACKSIZE = 0x800
USE_EXCEPTIONS_STACKSIZE = 0x800
USE_FPU = hard
USE_FPU_OPT = -mfloat-abi=$(USE_FPU)

# ArduPilot's STM32N6 build: no MVE outside the FFT, lazy FP stacking, no thread PSPLIM
PROJECT = crashcatcher
MCU  = cortex-m55+nomve

ARDUPILOT := ../..
CHIBIOS   := $(ARDUPILOT)/modules/ChibiOS
DEMO      := $(CHIBIOS)/demos/various/RT-ARMCM55-QEMU-AN547
CONFDIR   := $(DEMO)/cfg
BUILDDIR  ?= ./build
DEPDIR    ?= $(BUILDDIR)/.dep
HAL_DIR   := $(ARDUPILOT)/libraries/AP_HAL_ChibiOS

include $(CHIBIOS)/os/license/license.mk

STARTUPSRC = $(CHIBIOS)/os/common/startup/ARMCMx/compilers/GCC/crt1.c
STARTUPASM = $(CHIBIOS)/os/common/startup/ARMCMx/compilers/GCC/crt0_v8m-ml.S \
             $(CHIBIOS)/os/common/startup/ARMCMx/compilers/GCC/vectors.S
STARTUPINC = $(CHIBIOS)/os/common/portability/GCC \
             $(CHIBIOS)/os/common/startup/ARMCMx/compilers/GCC \
             $(DEMO)/device \
             $(CHIBIOS)/os/common/ext/ARM/CMSIS-5.9/Core/Include
STARTUPLD  = $(CHIBIOS)/os/common/startup/ARMCMx/compilers/GCC/ld
ALLXASMSRC += $(STARTUPASM)
ALLCSRC    += $(STARTUPSRC)
ALLINC     += $(STARTUPINC)

include $(CHIBIOS)/os/rt/rt.mk
include $(CHIBIOS)/os/common/ports/ARMv8-M-ML-ALT/compilers/GCC/mk/port.mk

LDSCRIPT = $(DEMO)/device/an547.ld

# the production handler and capture code, unchanged
CSRC = $(ALLCSRC) main.c
CPPSRC = $(ALLCPPSRC) $(HAL_DIR)/CrashCatcher.cpp
ASMSRC = $(ALLASMSRC)
ASMXSRC = $(ALLXASMSRC) $(HAL_DIR)/hwdef/common/CrashCatcher_armv7m_asm.S

INCDIR = $(CONFDIR) $(ALLINC) . shim $(HAL_DIR)

CWARN = -Wall -Wextra -Wundef -Wstrict-prototypes
CPPWARN = -Wall -Wextra -Wundef

PORT_DEFS = -DPORT_USE_FPU_FAST_SWITCHING=1 -DPORT_ENABLE_THREAD_PSPLIM=FALSE
UDEFS = $(PORT_DEFS)
UADEFS = $(PORT_DEFS)
UINCDIR =
ULIBDIR =

DADEFS += -DCRT0_FPDSCR_INIT=0x00040000

# faults.S loads the VPR: assembled with MVE
FAULTDIR := $(BUILDDIR)/faults
ULIBS = $(FAULTDIR)/faults.o

RULESPATH = $(CHIBIOS)/os/common/startup/ARMCMx/compilers/GCC/mk
include $(RULESPATH)/arm-none-eabi.mk
include $(RULESPATH)/rules.mk

$(BUILDDIR)/$(PROJECT).elf: $(FAULTDIR)/faults.o

$(FAULTDIR):
	mkdir -p $@

$(FAULTDIR)/faults.o: faults.S faults.h | $(FAULTDIR)
	$(CC) -c -mcpu=cortex-m55 -mthumb -mfloat-abi=hard -x assembler-with-cpp -I. $< -o $@

QEMU = qemu-system-arm
run: all
	$(QEMU) -M mps3-an547 -nographic \
	  -semihosting-config enable=on,target=native -kernel $(BUILDDIR)/$(PROJECT).elf
