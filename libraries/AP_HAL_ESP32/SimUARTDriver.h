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
  SIM-on-hardware virtual UART: connects a SERIALn port to a simulated
  serially-attached device (SITL::SerialDevice), moving bytes in the UART
  thread at the rate the port's baud rate allows
 */
#pragma once

#include <AP_HAL/AP_HAL_Boards.h>

#ifndef HAL_ESP32_SIM_SERIAL_ENABLED
#if AP_SIM_ENABLED && (defined(HAL_ESP32_SIM_SERIAL_GPS) || defined(HAL_ESP32_SIM_SERIAL_CRSF))
#define HAL_ESP32_SIM_SERIAL_ENABLED 1
#else
#define HAL_ESP32_SIM_SERIAL_ENABLED 0
#endif
#endif

#if HAL_ESP32_SIM_SERIAL_ENABLED

#include <AP_HAL/UARTDriver.h>
#include <AP_HAL/utility/RingBuffer.h>
#include <AP_HAL_ESP32/Semaphores.h>

namespace SITL {
class SerialDevice;
}

namespace ESP32
{

class SimUARTDriver : public AP_HAL::UARTDriver
{
public:
    enum class Device : uint8_t {
        GPS,   // SITL::GPS instance 0 (backend chosen by SIM_GPS1_TYPE)
        CRSF,  // SITL::CRSF acting as a receiver
    };

    // wire_baud: the device's own baud rate; bytes are lost while the port is at another rate
    SimUARTDriver(Device device, uint32_t wire_baud) :
        _device_type(device),
        _wire_baud(wire_baud)
    {}

    bool is_initialized() override { return _initialized; }
    bool tx_pending() override { return _writebuf.available() > 0; }
    uint32_t txspace() override { return _writebuf.space(); }
    void _timer_tick(void) override;
    uint32_t get_baud_rate() const override { return _baudrate; }
    uint32_t bw_in_bytes_per_second() const override { return _baudrate / 10; }
    uint64_t receive_time_constraint_us(uint16_t nbytes) override;

protected:
    void _begin(uint32_t b, uint16_t rxS, uint16_t txS) override;
    void _end() override;
    void _flush() override {}
    uint32_t _available() override;
    ssize_t _read(uint8_t *buffer, uint16_t count) override;
    size_t _write(const uint8_t *buffer, size_t size) override;
    bool _discard_input() override;

private:
    void create_device();
    uint32_t take_credit(uint64_t &credit, uint32_t dt_us) const;

    const Device _device_type;
    const uint32_t _wire_baud;
    SITL::SerialDevice *_device;

    bool _initialized;
    uint32_t _baudrate;
    ByteBuffer _readbuf{0};
    ByteBuffer _writebuf{0};
    Semaphore _write_mutex;

    // byte budget of each direction, in bytes * 1e6
    uint32_t _last_tick_us;
    uint64_t _rx_credit;
    uint64_t _tx_credit;

    // time the last bytes were received, two slots to avoid a lock
    uint64_t _receive_timestamp[2];
    uint8_t _receive_timestamp_idx;
};

}

#endif  // HAL_ESP32_SIM_SERIAL_ENABLED
