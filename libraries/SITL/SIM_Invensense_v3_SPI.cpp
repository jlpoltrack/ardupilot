/*
   This program is free software: you can redistribute it and/or modify
   it under the terms of the GNU General Public License as published by
   the Free Software Foundation, either version 3 of the License, or
   (at your option) any later version.

   This program is distributed in the hope that it will be useful,
   but WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
   GNU General Public License for more details.

   You should have received a copy of the GNU General Public License
   along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#include "SIM_Invensense_v3_SPI.h"

#if AP_SIM_INVENSENSEV3_SPI_ENABLED

#include "SIM_Invensense_v3.h"
#include <AP_Math/AP_Math.h>
#include <SITL/SITL.h>

using namespace SITL;

using Reg = InvensenseV3DevReg;

// registers the I2C model does not have
static const uint8_t REG_DEVICE_CONFIG = 0x11;
static const uint8_t REG_INT_STATUS    = 0x2d;
static const uint8_t REG_FIFO_COUNTL   = 0x2f;
static const uint8_t REG_INTF_CONFIG1  = 0x4d;
static const uint8_t REG_BANK_SEL      = 0x76;

// INTF_CONFIG0 bits
static const uint8_t FIFO_COUNT_REC     = 1U<<6;
static const uint8_t FIFO_COUNT_ENDIAN  = 1U<<5;
static const uint8_t SENSOR_DATA_ENDIAN = 1U<<4;

// FIFO_CONFIG1 bits
static const uint8_t FIFO_HIRES_EN = 1U<<4;

// fixed die temperature reported in the FIFO
static const float TEMPERATURE_C = 30.0f;

void InvensenseV3_SPI::reset()
{
    memset(regs, 0, sizeof(regs));
    bank = 0;
    regs[0][Reg::INTF_CONFIG0] = 0x30;
    regs[0][REG_INTF_CONFIG1] = 0x91;
    regs[0][Reg::GYRO_CONFIG0] = 0x06;
    regs[0][Reg::ACCEL_CONFIG0] = 0x06;
    regs[0][Reg::WHOAMI] = whoami;
    regs[1][0x0b] = 0xa0;  // GYRO_CONFIG_STATIC2
    regs[2][0x03] = 0x30;  // ACCEL_CONFIG_STATIC2
    fifo_flush();
    initialised = true;
}

void InvensenseV3_SPI::fifo_flush()
{
    fifo_count = 0;
    packet_len = 0;
    packet_pos = 0;
    restart_timing(AP_HAL::micros64());
}

void InvensenseV3_SPI::restart_timing(uint64_t now_us)
{
    epoch_us = now_us;
    produced = 0;
}

uint32_t InvensenseV3_SPI::odr_mhz() const
{
    switch (regs[0][Reg::GYRO_CONFIG0] & 0x0f) {
    case 1: return 32000000;
    case 2: return 16000000;
    case 3: return 8000000;
    case 4: return 4000000;
    case 5: return 2000000;
    case 6: return 1000000;
    case 7: return 200000;
    case 8: return 100000;
    case 9: return 50000;
    case 10: return 25000;
    case 11: return 12500;
    case 15: return 500000;
    }
    return 0;
}

bool InvensenseV3_SPI::fifo_running() const
{
    return (regs[0][Reg::FIFO_CONFIG] & 0xc0) != 0 &&
           (regs[0][Reg::PWR_MGMT0] & 0x0f) != 0 &&
           (regs[0][Reg::FIFO_CONFIG1] & 0x03) != 0 &&
           odr_mhz() != 0;
}

uint8_t InvensenseV3_SPI::packet_size() const
{
    return (regs[0][Reg::FIFO_CONFIG1] & FIFO_HIRES_EN) ? 20 : 16;
}

uint16_t InvensenseV3_SPI::fifo_capacity() const
{
    return FIFO_SIZE / packet_size();
}

void InvensenseV3_SPI::accrue(uint64_t now_us)
{
    if (!fifo_running()) {
        restart_timing(now_us);
        return;
    }
    const uint64_t total = (now_us - epoch_us) * odr_mhz() / 1000000000ULL;
    const uint64_t n = total - produced;
    produced = total;
    // stop-on-full and stream mode both keep a full FIFO full
    fifo_count = MIN(uint64_t(fifo_count) + n, uint64_t(fifo_capacity()));
}

void InvensenseV3_SPI::latch_sim_state()
{
    const SIM *sitl = AP::sitl();
    accel_mss[0] = sitl->state.xAccel;
    accel_mss[1] = sitl->state.yAccel;
    accel_mss[2] = sitl->state.zAccel;
    gyro_dps[0] = sitl->state.rollRate;
    gyro_dps[1] = sitl->state.pitchRate;
    gyro_dps[2] = sitl->state.yawRate;
    state_latched = true;
}

static void put16(uint8_t *buf, int16_t v, bool big_endian)
{
    const uint16_t u = uint16_t(v);
    buf[big_endian ? 1 : 0] = u & 0xff;
    buf[big_endian ? 0 : 1] = u >> 8;
}

void InvensenseV3_SPI::build_packet()
{
    if (!state_latched) {
        latch_sim_state();
    }
    const bool big = (regs[0][Reg::INTF_CONFIG0] & SENSOR_DATA_ENDIAN) != 0;
    const uint16_t timestamp = uint16_t(AP_HAL::micros());
    memset(packet, 0, sizeof(packet));
    packet_len = packet_size();

    if (packet_len == 20) {
        // 20-bit records: fixed +-16 g and +-2000 dps, upper 16 bits in place, low nibbles at the end
        packet[0] = 0x78;
        int32_t raw[6];
        for (uint8_t i=0; i<3; i++) {
            raw[i] = int32_t(constrain_float(accel_mss[i] * (524288.0f / 16.0f / GRAVITY_MSS), -524287, 524287));
            raw[3+i] = int32_t(constrain_float(gyro_dps[i] * (524288.0f / 2000.0f), -524287, 524287));
        }
        for (uint8_t i=0; i<6; i++) {
            put16(&packet[1+2*i], int16_t(raw[i] >> 4), big);
        }
        put16(&packet[13], int16_t((TEMPERATURE_C - 25.0f) * 132.48f), big);
        put16(&packet[15], int16_t(timestamp), big);
        for (uint8_t i=0; i<3; i++) {
            packet[17+i] = (raw[3+i] & 0x0f) | ((raw[i] & 0x0f) << 4);
        }
        return;
    }

    packet[0] = 0x68;
    const uint8_t afs = regs[0][Reg::ACCEL_CONFIG0] >> 5;
    const uint8_t gfs = regs[0][Reg::GYRO_CONFIG0] >> 5;
    const float accel_lsb = (32768.0f / GRAVITY_MSS / 16.0f) * float(1U << MIN(afs, 3));
    const float gyro_lsb = (32768.0f / 2000.0f) * float(1U << gfs);
    for (uint8_t i=0; i<3; i++) {
        put16(&packet[1+2*i], int16_t(constrain_float(accel_mss[i] * accel_lsb, -32767, 32767)), big);
        put16(&packet[7+2*i], int16_t(constrain_float(gyro_dps[i] * gyro_lsb, -32767, 32767)), big);
    }
    packet[13] = uint8_t(int8_t((TEMPERATURE_C - 25.0f) * 2.07f));
    put16(&packet[14], int16_t(timestamp), big);
}

uint8_t InvensenseV3_SPI::fifo_data_byte()
{
    if (packet_pos >= packet_len) {
        if (fifo_count == 0) {
            // empty FIFO: the driver rejects this header and flushes
            return 0xff;
        }
        build_packet();
        fifo_count--;
        packet_pos = 0;
    }
    return packet[packet_pos++];
}

uint8_t InvensenseV3_SPI::read_byte(uint8_t addr)
{
    if (addr == REG_BANK_SEL) {
        return bank;
    }
    if (bank != 0) {
        return bank < ARRAY_SIZE(regs) ? regs[bank][addr] : 0;
    }
    const uint8_t intf0 = regs[0][Reg::INTF_CONFIG0];
    const bool big = (intf0 & FIFO_COUNT_ENDIAN) != 0;
    switch (addr) {
    case Reg::FIFO_COUNTH:
        fifo_count_latch = (intf0 & FIFO_COUNT_REC) ? fifo_count : fifo_count * packet_size();
        return big ? fifo_count_latch >> 8 : fifo_count_latch & 0xff;
    case REG_FIFO_COUNTL:
        return big ? fifo_count_latch & 0xff : fifo_count_latch >> 8;
    case Reg::FIFO_DATA:
        return fifo_data_byte();
    }
    return regs[0][addr];
}

void InvensenseV3_SPI::write_byte(uint8_t addr, uint8_t value)
{
    if (addr == REG_BANK_SEL) {
        bank = value & 0x07;
        return;
    }
    if (bank != 0) {
        if (bank < ARRAY_SIZE(regs)) {
            regs[bank][addr] = value;
        }
        return;
    }
    switch (addr) {
    case Reg::WHOAMI:
    case REG_INT_STATUS:
    case Reg::FIFO_COUNTH:
    case REG_FIFO_COUNTL:
    case Reg::FIFO_DATA:
        return;
    case REG_DEVICE_CONFIG:
        if (value & 0x01) {
            reset();
        }
        return;
    case Reg::SIGNAL_PATH_RESET:
        if (value & 0x02) {
            fifo_flush();
        }
        // FIFO_FLUSH and ABORT_AND_RESET clear themselves
        regs[0][addr] = value & ~0x0a;
        return;
    case Reg::FIFO_CONFIG1:
        if ((value ^ regs[0][addr]) & FIFO_HIRES_EN) {
            fifo_flush();
        }
        regs[0][addr] = value;
        restart_timing(AP_HAL::micros64());
        return;
    case Reg::FIFO_CONFIG:
    case Reg::PWR_MGMT0:
    case Reg::GYRO_CONFIG0:
    case Reg::ACCEL_CONFIG0:
        regs[0][addr] = value;
        restart_timing(AP_HAL::micros64());
        return;
    }
    regs[0][addr] = value;
}

/*
  one chip-select frame: first byte is the address (bit 7 = read), then
  data; addresses auto-increment except at FIFO_DATA
 */
