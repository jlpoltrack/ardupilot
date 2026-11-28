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

#include "SimSPIDevice.h"

#if AP_SIM_ENABLED && defined(HAL_ESP32_SIM_SPI_DEVICES)

#include <SITL/SITL.h>

using namespace ESP32;

static const SimSPIDeviceDesc sim_spi_devices[] = { HAL_ESP32_SIM_SPI_DEVICES };

SimSPIDevice::SimSPIDevice(SimSPIBus &_bus, const SimSPIDeviceDesc &_desc)
    : bus(_bus)
    , desc(_desc)
{
    set_device_bus(_desc.bus);
    set_device_address(_desc.cs);
}

bool SimSPIDevice::transfer(const uint8_t *send, uint32_t send_len,
                            uint8_t *recv, uint32_t recv_len)
{
    SITL::SPI::spi_ioc_transfer msgs[2] {};
    uint8_t nmsgs = 0;
    if (send != nullptr && send_len != 0) {
        msgs[nmsgs].tx_buf = (uint64_t)(uintptr_t)send;
        msgs[nmsgs].len = send_len;
        nmsgs++;
    }
    if (recv != nullptr && recv_len != 0) {
        msgs[nmsgs].rx_buf = (uint64_t)(uintptr_t)recv;
        msgs[nmsgs].len = recv_len;
        nmsgs++;
    }
    if (nmsgs == 0) {
        return false;
    }
    const uint8_t op = nmsgs == 1 ? SPI_TRANSACTION_1LONG : SPI_TRANSACTION_2LONG;
    return AP::sitl()->spi_ioctl(desc.bus, desc.cs, op, msgs) != -1;
}

bool SimSPIDevice::transfer_fullduplex(const uint8_t *send, uint8_t *recv, uint32_t len)
{
    SITL::SPI::spi_ioc_transfer msg {};
    msg.tx_buf = (uint64_t)(uintptr_t)send;
    msg.rx_buf = (uint64_t)(uintptr_t)recv;
    msg.len = len;
    return AP::sitl()->spi_ioctl(desc.bus, desc.cs, SPI_TRANSACTION_1LONG, &msg) != -1;
}

AP_HAL::Device::PeriodicHandle SimSPIDevice::register_periodic_callback(uint32_t period_usec, AP_HAL::Device::PeriodicCb cb)
{
    return bus.register_periodic_callback(period_usec, cb, this);
}

bool SimSPIDevice::adjust_periodic_callback(AP_HAL::Device::PeriodicHandle h, uint32_t period_usec)
{
    return bus.adjust_timer(h, period_usec);
}

AP_HAL::SPIDevice *SimSPIDeviceManager::get_device_ptr(const char *name)
{
    const SimSPIDeviceDesc *desc = nullptr;
    for (const auto &d : sim_spi_devices) {
        if (strcmp(d.name, name) == 0) {
            desc = &d;
            break;
        }
    }
    if (desc == nullptr) {
        return nullptr;
    }
    SimSPIBus *busp;
    for (busp = buses; busp != nullptr; busp = (SimSPIBus *)busp->next) {
        if (busp->bus == desc->bus) {
            break;
        }
    }
    if (busp == nullptr) {
        busp = NEW_NOTHROW SimSPIBus(desc->bus);
        if (busp == nullptr) {
            return nullptr;
        }
        busp->next = buses;
        buses = busp;
    }
    return NEW_NOTHROW SimSPIDevice(*busp, *desc);
}

uint8_t SimSPIDeviceManager::get_count()
{
    return ARRAY_SIZE(sim_spi_devices);
}

const char *SimSPIDeviceManager::get_device_name(uint8_t idx)
{
    return idx < ARRAY_SIZE(sim_spi_devices) ? sim_spi_devices[idx].name : nullptr;
}

#endif  // AP_SIM_ENABLED && HAL_ESP32_SIM_SPI_DEVICES
