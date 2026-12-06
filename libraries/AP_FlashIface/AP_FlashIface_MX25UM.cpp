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
  Macronix MX25UM51245G in 1-line SPI, commands and timings from the
  datasheet v1.6 (PM2183): tables 6 to 9, 14, 15, 20 and 24.
*/

#include <AP_HAL/AP_HAL.h>
#include "AP_FlashIface_MX25UM.h"
#include <AP_Math/AP_Math.h>
#ifdef HAL_BOOTLOADER_BUILD
#include <AP_HAL_ChibiOS/WSPIDevice.h>
#include "../../Tools/AP_Bootloader/support.h"
#else
extern const AP_HAL::HAL& hal;
#endif

// fault_program() needs the ChibiOS XSPI polled transfer
#if CONFIG_HAL_BOARD == HAL_BOARD_CHIBIOS && HAL_USE_XSPI && !defined(HAL_BOOTLOADER_BUILD)
#include <AP_HAL_ChibiOS/WSPIDevice.h>
#include <AP_HAL_ChibiOS/hwdef/common/watchdog.h>
#define MX25UM_FAULT_PROGRAM 1
#else
#define MX25UM_FAULT_PROGRAM 0
#endif

// 1-line SPI commands, 4-byte address variants
#define CMD_WREN            0x06
#define CMD_WRDI            0x04
#define CMD_RDID            0x9F
#define CMD_RDSR            0x05
#define CMD_RDSCUR          0x2B
#define CMD_RDCR2           0x71
#define CMD_READ4B          0x13
#define CMD_PP4B            0x12
#define CMD_SE4B            0x21
#define CMD_BE4B            0xDC
#define CMD_RSTEN           0x66
#define CMD_RST             0x99

#define SR_WIP              (1U << 0)
#define SR_WEL              (1U << 1)
#define SCUR_P_FAIL         (1U << 5)
#define SCUR_E_FAIL         (1U << 6)
#define SCUR_WPSEL          (1U << 7)

static const uint8_t expected_id[3] { 0xC2, 0x80, 0x3A };

// typical and maximum times, the timeouts are twice the maximum
#define PROGRAM_TIMEOUT_US          1500U
#define SECTOR_ERASE_DELAY_MS       25U
#define SECTOR_ERASE_TIMEOUT_MS     800U
#define BLOCK_ERASE_DELAY_MS        220U
#define BLOCK_ERASE_TIMEOUT_MS      4000U
// reset recovery: 40us when idle, up to 100ms if a chip erase was interrupted
#define RESET_RECOVERY_US           40U
#define RESET_TIMEOUT_US            100000U

// bytes per read command
#define MAX_READ_SIZE               4096U

#ifdef HAL_BOOTLOADER_BUILD
#define Msg_Print(fmt, args ...)  do { uprintf("MX25UM: " fmt "\n", ## args); } while (0)
#define LOCK_BUS()
static ChibiOS::WSPIDeviceManager wspi;
#else
#define Msg_Print(fmt, args ...)  do { hal.console->printf("MX25UM: " fmt "\n", ## args); } while (0)
#define LOCK_BUS() WITH_SEMAPHORE(_dev->get_semaphore())
#endif

void AP_FlashIface_MX25UM::sleep_us(uint32_t us)
{
#ifdef HAL_BOOTLOADER_BUILD
    chThdSleepMicroseconds(us);
#else
    hal.scheduler->delay_microseconds(us);
#endif
}

bool AP_FlashIface_MX25UM::init()
{
#ifdef HAL_BOOTLOADER_BUILD
    _dev = wspi.get_device("mx25um");
#else
    _dev = hal.wspi->get_device("mx25um");
#endif
    if (!_dev) {
        Msg_Print("no mx25um WSPI device");
        return false;
    }
    LOCK_BUS();
    _erase_pending = false;
    _erase_failed = false;
    _erase_result = &_erase_failed;
    _fault_mode = false;

    // software reset: back to a known state, aborting any program or erase a reset left running
    if (!command(CMD_RSTEN) || !command(CMD_RST)) {
        return false;
    }
    sleep_us(RESET_RECOVERY_US);

    const uint32_t start_us = AP_HAL::micros();
    uint8_t id[3] {};
    while (true) {
        bool busy;
        if (read_id(id) && memcmp(id, expected_id, sizeof(id)) == 0 && check_busy(busy) && !busy) {
            break;
        }
        if (AP_HAL::micros() - start_us > RESET_TIMEOUT_US) {
            Msg_Print("ID %02x %02x %02x, expected c2 80 3a", id[0], id[1], id[2]);
            return false;
        }
        sleep_us(1000);
    }

    uint8_t scur;
    if (read_reg(CMD_RDSCUR, scur) && (scur & SCUR_WPSEL)) {
        // individual block protection (OTP): program and erase may be refused, reported by P_FAIL/E_FAIL
        Msg_Print("WPSEL set");
    }
    return true;
}

