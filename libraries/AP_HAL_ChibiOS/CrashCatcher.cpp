/*
 * Copyright (C) 2018 Adam Green (https://github.com/adamgreen)
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 *
 * Adapted for ArduPilot.
 */

#include <AP_HAL/AP_HAL.h>

#if AP_CRASHDUMP_ENABLED

#include "CrashCatcher.h"

#include <string.h>

#define LR_PSP (1U << 2)
#define LR_FLOAT (1U << 4)
#define PSR_STACK_ALIGN (1U << 9)

static constexpr uintptr_t COPROCESSOR_ACCESS_CONTROL_REGISTER = 0xE000ED88U;
static constexpr uintptr_t FAULT_STATUS_REGISTERS = 0xE000ED28U;

alignas(8) uint32_t g_crashCatcherStack[CRASH_CATCHER_STACK_WORD_COUNT];

#if CRASH_CATCHER_ARMV8M
// EXC_RETURN bits and frame layouts: PM0273 Table 29, Figures 17 and 18
#define LR_DCRS (1U << 5)
#define LR_SECURE_STACK (1U << 6)
#define ADDITIONAL_STATE_WORDS 10U
#define ADDITIONAL_FP_WORDS 16U
static constexpr uintptr_t SECURE_FAULT_STATUS_REGISTERS = 0xE000EDE4U; // SFSR, SFAR
static constexpr uintptr_t FP_CONTEXT_REGISTERS = 0xE000EF34U; // FPCCR, FPCAR
static constexpr uintptr_t FPCCR_ADDRESS = 0xE000EF34U;
#define FPCCR_TS (1U << 26)

CrashCatcherArmv8mRegisters g_crashCatcherArmv8m;
#endif

struct CrashCatcherObject {
    const CrashCatcherExceptionRegisters *exception_registers;
    CrashCatcherStackedRegisters *stacked_registers;
#if CRASH_CATCHER_ARMV8M
    // R4-R11 at fault time: the handler's copy, or the frame's if DCRS stacked them
    const uint32_t *callee_registers;
    // S16-S31 stacked with the secure FP context (FPCCR.TS), else nullptr
    const uint32_t *upper_floats;
#endif
    uint32_t flags;
    CrashCatcherInfo info;
};

static_assert(sizeof(CrashCatcherExceptionRegisters) == 12U * sizeof(uint32_t),
              "CrashCatcher exception register layout changed");
static_assert(offsetof(CrashCatcherStackedRegisters, floats) == 8U * sizeof(uint32_t),
              "CrashCatcher stacked register layout changed");

static void *address_to_pointer(uint32_t address)
{
    return reinterpret_cast<void *>(static_cast<uintptr_t>(address));
}

static uint32_t exception_stack_address(const CrashCatcherExceptionRegisters *exception_registers)
{
    if ((exception_registers->exceptionLR & LR_PSP) != 0) {
        return exception_registers->psp;
    }
    return exception_registers->msp;
}

