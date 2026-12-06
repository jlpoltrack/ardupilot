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
  Macronix MX25UM51245G (64 MB octal NOR) in 1-line SPI, fixed parameters, no SFDP:
  4-byte address commands, 256 B pages, 64 KB blocks as sectors, 4 KB smallest erase.

  Never switched to octal, configuration register 2 only read: it holds OTP boot-mode bits.
  ECC covers 16-byte chunks: program each aligned chunk once per erase (datasheet 12-1).
*/
#pragma once

#include "AP_FlashIface_Abstract.h"

class AP_FlashIface_MX25UM : public AP_FlashIface
{
public:
    // reset the flash and check its ID; the hwdef device is named "mx25um"
    bool init() override;

    bool read(uint32_t offset, uint8_t *data, uint32_t size) override;

    uint32_t get_page_size() const override
    {
        return PAGE_SIZE;
    }

    uint32_t get_page_count() const override
    {
        return FLASH_SIZE / PAGE_SIZE;
    }

    // programs complete before returning (WIP polled, P_FAIL checked), delay_us is 0
    bool start_program_page(uint32_t page, const uint8_t *data, uint32_t &delay_us, uint32_t &timeout_us) override;

    bool start_program_offset(uint32_t offset, const uint8_t* data, uint32_t size, uint32_t &programming,
                              uint32_t &delay_us, uint32_t &timeout_us) override;

    // chip erase would also wipe the boot loader: not supported
    bool start_mass_erase(uint32_t &delay_ms, uint32_t &timeout_ms) override;

    uint32_t get_sector_size() const override
    {
        return BLOCK_SIZE;
    }

    uint32_t get_sector_count() const override
    {
        return FLASH_SIZE / BLOCK_SIZE;
    }

    uint32_t min_erase_size() const override
    {
        return SECTOR_4K_SIZE;
    }

    // erases run in the background: poll is_device_busy(), then check last_erase_failed()
    bool start_sector_erase(uint32_t sector, uint32_t &delay_ms, uint32_t &timeout_ms) override;

    bool start_erase_offset(uint32_t offset, uint32_t size, uint32_t &erasing,
                            uint32_t &delay_ms, uint32_t &timeout_ms) override;

    // as above for a second user of the flash (crash dumps): E_FAIL goes to failed, which
    // must outlive the erase, and leaves last_erase_failed() alone
    bool start_erase_offset(uint32_t offset, uint32_t size, uint32_t &erasing, bool &failed);

    // false also if the last erase reported E_FAIL
    bool verify_sector_erase(uint32_t sector) override;

    bool is_device_busy() override;

    // no memory-mapped mode: the boot loader copies the firmware to RAM
    bool start_xip_mode(void** addr) override
    {
        return false;
    }

    bool stop_xip_mode() override
    {
        return false;
    }

    // true if E_FAIL was set when the last start_erase_offset/start_sector_erase erase finished
    bool last_erase_failed() const
    {
        return _erase_failed;
    }

    // read a configuration register 2 byte (RDCR2), e.g. 0x40000000 holds DEFSOPI#/DEFDOPI#
    bool read_cr2(uint32_t address, uint8_t &value);

    // program within one page from a fault handler: polled transfers, no bus lock or sleeping.
    // For crash dumps; the interface stays in this mode until reset.
    bool fault_program(uint32_t offset, const uint8_t *data, uint32_t size);

    static constexpr uint32_t FLASH_SIZE = 64UL * 1024 * 1024;
    static constexpr uint32_t PAGE_SIZE = 256;
    static constexpr uint32_t SECTOR_4K_SIZE = 4096;
    static constexpr uint32_t BLOCK_SIZE = 65536;

private:
    bool command(uint8_t ins);
    bool command_addr(uint8_t ins, uint32_t address);
    bool read_reg(uint8_t ins, uint8_t &value);
    bool read_id(uint8_t id[3]);
    bool write_enable();
    bool check_busy(bool &busy);
    bool wait_ready(uint32_t timeout_us, uint32_t poll_us);
    void sleep_us(uint32_t us);
    bool transfer(const uint8_t *send, uint32_t send_len, uint8_t *recv, uint32_t recv_len);
    bool program_unlocked(uint32_t offset, const uint8_t *data, uint32_t size);
    bool start_erase(uint32_t offset, uint32_t size, uint32_t &erasing,
                     uint32_t &delay_ms, uint32_t &timeout_ms, bool &failed);

    AP_HAL::OwnPtr<AP_HAL::WSPIDevice> _dev;
    bool _erase_pending;
    bool _erase_failed;
    bool *_erase_result;    // where the pending erase's E_FAIL goes
    bool _fault_mode;
};