bool AP_FlashIface_MX25UM::transfer(const uint8_t *send, uint32_t send_len, uint8_t *recv, uint32_t recv_len)
{
#if MX25UM_FAULT_PROGRAM
    if (_fault_mode) {
        return static_cast<ChibiOS::WSPIDevice *>(_dev.get())->transfer_polled(send, send_len, recv, recv_len);
    }
#endif
    return _dev->transfer(send, send_len, recv, recv_len);
}

// instruction only
bool AP_FlashIface_MX25UM::command(uint8_t ins)
{
    AP_HAL::WSPIDevice::CommandHeader cmd;
    cmd.cmd = ins;
    cmd.cfg = AP_HAL::WSPI::CFG_CMD_MODE_ONE_LINE;
    cmd.addr = 0;
    cmd.alt = 0;
    cmd.dummy = 0;
    _dev->set_cmd_header(cmd);
    return transfer(nullptr, 0, nullptr, 0);
}

// instruction and 4-byte address, no data
bool AP_FlashIface_MX25UM::command_addr(uint8_t ins, uint32_t address)
{
    AP_HAL::WSPIDevice::CommandHeader cmd;
    cmd.cmd = ins;
    cmd.cfg = AP_HAL::WSPI::CFG_CMD_MODE_ONE_LINE |
              AP_HAL::WSPI::CFG_ADDR_MODE_ONE_LINE |
              AP_HAL::WSPI::CFG_ADDR_SIZE_32;
    cmd.addr = address;
    cmd.alt = 0;
    cmd.dummy = 0;
    _dev->set_cmd_header(cmd);
    return transfer(nullptr, 0, nullptr, 0);
}

bool AP_FlashIface_MX25UM::read_reg(uint8_t ins, uint8_t &value)
{
    AP_HAL::WSPIDevice::CommandHeader cmd;
    cmd.cmd = ins;
    cmd.cfg = AP_HAL::WSPI::CFG_CMD_MODE_ONE_LINE |
              AP_HAL::WSPI::CFG_DATA_MODE_ONE_LINE;
    cmd.addr = 0;
    cmd.alt = 0;
    cmd.dummy = 0;
    _dev->set_cmd_header(cmd);
    return transfer(nullptr, 0, &value, 1);
}

bool AP_FlashIface_MX25UM::read_id(uint8_t id[3])
{
    AP_HAL::WSPIDevice::CommandHeader cmd;
    cmd.cmd = CMD_RDID;
    cmd.cfg = AP_HAL::WSPI::CFG_CMD_MODE_ONE_LINE |
              AP_HAL::WSPI::CFG_DATA_MODE_ONE_LINE;
    cmd.addr = 0;
    cmd.alt = 0;
    cmd.dummy = 0;
    _dev->set_cmd_header(cmd);
    return transfer(nullptr, 0, id, 3);
}

// WREN, then confirm WEL: program and erase are ignored without it
bool AP_FlashIface_MX25UM::write_enable()
{
    uint8_t sr;
    return command(CMD_WREN) && read_reg(CMD_RDSR, sr) && (sr & SR_WEL);
}

// read WIP; when a pending erase has finished, record its E_FAIL for whoever started it
bool AP_FlashIface_MX25UM::check_busy(bool &busy)
{
    uint8_t sr;
    if (!read_reg(CMD_RDSR, sr)) {
        return false;
    }
    busy = (sr & SR_WIP) != 0;
    if (!busy && _erase_pending) {
        uint8_t scur;
        if (!read_reg(CMD_RDSCUR, scur)) {
            return false;
        }
        *_erase_result = (scur & SCUR_E_FAIL) != 0;
        _erase_pending = false;
    }
    return true;
}

bool AP_FlashIface_MX25UM::wait_ready(uint32_t timeout_us, uint32_t poll_us)
{
#if MX25UM_FAULT_PROGRAM
    if (_fault_mode) {
        // no OS clock in a fault handler: CPU cycles (CYCCNT, started by ChibiOS port_init).
        // Pat the watchdog: a storage block erase may still run for up to 2 s.
        const uint64_t limit = uint64_t(timeout_us) * (STM32_SYS_CK / 1000000U);
        uint64_t elapsed = 0;
        uint32_t last = DWT->CYCCNT;
        while (true) {
            stm32_watchdog_pat();
            bool busy;
            if (!check_busy(busy)) {
                return false;
            }
            if (!busy) {
                return true;
            }
            const uint32_t now = DWT->CYCCNT;
            elapsed += now - last;
            last = now;
            if (elapsed > limit) {
                return false;
            }
        }
    }
#endif
    const uint32_t start_us = AP_HAL::micros();
    while (true) {
        bool busy;
        if (!check_busy(busy)) {
            return false;
        }
        if (!busy) {
            return true;
        }
        if (AP_HAL::micros() - start_us > timeout_us) {
            return false;
        }
        sleep_us(poll_us);
    }
}