int InvensenseV3_SPI::rdwr(uint8_t count, SPI::spi_ioc_transfer *&data)
{
    if (!initialised) {
        reset();
    }
    accrue(AP_HAL::micros64());
    state_latched = false;

    bool have_addr = false;
    bool is_read = false;
    uint8_t addr = 0;
    for (uint8_t i=0; i<count; i++) {
        const uint8_t *tx = (const uint8_t *)(uintptr_t)data[i].tx_buf;
        uint8_t *rx = (uint8_t *)(uintptr_t)data[i].rx_buf;
        for (uint32_t j=0; j<data[i].len; j++) {
            // read tx before writing rx: full-duplex transfers share one buffer
            const uint8_t b = tx ? tx[j] : 0;
            uint8_t out = 0;
            if (!have_addr) {
                have_addr = true;
                is_read = (b & 0x80) != 0;
                addr = b & 0x7f;
            } else if (is_read) {
                out = read_byte(addr);
                if (!(bank == 0 && addr == Reg::FIFO_DATA)) {
                    addr = (addr + 1) & 0x7f;
                }
            } else {
                write_byte(addr, b);
                addr = (addr + 1) & 0x7f;
            }
            if (rx) {
                rx[j] = out;
            }
        }
    }
    return 0;
}

#endif  // AP_SIM_INVENSENSEV3_SPI_ENABLED