static CrashCatcherObject initialise(const CrashCatcherExceptionRegisters *exception_registers)
{
    CrashCatcherObject object {};
    object.exception_registers = exception_registers;
    object.info.sp = exception_stack_address(exception_registers);
#if CRASH_CATCHER_ARMV8M
    object.callee_registers = &exception_registers->r4;
    // the app runs Secure only, so the frame is on the Secure stack (EXC_RETURN.S = 1)
    const uint32_t exc_return = exception_registers->exceptionLR;
    const auto *v8m = reinterpret_cast<const CrashCatcherExceptionRegistersV8M *>(exception_registers);
    g_crashCatcherArmv8m = {};
    g_crashCatcherArmv8m.exceptionLR = exc_return;
    g_crashCatcherArmv8m.msplim = v8m->msplim;
    g_crashCatcherArmv8m.psplim = v8m->psplim;
    __asm__ volatile("mrs %0, control" : "=r"(g_crashCatcherArmv8m.handlerControl));
    if ((exc_return & LR_DCRS) == 0) {
        // integrity signature, reserved word and R4-R11 below the state context
        object.callee_registers = static_cast<const uint32_t *>(address_to_pointer(object.info.sp)) + 2U;
        object.info.sp += ADDITIONAL_STATE_WORDS * sizeof(uint32_t);
        g_crashCatcherArmv8m.flags |= CRASH_CATCHER_V8M_ADDITIONAL_STATE;
    }
#endif
    object.stacked_registers = static_cast<CrashCatcherStackedRegisters *>(address_to_pointer(object.info.sp));
    object.info.lr = object.stacked_registers->lr;

    // Cortex-M always stacks eight integer registers on exception entry.
    object.info.sp += 8U * sizeof(uint32_t);
    // An extended exception frame also contains S0-S15, FPSCR and a reserved word (VPR on ARMv8.1-M).
    if ((exception_registers->exceptionLR & LR_FLOAT) == 0) {
        object.info.sp += 18U * sizeof(uint32_t);
#if CRASH_CATCHER_ARMV8M
        const uint32_t fpccr = *reinterpret_cast<const volatile uint32_t *>(FPCCR_ADDRESS);
        if ((fpccr & FPCCR_TS) != 0 && (exc_return & LR_SECURE_STACK) != 0) {
            // Secure FP state with FPCCR.TS: S16-S31 follow VPR
            object.upper_floats = static_cast<const uint32_t *>(address_to_pointer(object.info.sp));
            object.info.sp += ADDITIONAL_FP_WORDS * sizeof(uint32_t);
            g_crashCatcherArmv8m.flags |= CRASH_CATCHER_V8M_SECURE_FP_CONTEXT;
        }
#endif
    }
    // xPSR records the alignment word inserted before the exception frame.
    if ((object.stacked_registers->psr & PSR_STACK_ALIGN) != 0) {
        object.info.sp |= 4U;
    }

    const volatile uint32_t *const cpacr =
        reinterpret_cast<const volatile uint32_t *>(COPROCESSOR_ACCESS_CONTROL_REGISTER);
    constexpr uint32_t CP10_CP11_ENABLED = 5U << 20;
    if ((*cpacr & CP10_CP11_ENABLED) == CP10_CP11_ENABLED) {
        object.flags |= CRASH_CATCHER_FLAGS_FLOATING_POINT;
    }

    const uint16_t *const instruction =
        static_cast<const uint16_t *>(address_to_pointer(object.stacked_registers->pc));
    object.info.isBKPT = ((*instruction & 0xFF00U) == 0xBE00U);
    return object;
}

static void dump_signature()
{
    static const uint8_t signature[] = {
        CRASH_CATCHER_SIGNATURE_BYTE0,
        CRASH_CATCHER_SIGNATURE_BYTE1,
        CRASH_CATCHER_VERSION_MAJOR,
        CRASH_CATCHER_VERSION_MINOR
    };
    CrashCatcher_DumpMemory(signature, CRASH_CATCHER_BYTE, sizeof(signature));
}

static void dump_core_registers(const CrashCatcherObject &object)
{
    CrashCatcher_DumpMemory(&object.stacked_registers->r0, CRASH_CATCHER_BYTE, 4U * sizeof(uint32_t));
#if CRASH_CATCHER_ARMV8M
    CrashCatcher_DumpMemory(object.callee_registers, CRASH_CATCHER_BYTE, 8U * sizeof(uint32_t));
#else
    CrashCatcher_DumpMemory(&object.exception_registers->r4, CRASH_CATCHER_BYTE, 8U * sizeof(uint32_t));
#endif
    CrashCatcher_DumpMemory(&object.stacked_registers->r12, CRASH_CATCHER_BYTE, sizeof(uint32_t));
    CrashCatcher_DumpMemory(&object.info.sp, CRASH_CATCHER_BYTE, sizeof(uint32_t));
    CrashCatcher_DumpMemory(&object.stacked_registers->lr, CRASH_CATCHER_BYTE, 3U * sizeof(uint32_t));
    CrashCatcher_DumpMemory(&object.exception_registers->msp, CRASH_CATCHER_BYTE, 3U * sizeof(uint32_t));
}

