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
 *
 * Code by Andrew Tridgell and Siddharth Bharat Purohit
 */
#pragma once

#include <AP_HAL/AP_HAL.h>
#include "AP_HAL_ChibiOS_Namespace.h"
#include <AP_Common/Bitmask.h>
#include <AP_FlashStorage/AP_FlashStorage.h>
#include "hwdef/common/flash.h"
#include <AP_RAMTRON/AP_RAMTRON.h>

// AP_FlashStorage in two sectors of an external NOR at HAL_EXTFLASH_STORAGE_OFFSET (AP_FlashIface_MX25UM)
#ifndef HAL_WITH_EXTFLASH_STORAGE
#define HAL_WITH_EXTFLASH_STORAGE 0
#endif

#if HAL_WITH_EXTFLASH_STORAGE
#include <AP_FlashIface/AP_FlashIface_MX25UM.h>
// 64 KB blocks per sector: 1 holds even 32 KB of storage; more leave more records between erases
#ifndef HAL_EXTFLASH_STORAGE_SECTOR_BLOCKS
#define HAL_EXTFLASH_STORAGE_SECTOR_BLOCKS 1
#endif
#define CH_EXTFLASH_SECTOR_SIZE (HAL_EXTFLASH_STORAGE_SECTOR_BLOCKS * AP_FlashIface_MX25UM::BLOCK_SIZE)
#endif

#define CH_STORAGE_SIZE HAL_STORAGE_SIZE

#ifndef HAL_USE_EMPTY_STORAGE

// when using flash storage we use a small line size to make storage
// compact and minimise the number of erase cycles needed
#if HAL_WITH_EXTFLASH_STORAGE
#define CH_STORAGE_LINE_SHIFT 4
#elif defined(STORAGE_FLASH_PAGE)
#if defined(STM32H7XX)
#define CH_STORAGE_LINE_SHIFT 4
#else
#define CH_STORAGE_LINE_SHIFT 3
#endif
#elif defined(USE_POSIX) && !defined(HAL_WITH_RAMTRON)
#define CH_STORAGE_LINE_SHIFT 9
#else
#define CH_STORAGE_LINE_SHIFT 3
#endif

#define CH_STORAGE_LINE_SIZE (1<<CH_STORAGE_LINE_SHIFT)
#define CH_STORAGE_NUM_LINES (CH_STORAGE_SIZE/CH_STORAGE_LINE_SIZE)

static_assert(CH_STORAGE_SIZE % CH_STORAGE_LINE_SIZE == 0,
              "Storage is not multiple of line size");

/*
  on boards with 8k sector sizes we double up to treat pairs of sectors as one
 */
#ifndef AP_FLASH_STORAGE_DOUBLE_PAGE
#define AP_FLASH_STORAGE_DOUBLE_PAGE 0
#endif

#if HAL_WITH_EXTFLASH_STORAGE
#ifdef STORAGE_FLASH_PAGE
#error "HAL_WITH_EXTFLASH_STORAGE and STORAGE_FLASH_PAGE exclude each other"
#endif
#ifndef HAL_EXTFLASH_STORAGE_OFFSET
#error "HAL_WITH_EXTFLASH_STORAGE needs HAL_EXTFLASH_STORAGE_OFFSET, the NOR offset of the two storage sectors"
#endif
// 32-byte records at 32-byte offsets: whole 16-byte ECC chunks, each programmed once per erase
static_assert(AP_FLASHSTORAGE_TYPE == AP_FLASHSTORAGE_TYPE_H7, "external flash storage needs the H7 record type");
static_assert(HAL_EXTFLASH_STORAGE_SECTOR_BLOCKS >= 1 && HAL_EXTFLASH_STORAGE_SECTOR_BLOCKS <= 4, "1 to 4 blocks per sector");
static_assert(HAL_EXTFLASH_STORAGE_OFFSET % AP_FlashIface_MX25UM::BLOCK_SIZE == 0, "storage starts on a block");
static_assert(HAL_EXTFLASH_STORAGE_OFFSET <= AP_FlashIface_MX25UM::FLASH_SIZE - 2 * CH_EXTFLASH_SECTOR_SIZE,
              "storage sectors inside the flash");