bool AP_FlashIface_MX25UM::read(uint32_t offset, uint8_t *data, uint32_t size)
{
    if (!_dev || offset >= FLASH_SIZE || size > FLASH_SIZE - offset) {
        return false;
    }
    LOCK_BUS();
    // reads are rejected while a program or erase runs
    if (!wait_ready(BLOCK_ERASE_TIMEOUT_MS * 1000U, 1000)) {
        return false;
    }
    while (size > 0) {
        const uint32_t n = MIN(size, MAX_READ_SIZE);
        AP_HAL::WSPIDevice::CommandHeader cmd;
        cmd.cmd = CMD_READ4B;
        cmd.cfg = AP_HAL::WSPI::CFG_CMD_MODE_ONE_LINE |
                  AP_HAL::WSPI::CFG_ADDR_MODE_ONE_LINE |
                  AP_HAL::WSPI::CFG_ADDR_SIZE_32 |
                  AP_HAL::WSPI::CFG_DATA_MODE_ONE_LINE;
        cmd.addr = offset;
        cmd.alt = 0;
        cmd.dummy = 0;
        _dev->set_cmd_header(cmd);
        if (!transfer(nullptr, 0, data, n)) {
            return false;
        }
        offset += n;
        data += n;
        size -= n;
    }
    return true;
}

bool AP_FlashIface_MX25UM::read_cr2(uint32_t address, uint8_t &value)
{
    if (!_dev) {
        return false;
    }
    LOCK_BUS();
    if (!wait_ready(BLOCK_ERASE_TIMEOUT_MS * 1000U, 1000)) {
        return false;
    }
    AP_HAL::WSPIDevice::CommandHeader cmd;
    cmd.cmd = CMD_RDCR2;
    cmd.cfg = AP_HAL::WSPI::CFG_CMD_MODE_ONE_LINE |
              AP_HAL::WSPI::CFG_ADDR_MODE_ONE_LINE |
              AP_HAL::WSPI::CFG_ADDR_SIZE_32 |
              AP_HAL::WSPI::CFG_DATA_MODE_ONE_LINE;
    cmd.addr = address;
    cmd.alt = 0;
    cmd.dummy = 0;
    _dev->set_cmd_header(cmd);
    return transfer(nullptr, 0, &value, 1);
}

bool AP_FlashIface_MX25UM::start_program_page(uint32_t page, const uint8_t *data,
                                              uint32_t &delay_us, uint32_t &timeout_us)
{
    if (page >= get_page_count()) {
        return false;
    }
    uint32_t programming;
    return start_program_offset(page * PAGE_SIZE, data, PAGE_SIZE, programming, delay_us, timeout_us) &&
           programming == PAGE_SIZE;
}

bool AP_FlashIface_MX25UM::start_program_offset(uint32_t offset, const uint8_t* data, uint32_t size,
                                                uint32_t &programming, uint32_t &delay_us, uint32_t &timeout_us)
{
    programming = 0;
    if (!_dev || size == 0 || offset >= FLASH_SIZE) {
        return false;
    }
    // at most to the end of the page: the address wraps within the page
    size = MIN(size, PAGE_SIZE - (offset % PAGE_SIZE));

    LOCK_BUS();
    if (!program_unlocked(offset, data, size)) {
        return false;
    }
    programming = size;
    delay_us = 0;
    timeout_us = PROGRAM_TIMEOUT_US;
    return true;
}

bool AP_FlashIface_MX25UM::fault_program(uint32_t offset, const uint8_t *data, uint32_t size)
{
#if MX25UM_FAULT_PROGRAM
    if (!_dev || size == 0 || offset >= FLASH_SIZE || size > PAGE_SIZE - (offset % PAGE_SIZE)) {
        return false;
    }
    _fault_mode = true;
    return program_unlocked(offset, data, size);
#else
    return false;
#endif
}

