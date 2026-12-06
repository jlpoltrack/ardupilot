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

/*
  Crash dumps in the external NOR (AP_FlashIface_MX25UM), for MCUs without
  internal flash (STM32N6). The region, HAL_CRASHDUMP_NOR_OFFSET and
  HAL_CRASHDUMP_NOR_SIZE, is erased ahead of time while disarmed, so a
  fault only programs pages.

  Layout: page 0 holds the header, dump data starts at page 1. The NOR's
  ECC covers 16-byte chunks that may be programmed once per erase (MX25UM
  datasheet 12-1): data goes out in whole pages, padded with 0xFF, and the
  header page in two separate chunks (dump size, then "seen").

  A dump is kept for the boot after the crash (@SYS/crash_dump.bin, copied
  to the log folder by AP_Logger) and erased at the boot after that.
 */

#include <AP_HAL/AP_HAL.h>

#if AP_CRASHDUMP_ENABLED && defined(AP_CRASHDUMP_NOR_ENABLED) && AP_CRASHDUMP_NOR_ENABLED

#include <string.h>
#include "CrashDump.h"
#include <AP_FlashIface/AP_FlashIface_MX25UM.h>
#include "hwdef/common/watchdog.h"

extern const AP_HAL::HAL& hal;

static constexpr uint32_t PAGE = AP_FlashIface_MX25UM::PAGE_SIZE;
static constexpr uint32_t BLOCK = AP_FlashIface_MX25UM::BLOCK_SIZE;
static constexpr uint32_t BASE = HAL_CRASHDUMP_NOR_OFFSET;
static constexpr uint32_t SIZE = HAL_CRASHDUMP_NOR_SIZE;
static constexpr uint32_t CHECK_SIZE = 4096;
static constexpr uint32_t DUMP_MAGIC = 0x504D4443; // "CDMP"
static constexpr uint32_t SEEN_MAGIC = 0x4E454553; // "SEEN"

static_assert(BASE % BLOCK == 0 && SIZE % BLOCK == 0 && SIZE > 0, "whole 64 KB blocks");
static_assert(BASE + SIZE <= AP_FlashIface_MX25UM::FLASH_SIZE, "inside the NOR");

// the RAM the dump covers: every region once, as the SD backend
static constexpr CrashCatcherMemoryRegion dump_regions[] = {
    HAL_CC_MEMORY_REGIONS,
    {0xFFFFFFFF, 0xFFFFFFFF, CRASH_CATCHER_BYTE}
};

static constexpr uint32_t regions_bytes(uint32_t i = 0)
{
    return dump_regions[i].startAddress == 0xFFFFFFFF ? 0 :
           (dump_regions[i].endAddress - dump_regions[i].startAddress) + regions_bytes(i + 1);
}
// registers, region headers and fault status come to well under 1 KB
static_assert(regions_bytes() + 1024 <= SIZE - PAGE, "HAL_CRASHDUMP_NOR_SIZE too small for the RAM regions");

struct PACKED dump_header {
    uint32_t magic;
    uint32_t size;
    uint32_t magic_inv;
    uint32_t size_inv;
};
static_assert(sizeof(dump_header) == 16, "one ECC chunk");

enum class NorState : uint8_t {
    UNKNOWN,
    CHECKING,
    ERASING,
    READY,
    HAS_DUMP,
    FAILED,
};

static AP_FlashIface_MX25UM *nor;
static volatile NorState state;
static uint32_t check_offset;
static uint32_t found_size;

// fault handler state
static uint8_t page_buffer[PAGE];
static uint32_t buffer_len;
static uint32_t write_offset;
static bool write_failed;

void crashdump_nor_attach(AP_FlashIface_MX25UM *flash)
{
    nor = flash;
}

static bool all_erased(const uint8_t *data, uint32_t len)
{
    for (uint32_t i = 0; i < len; i++) {
        if (data[i] != 0xFF) {
            return false;
        }
    }
    return true;
}

// read the header: a complete dump, and whether a boot has seen it already
static void check_header(void)
{
    uint8_t buf[32];
    if (!nor->read(BASE, buf, sizeof(buf))) {
        state = NorState::FAILED;
        return;
    }
    dump_header h;
    memcpy(&h, buf, sizeof(h));
    const bool valid = h.magic == DUMP_MAGIC && h.magic_inv == ~DUMP_MAGIC &&
                       h.size == ~h.size_inv && h.size > 0 && h.size <= SIZE - PAGE;
    if (valid && all_erased(&buf[16], 16)) {
        // the boot after the crash: keep it, and mark it for erasing at the next boot
        const uint32_t seen[4] { SEEN_MAGIC, SEEN_MAGIC, SEEN_MAGIC, SEEN_MAGIC };
        uint32_t programming, delay_us, timeout_us;
        found_size = h.size;
        state = NorState::HAS_DUMP;
        if (!nor->start_program_offset(BASE + 16, (const uint8_t *)seen, sizeof(seen),
                                       programming, delay_us, timeout_us)) {
            DEV_PRINTF("CrashDump: NOR seen mark failed\n");
        }
        return;
    }
    check_offset = 0;
    state = NorState::CHECKING;
}