// a sector holds the 96-byte header, one record and the reserve, which is the space for a full rewrite
static_assert(96 + (((HAL_STORAGE_SIZE + 29) / 30) + 1) * 32 <= CH_EXTFLASH_SECTOR_SIZE,
              "HAL_STORAGE_SIZE too large for the sector size");
#endif

class ChibiOS::Storage : public AP_HAL::Storage {
public:
    void init() override {}
    bool erase() override;
    void read_block(void *dst, uint16_t src, size_t n) override;
    void write_block(uint16_t dst, const void* src, size_t n) override;

    void _timer_tick(void) override;
    bool healthy(void) override;
    bool get_storage_ptr(void *&ptr, size_t &size) override;

private:
    enum class StorageBackend: uint8_t {
        None,
        FRAM,
        Flash,
        SDCard,
        ExtFlash,
    };
    // AP_FlashStorage backend of this build: internal flash pages or external NOR blocks
    static constexpr StorageBackend _flash_type = HAL_WITH_EXTFLASH_STORAGE ? StorageBackend::ExtFlash : StorageBackend::Flash;
    StorageBackend _initialisedType = StorageBackend::None;
    void _storage_create(void);
    void _storage_open(void);
    void _save_backup(void);
    void _mark_dirty(uint16_t loc, uint16_t length);
    uint8_t _buffer[CH_STORAGE_SIZE] __attribute__((aligned(4)));
    Bitmask<CH_STORAGE_NUM_LINES> _dirty_mask;
    HAL_Semaphore sem;
    uint8_t tmpline[CH_STORAGE_LINE_SIZE];

    bool _flash_write_data(uint8_t sector, uint32_t offset, const uint8_t *data, uint16_t length);
    bool _flash_read_data(uint8_t sector, uint32_t offset, uint8_t *data, uint16_t length);
    bool _flash_erase_sector(uint8_t sector);
    bool _flash_erase_ok(void);
    uint16_t _flash_page;
    bool _flash_failed;
    uint32_t _last_re_init_ms;
    uint32_t _last_empty_ms;

#if HAL_WITH_EXTFLASH_STORAGE
    // re-initialisations after write failures this boot; _flash_failed stops writes past the limit
    uint8_t _extflash_re_inits;
    AP_FlashIface_MX25UM _extflash;
    bool _extflash_addr(uint8_t sector, uint32_t offset, uint32_t length, uint32_t &addr) const;
    bool _extflash_program(uint32_t addr, const uint8_t *data, uint16_t length);
    bool _extflash_erase(uint8_t sector);
#endif

#if defined(STORAGE_FLASH_PAGE) || HAL_WITH_EXTFLASH_STORAGE
    AP_FlashStorage _flash{_buffer,
#if HAL_WITH_EXTFLASH_STORAGE
            CH_EXTFLASH_SECTOR_SIZE,
#elif AP_FLASH_STORAGE_DOUBLE_PAGE
            stm32_flash_getpagesize(STORAGE_FLASH_PAGE)*2,
#else
            stm32_flash_getpagesize(STORAGE_FLASH_PAGE),
#endif
            FUNCTOR_BIND_MEMBER(&Storage::_flash_write_data, bool, uint8_t, uint32_t, const uint8_t *, uint16_t),
            FUNCTOR_BIND_MEMBER(&Storage::_flash_read_data, bool, uint8_t, uint32_t, uint8_t *, uint16_t),
            FUNCTOR_BIND_MEMBER(&Storage::_flash_erase_sector, bool, uint8_t),
            FUNCTOR_BIND_MEMBER(&Storage::_flash_erase_ok, bool)};
#endif

    void _flash_load(void);
    bool _flash_write(uint16_t line);

#if HAL_WITH_RAMTRON
    AP_RAMTRON fram;
#endif
#ifdef USE_POSIX
    int log_fd;
#endif
};

#endif // HAL_USE_EMPTY_STORAGE