// page program within one page, with the bus held (or from a fault handler)
bool AP_FlashIface_MX25UM::program_unlocked(uint32_t offset, const uint8_t *data, uint32_t size)
{
    if (!wait_ready(BLOCK_ERASE_TIMEOUT_MS * 1000U, 1000) || !write_enable()) {
        return false;
    }
    AP_HAL::WSPIDevice::CommandHeader cmd;
    cmd.cmd = CMD_PP4B;
    cmd.cfg = AP_HAL::WSPI::CFG_CMD_MODE_ONE_LINE |
              AP_HAL::WSPI::CFG_ADDR_MODE_ONE_LINE |
              AP_HAL::WSPI::CFG_ADDR_SIZE_32 |
              AP_HAL::WSPI::CFG_DATA_MODE_ONE_LINE;
    cmd.addr = offset;
    cmd.alt = 0;
    cmd.dummy = 0;
    _dev->set_cmd_header(cmd);
    if (!transfer(data, size, nullptr, 0)) {
        command(CMD_WRDI);
        return false;
    }
    // the flash ignores a refused program silently, only P_FAIL tells
    uint8_t scur;
    return wait_ready(PROGRAM_TIMEOUT_US, 20) && read_reg(CMD_RDSCUR, scur) && !(scur & SCUR_P_FAIL);
}

bool AP_FlashIface_MX25UM::start_mass_erase(uint32_t &delay_ms, uint32_t &timeout_ms)
{
    return false;
}

bool AP_FlashIface_MX25UM::start_sector_erase(uint32_t sector, uint32_t &delay_ms, uint32_t &timeout_ms)
{
    if (sector >= get_sector_count()) {
        return false;
    }
    uint32_t erasing;
    return start_erase_offset(sector * BLOCK_SIZE, BLOCK_SIZE, erasing, delay_ms, timeout_ms) &&
           erasing == BLOCK_SIZE;
}

bool AP_FlashIface_MX25UM::start_erase_offset(uint32_t offset, uint32_t size, uint32_t &erasing,
                                              uint32_t &delay_ms, uint32_t &timeout_ms)
{
    return start_erase(offset, size, erasing, delay_ms, timeout_ms, _erase_failed);
}

bool AP_FlashIface_MX25UM::start_erase_offset(uint32_t offset, uint32_t size, uint32_t &erasing, bool &failed)
{
    uint32_t delay_ms, timeout_ms;
    return start_erase(offset, size, erasing, delay_ms, timeout_ms, failed);
}

bool AP_FlashIface_MX25UM::start_erase(uint32_t offset, uint32_t size, uint32_t &erasing,
                                       uint32_t &delay_ms, uint32_t &timeout_ms, bool &failed)
{
    erasing = 0;
    if (!_dev || offset >= FLASH_SIZE) {
        return false;
    }
    uint8_t ins;
    uint32_t len;
    if ((offset % BLOCK_SIZE) == 0 && size >= BLOCK_SIZE) {
        ins = CMD_BE4B;
        len = BLOCK_SIZE;
        delay_ms = BLOCK_ERASE_DELAY_MS;
        timeout_ms = BLOCK_ERASE_TIMEOUT_MS;
    } else if ((offset % SECTOR_4K_SIZE) == 0 && size >= SECTOR_4K_SIZE) {
        ins = CMD_SE4B;
        len = SECTOR_4K_SIZE;
        delay_ms = SECTOR_ERASE_DELAY_MS;
        timeout_ms = SECTOR_ERASE_TIMEOUT_MS;
    } else {
        return false;
    }

    LOCK_BUS();
    if (!wait_ready(BLOCK_ERASE_TIMEOUT_MS * 1000U, 1000) || !write_enable()) {
        return false;
    }
    if (!command_addr(ins, offset)) {
        command(CMD_WRDI);
        return false;
    }
    _erase_pending = true;
    _erase_result = &failed;
    failed = false;
    erasing = len;
    return true;
}

bool AP_FlashIface_MX25UM::verify_sector_erase(uint32_t sector)
{
    if (!_dev || sector >= get_sector_count()) {
        return false;
    }
    LOCK_BUS();
    if (!wait_ready(BLOCK_ERASE_TIMEOUT_MS * 1000U, 1000) || _erase_failed) {
        return false;
    }
    uint8_t buf[256];
    for (uint32_t offset = sector * BLOCK_SIZE; offset < (sector + 1) * BLOCK_SIZE; offset += sizeof(buf)) {
        if (!read(offset, buf, sizeof(buf))) {
            return false;
        }
        for (uint16_t i = 0; i < sizeof(buf); i++) {
            if (buf[i] != 0xFF) {
                return false;
            }
        }
    }
    return true;
}

bool AP_FlashIface_MX25UM::is_device_busy()
{
    if (!_dev) {
        return false;
    }
    LOCK_BUS();
    bool busy;
    if (!check_busy(busy)) {
        // status unreadable: report busy, so the caller times out
        return true;
    }
    return busy;
}
