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
  SIM-on-hardware SPI: devices named in HAL_ESP32_SIM_SPI_DEVICES
  ({name, bus, cs}, ...) send their transfers to the SITL::SPI chip
  models instead of an SPI peripheral, as AP_HAL_SITL/SPIDevice does.
  Each bus keeps a DeviceBus thread, so driver callback timing is real.
 */
#pragma once

#include <AP_HAL/AP_HAL_Boards.h>

#if AP_SIM_ENABLED && defined(HAL_ESP32_SIM_SPI_DEVICES)

#include <AP_HAL/HAL.h>
#include <AP_HAL/SPIDevice.h>
#include "DeviceBus.h"

namespace ESP32
{

struct SimSPIDeviceDesc {
    const char *name;
    uint8_t bus;
    uint8_t cs;
};

class SimSPIBus : public DeviceBus
{
public:
    SimSPIBus(uint8_t _bus) : DeviceBus(Scheduler::SPI_PRIORITY), bus(_bus) {}
    uint8_t bus;
};

class SimSPIDevice : public AP_HAL::SPIDevice
{
public:
    SimSPIDevice(SimSPIBus &_bus, const SimSPIDeviceDesc &_desc);

    bool set_speed(AP_HAL::Device::Speed speed) override { return true; }
    bool transfer(const uint8_t *send, uint32_t send_len,
                  uint8_t *recv, uint32_t recv_len) override;
    bool transfer_fullduplex(const uint8_t *send, uint8_t *recv,
                             uint32_t len) override;
    bool transfer_fullduplex(uint8_t *send_recv, uint32_t len) override {
        return transfer_fullduplex(send_recv, send_recv, len);
    }
    AP_HAL::Semaphore *get_semaphore() override { return &bus.semaphore; }
    AP_HAL::Device::PeriodicHandle register_periodic_callback(
        uint32_t period_usec, AP_HAL::Device::PeriodicCb cb) override;
    bool adjust_periodic_callback(AP_HAL::Device::PeriodicHandle h, uint32_t period_usec) override;

private:
    SimSPIBus &bus;
    const SimSPIDeviceDesc &desc;
};

class SimSPIDeviceManager : public AP_HAL::SPIDeviceManager
{
public:
    AP_HAL::SPIDevice *get_device_ptr(const char *name) override;
    uint8_t get_count() override;
    const char *get_device_name(uint8_t idx) override;

private:
    SimSPIBus *buses;
};

} // namespace ESP32

#endif  // AP_SIM_ENABLED && HAL_ESP32_SIM_SPI_DEVICES
