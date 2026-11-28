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
/*
  SPI bus-level model of an ICM-42688-P (Invensense v3 family), for
  running AP_InertialSensor_Invensensev3 against simulated motion.

  The register map follows SIM_Invensense_v3 (the I2C model) plus what
  the driver uses over SPI: register banks, INTF_CONFIG1, 2 kB FIFO with
  16-byte or 20-byte (hi-res) records filled at the configured ODR.
*/

#pragma once

#include "SIM_config.h"

#ifndef AP_SIM_INVENSENSEV3_SPI_ENABLED
#define AP_SIM_INVENSENSEV3_SPI_ENABLED 0
#endif

#if AP_SIM_INVENSENSEV3_SPI_ENABLED

#ifndef AP_SIM_INVENSENSEV3_SPI_BUS
#define AP_SIM_INVENSENSEV3_SPI_BUS 0
#endif
#ifndef AP_SIM_INVENSENSEV3_SPI_CS
#define AP_SIM_INVENSENSEV3_SPI_CS 0
#endif

// optional second chip (same or another simulated bus)
#ifndef AP_SIM_INVENSENSEV3_SPI2_ENABLED
#define AP_SIM_INVENSENSEV3_SPI2_ENABLED 0
#endif
#ifndef AP_SIM_INVENSENSEV3_SPI2_BUS
#define AP_SIM_INVENSENSEV3_SPI2_BUS 0
#endif
#ifndef AP_SIM_INVENSENSEV3_SPI2_CS
#define AP_SIM_INVENSENSEV3_SPI2_CS 1
#endif

#include "SIM_SPIDevice.h"

namespace SITL {

class InvensenseV3_SPI : public SPIDevice
{
public:
    static const uint8_t WHOAMI_ICM42688_P = 0x47;
    static const uint8_t WHOAMI_ICM42605 = 0x42;

    InvensenseV3_SPI(uint8_t _whoami = WHOAMI_ICM42688_P) : whoami(_whoami) {}

    int rdwr(uint8_t count, SPI::spi_ioc_transfer *&data) override;

private:
    static const uint16_t FIFO_SIZE = 2048;
    const uint8_t whoami;

    void reset();
    void fifo_flush();
    // count the records the chip produced since the last call
    void accrue(uint64_t now_us);
    // restart ODR timing after a configuration change
    void restart_timing(uint64_t now_us);
    bool fifo_running() const;
    uint32_t odr_mhz() const;
    uint8_t packet_size() const;
    uint16_t fifo_capacity() const;

    uint8_t read_byte(uint8_t addr);
    void write_byte(uint8_t addr, uint8_t value);
    uint8_t fifo_data_byte();
    void build_packet();
    void latch_sim_state();

    bool initialised;
    uint8_t bank;
    uint8_t regs[5][128];

    uint16_t fifo_count;        // records in the FIFO
    uint64_t epoch_us;          // start of the current ODR timing
    uint64_t produced;          // records produced since epoch_us
    uint16_t fifo_count_latch;  // value read at FIFO_COUNTH/L

    uint8_t packet[20];
    uint8_t packet_len;
    uint8_t packet_pos;

    // sim state scaled once per transaction (doubles are soft-float on the target)
    bool state_latched;
    float accel_mss[3];
    float gyro_dps[3];
};

} // namespace SITL

#endif  // AP_SIM_INVENSENSEV3_SPI_ENABLED