static void dump_floating_point_registers(const CrashCatcherObject &object)
{
    uint32_t registers[33];
    if ((object.exception_registers->exceptionLR & LR_FLOAT) == 0) {
        // Accessing S16-S31 first completes any pending lazy exception stacking.
        CrashCatcher_CopyUpperFloatingPointRegisters(&registers[16]);
        memcpy(&registers[0], &object.stacked_registers->floats, sizeof(object.stacked_registers->floats));
        registers[32] = object.stacked_registers->fpscr;
#if CRASH_CATCHER_ARMV8M
        // ARMv8.1-M stacks VPR in the reserved word (PM0273 Figure 18)
        g_crashCatcherArmv8m.vpr = object.stacked_registers->reserved;
        g_crashCatcherArmv8m.flags |= CRASH_CATCHER_V8M_VPR_VALID;
        if (object.upper_floats != nullptr) {
            memcpy(&registers[16], object.upper_floats, ADDITIONAL_FP_WORDS * sizeof(uint32_t));
        }
#endif
    } else {
        // no FP context was active: this creates one, FPSCR from FPDSCR and VPR cleared
        CrashCatcher_CopyAllFloatingPointRegisters(registers);
    }
    CrashCatcher_DumpMemory(registers, CRASH_CATCHER_BYTE, sizeof(registers));
}

static void dump_memory_regions(const CrashCatcherMemoryRegion *region)
{
    while (region != nullptr && region->startAddress != UINT32_MAX) {
        // The dump format stores only the start and end addresses, not elementSize.
        CrashCatcher_DumpMemory(region, CRASH_CATCHER_BYTE, 2U * sizeof(uint32_t));
        CrashCatcher_DumpMemory(address_to_pointer(region->startAddress), region->elementSize,
                                (region->endAddress - region->startAddress) / region->elementSize);
        region++;
    }
}

static void dump_fault_status_registers()
{
    const CrashCatcherMemoryRegion regions[] = {
        {
            static_cast<uint32_t>(FAULT_STATUS_REGISTERS),
            static_cast<uint32_t>(FAULT_STATUS_REGISTERS + 5U * sizeof(uint32_t)),
            CRASH_CATCHER_WORD
        },
#if CRASH_CATCHER_ARMV8M
        {
            static_cast<uint32_t>(SECURE_FAULT_STATUS_REGISTERS),
            static_cast<uint32_t>(SECURE_FAULT_STATUS_REGISTERS + 2U * sizeof(uint32_t)),
            CRASH_CATCHER_WORD
        },
        {
            static_cast<uint32_t>(FP_CONTEXT_REGISTERS),
            static_cast<uint32_t>(FP_CONTEXT_REGISTERS + 2U * sizeof(uint32_t)),
            CRASH_CATCHER_WORD
        },
        {
            uint32_t(reinterpret_cast<uintptr_t>(&g_crashCatcherArmv8m)),
            uint32_t(reinterpret_cast<uintptr_t>(&g_crashCatcherArmv8m) + sizeof(g_crashCatcherArmv8m)),
            CRASH_CATCHER_WORD
        },
#endif
        {UINT32_MAX, UINT32_MAX, CRASH_CATCHER_BYTE}
    };
    dump_memory_regions(regions);
}

void CrashCatcher_Entry(const CrashCatcherExceptionRegisters *exception_registers)
{
    CrashCatcherObject object = initialise(exception_registers);

    do {
        g_crashCatcherStack[0] = CRASH_CATCHER_STACK_SENTINEL;
        CrashCatcher_DumpStart(&object.info);
        dump_signature();
        CrashCatcher_DumpMemory(&object.flags, CRASH_CATCHER_BYTE, sizeof(object.flags));
        dump_core_registers(object);
        if ((object.flags & CRASH_CATCHER_FLAGS_FLOATING_POINT) != 0) {
            dump_floating_point_registers(object);
        }
        dump_memory_regions(CrashCatcher_GetMemoryRegions());
        dump_fault_status_registers();
        if (g_crashCatcherStack[0] != CRASH_CATCHER_STACK_SENTINEL) {
            static const uint8_t overflow_marker[] = {0xAC, 0xCE, 0x55, 0xED};
            CrashCatcher_DumpMemory(overflow_marker, CRASH_CATCHER_BYTE, sizeof(overflow_marker));
        }
    } while (CrashCatcher_DumpEnd() == CRASH_CATCHER_TRY_AGAIN);

    if (object.info.isBKPT) {
        object.stacked_registers->pc += 2U;
    }
}

#endif // AP_CRASHDUMP_ENABLED
