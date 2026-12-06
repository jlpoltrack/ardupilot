##############################################################################
# Gyro FFT numeric test and per-step instruction counts on QEMU mps3-an547
# (Cortex-M55), on the ChibiOS AN547 demo's device files. See README.md.
#   make BUILDDIR=<dir> run
#

USE_OPT = -O2 -ggdb -fomit-frame-pointer -falign-functions=16
USE_COPT =
USE_CPPOPT = -fno-rtti
USE_LINK_GC = yes
USE_LDOPT =
USE_LTO = no
USE_VERBOSE_COMPILE = no
USE_SMART_BUILD = yes
USE_PROCESS_STACKSIZE = 0x800
USE_EXCEPTIONS_STACKSIZE = 0x800
USE_FPU = hard
USE_FPU_OPT = -mfloat-abi=$(USE_FPU)

# The test harness is built without MVE, like ArduPilot outside DSP_Helium.cpp.
PROJECT = fft
MCU  = cortex-m55+nomve

ARDUPILOT := ../..
CHIBIOS   := $(ARDUPILOT)/modules/ChibiOS
DEMO      := $(CHIBIOS)/demos/various/RT-ARMCM55-QEMU-AN547
CONFDIR   := $(DEMO)/cfg
BUILDDIR  ?= ./build
DEPDIR    ?= $(BUILDDIR)/.dep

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

CSRC = $(ALLCSRC) main.c
CPPSRC = $(ALLCPPSRC)
ASMSRC = $(ALLASMSRC)
ASMXSRC = $(ALLXASMSRC)

INCDIR = $(CONFDIR) $(ALLINC)

CWARN = -Wall -Wextra -Wundef -Wstrict-prototypes
CPPWARN = -Wall -Wextra -Wundef

UDEFS =
UADEFS =
UINCDIR =
ULIBDIR =

DADEFS += -DCRT0_FPDSCR_INIT=0x00040000

# The libraries under test, each with its own flags and headers:
#  helium_: AP_HAL_ChibiOS/DSP_Helium.cpp (MVE) on CMSIS-DSP v1.18.0, called
#           from helium_steps.cpp (no MVE, like DSP.cpp)
#  s56_, m7_: scalar_steps.c on CMSIS_5 5.6.0, with the library's symbols and
#           the object's references to them prefixed so the three can coexist
FFTDIR   := $(BUILDDIR)/fft
DSPLIBS  := $(ARDUPILOT)/libraries/AP_GyroFFT
CORE_INC := $(CHIBIOS)/os/common/ext/ARM/CMSIS-5.9/Core/Include
FFT_FLAGS := -O2 -mthumb -mfloat-abi=hard -ffunction-sections -fdata-sections \
             -Wall -Wextra -Werror -I. -I$(ARDUPILOT)/libraries/AP_HAL_ChibiOS
FFT_CXXFLAGS := $(FFT_FLAGS) -std=gnu++17 -fno-exceptions -fno-rtti
HELIUM_LIB := $(DSPLIBS)/CMSIS-DSP/lib/libarm_cortexM55lfdp_mve_math.a
S56_LIB    := $(DSPLIBS)/CMSIS_5/lib/libarm_cortexM55lfdp_nomve_math.a
M7_LIB     := $(DSPLIBS)/CMSIS_5/lib/libarm_cortexM7lfdp_math.a
FFT_OBJS := $(FFTDIR)/DSP_Helium.o $(FFTDIR)/helium_steps.o \
            $(FFTDIR)/helium_ref.o $(FFTDIR)/s56_steps.o $(FFTDIR)/m7_steps.o
FFT_LIBS := $(FFTDIR)/s56.a $(FFTDIR)/m7.a $(HELIUM_LIB)

ULIBS = $(FFT_OBJS) $(FFT_LIBS) -lm

RULESPATH = $(CHIBIOS)/os/common/startup/ARMCMx/compilers/GCC/mk
include $(RULESPATH)/arm-none-eabi.mk
include $(RULESPATH)/rules.mk

$(BUILDDIR)/$(PROJECT).elf: $(FFT_OBJS) $(FFT_LIBS)
.SECONDARY: $(FFTDIR)/s56.map $(FFTDIR)/m7.map

$(FFTDIR):
	mkdir -p $@

$(FFTDIR)/DSP_Helium.o: $(ARDUPILOT)/libraries/AP_HAL_ChibiOS/DSP_Helium.cpp hwdef.h | $(FFTDIR)
	$(CPPC) -c $(FFT_CXXFLAGS) -mcpu=cortex-m55 -I$(DSPLIBS)/CMSIS-DSP/include -I$(CORE_INC) $< -o $@

$(FFTDIR)/helium_steps.o: helium_steps.cpp fft_variants.h | $(FFTDIR)
	$(CPPC) -c $(FFT_CXXFLAGS) -mcpu=cortex-m55+nomve -DHAL_DSP_HELIUM=1 $< -o $@

$(FFTDIR)/helium_ref.o: helium_ref.c fft_variants.h | $(FFTDIR)
	$(CC) -c $(FFT_FLAGS) -mcpu=cortex-m55 -I$(DSPLIBS)/CMSIS-DSP/include -I$(CORE_INC) $< -o $@

# symbol map: every global the library defines -> <prefix><symbol>
$(FFTDIR)/%.map: | $(FFTDIR)
	$(TRGT)nm -g --defined-only $(if $(filter s56,$*),$(S56_LIB),$(M7_LIB)) | \
	  awk 'NF == 3 {print $$3 " $*_" $$3}' | sort -u > $@

$(FFTDIR)/%.a: $(FFTDIR)/%.map
	$(TRGT)objcopy --redefine-syms=$< $(if $(filter s56,$*),$(S56_LIB),$(M7_LIB)) $@

$(FFTDIR)/%_steps.o: scalar_steps.c fft_variants.h $(FFTDIR)/%.map | $(FFTDIR)
	$(CC) -c $(FFT_FLAGS) -mcpu=cortex-m55+nomve -I$(DSPLIBS)/CMSIS_5/include -I$(CORE_INC) \
	  -DVARIANT=$*_ $< -o $@.tmp
	$(TRGT)objcopy --redefine-syms=$(FFTDIR)/$*.map $@.tmp $@

# -icount shift=6: 64 ns of virtual time per instruction, 2.048 SysTick (32 MHz) ticks
QEMU = qemu-system-arm
run: all
	$(QEMU) -M mps3-an547 -nographic -icount shift=6 \
	  -semihosting-config enable=on,target=native -kernel $(BUILDDIR)/$(PROJECT).elf