void crashdump_nor_update(void)
{
    if (nor == nullptr || hal.util->get_soft_armed()) {
        return;
    }
    switch (state) {
    case NorState::UNKNOWN:
        check_header();
        break;

    case NorState::CHECKING: {
        static uint8_t buf[CHECK_SIZE];
        if (!nor->read(BASE + check_offset, buf, sizeof(buf))) {
            state = NorState::FAILED;
            break;
        }
        if (!all_erased(buf, sizeof(buf))) {
            // erase the whole block, then check it again
            check_offset -= check_offset % BLOCK;
            uint32_t erasing, delay_ms, timeout_ms;
            if (!nor->start_erase_offset(BASE + check_offset, BLOCK, erasing, delay_ms, timeout_ms)) {
                state = NorState::FAILED;
                break;
            }
            state = NorState::ERASING;
            break;
        }
        check_offset += sizeof(buf);
        if (check_offset >= SIZE) {
            state = NorState::READY;
        }
        break;
    }

    case NorState::ERASING:
        if (nor->is_device_busy()) {
            break;
        }
        state = nor->last_erase_failed() ? NorState::FAILED : NorState::CHECKING;
        break;

    case NorState::READY:
    case NorState::HAS_DUMP:
    case NorState::FAILED:
        break;
    }
}

uint32_t crashdump_nor_dump_size(void)
{
    return state == NorState::HAS_DUMP ? found_size : 0;
}

bool crashdump_nor_read(uint32_t offset, uint8_t *data, uint32_t size)
{
    if (state != NorState::HAS_DUMP || offset > found_size || size > found_size - offset) {
        return false;
    }
    return nor->read(BASE + PAGE + offset, data, size);
}

/*
  fault handler context from here: no OS calls, the NOR is driven by polling
 */
bool crashdump_nor_start(void)
{
    if (nor == nullptr || state != NorState::READY) {
        // not erased yet, or holding the previous dump
        return false;
    }
    buffer_len = 0;
    write_offset = PAGE;
    write_failed = false;
    return true;
}

const CrashCatcherMemoryRegion *crashdump_nor_memory_regions(void)
{
    return dump_regions;
}

static void flush_page(void)
{
    if (buffer_len == 0 || write_failed) {
        return;
    }
    memset(&page_buffer[buffer_len], 0xFF, PAGE - buffer_len);
    stm32_watchdog_pat();
    if (!nor->fault_program(BASE + write_offset, page_buffer, PAGE)) {
        write_failed = true;
        return;
    }
    write_offset += PAGE;
    buffer_len = 0;
}

static void put_byte(uint8_t b)
{
    if (write_offset >= SIZE) {
        // full: the dump is cut here
        return;
    }
    page_buffer[buffer_len++] = b;
    if (buffer_len == PAGE) {
        flush_page();
    }
}

void crashdump_nor_write(const void *memory, CrashCatcherElementSizes element_size, size_t element_count)
{
    for (size_t i = 0; i < element_count && !write_failed; i++) {
        uint32_t v;
        switch (element_size) {
        case CRASH_CATCHER_WORD:
            v = static_cast<const volatile uint32_t *>(memory)[i];
            break;
        case CRASH_CATCHER_HALFWORD:
            v = static_cast<const volatile uint16_t *>(memory)[i];
            break;
        default:
            v = static_cast<const volatile uint8_t *>(memory)[i];
            break;
        }
        for (uint8_t b = 0; b < uint8_t(element_size); b++) {
            put_byte(uint8_t(v >> (8U * b)));
        }
    }
}

void crashdump_nor_end(void)
{
    const uint32_t size = (write_offset - PAGE) + buffer_len;
    flush_page();
    if (write_failed || size == 0) {
        return;
    }
    const dump_header h { DUMP_MAGIC, size, ~DUMP_MAGIC, ~size };
    stm32_watchdog_pat();
    (void)nor->fault_program(BASE, reinterpret_cast<const uint8_t *>(&h), sizeof(h));
}

#endif // AP_CRASHDUMP_ENABLED && AP_CRASHDUMP_NOR_ENABLED
