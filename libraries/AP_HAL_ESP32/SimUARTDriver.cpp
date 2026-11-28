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

#include "SimUARTDriver.h"

#if HAL_ESP32_SIM_SERIAL_ENABLED

#include <AP_HAL/AP_HAL.h>
#include <AP_HAL/SIMState.h>
#include <AP_Math/AP_Math.h>
#include <SITL/SIM_GPS.h>
#include <SITL/SIM_CRSF.h>

extern const AP_HAL::HAL& hal;

using namespace ESP32;

/*
  the simulated device is created on the first begin(), after AP::sitl() exists;
  SIMState::update() then runs it in the simulator step, as AP_HAL_SITL does
 */
void SimUARTDriver::create_device()
{
    switch (_device_type) {
    case Device::GPS:
#if AP_SIM_GPS_ENABLED
    {
        auto *gps = NEW_NOTHROW SITL::GPS(0);
        if (gps != nullptr) {
            _device = gps;
            hal.simstate->set_gps0(gps);
        }
    }
#endif
        break;
    case Device::CRSF:
#if AP_SIM_CRSF_ENABLED
    {
        auto *crsf = NEW_NOTHROW SITL::CRSF(true);
        if (crsf != nullptr) {
            _device = crsf;
            hal.simstate->set_crsf(crsf);
        }
    }
#endif
        break;
    }
}

void SimUARTDriver::_begin(uint32_t b, uint16_t rxS, uint16_t txS)
{
    if (b == 0 && rxS == 0 && txS == 0 && _initialized) {
        // only the owning thread changed
        return;
    }
    if (!_initialized) {
        // sized once: the UART thread uses the buffers from here on
        _readbuf.set_size(MAX(rxS, 512U));
        _writebuf.set_size(MAX(txS, 512U));
        if (_device == nullptr) {
            create_device();
        }
        _last_tick_us = AP_HAL::micros();
        _initialized = true;
    }
    if (b != 0) {
        _baudrate = b;
    }
    if (_device != nullptr) {
        _device->set_autopilot_baud(_baudrate);
    }
}

void SimUARTDriver::_end()
{
    _initialized = false;
}

uint32_t SimUARTDriver::_available()
{
    if (!_initialized) {
        return 0;
    }
    return _readbuf.available();
}

ssize_t SimUARTDriver::_read(uint8_t *buffer, uint16_t count)
{
    if (!_initialized) {
        return -1;
    }
    return _readbuf.read(buffer, count);
}

size_t SimUARTDriver::_write(const uint8_t *buffer, size_t size)
{
    if (!_initialized) {
        return 0;
    }
    WITH_SEMAPHORE(_write_mutex);
    return _writebuf.write(buffer, size);
}

bool SimUARTDriver::_discard_input()
{
    if (!_initialized) {
        return false;
    }
    // advance() is the reader's side of the ring buffer, so this is safe against the UART thread
    _readbuf.advance(_readbuf.available());
    return true;
}

// whole bytes the line can carry in dt_us at the port's baud rate (8N1, 10 bits a byte)
uint32_t SimUARTDriver::take_credit(uint64_t &credit, uint32_t dt_us) const
{
    const uint64_t bytes_per_s = _baudrate / 10;
    // at most 20 ms of line time banked, for a late UART thread
    credit = MIN(credit + uint64_t(dt_us) * bytes_per_s, bytes_per_s * 20000ULL);
    const uint32_t n = credit / 1000000ULL;
    credit -= uint64_t(n) * 1000000ULL;
    return n;
}

/*
  UART thread: move bytes between the device and the port buffers at line rate. While the
  port is not at the device's baud rate the bytes are lost, as on a real line
 */
void SimUARTDriver::_timer_tick(void)
{
    if (!_initialized || _device == nullptr) {
        return;
    }
    const uint32_t now_us = AP_HAL::micros();
    const uint32_t dt_us = now_us - _last_tick_us;
    _last_tick_us = now_us;
    const bool baud_match = (_baudrate == _wire_baud);
    char buf[64];

    // device to autopilot
    uint32_t n = take_credit(_rx_credit, dt_us);
    if (!baud_match) {
        while (_device->read_from_device(buf, sizeof(buf)) > 0) {
        }
    } else {
        n = MIN(n, _readbuf.space());
        bool received = false;
        while (n > 0) {
            const uint32_t want = MIN(n, sizeof(buf));
            const ssize_t got = _device->read_from_device(buf, want);
            if (got <= 0) {
                break;
            }
            _readbuf.write((const uint8_t *)buf, got);
            n -= got;
            received = true;
            if (uint32_t(got) < want) {
                break;
            }
        }
        if (received) {
            _receive_timestamp[_receive_timestamp_idx ^ 1] = AP_HAL::micros64();
            _receive_timestamp_idx ^= 1;
        }
        if (n > 0) {
            // the device ran dry: an idle line banks no time
            _rx_credit = 0;
        }
    }

    // autopilot to device
    n = take_credit(_tx_credit, dt_us);
    WITH_SEMAPHORE(_write_mutex);
    if (!baud_match) {
        _writebuf.advance(_writebuf.available());
        return;
    }
    while (n > 0) {
        const uint32_t count = _writebuf.peekbytes((uint8_t *)buf, MIN(n, sizeof(buf)));
        if (count == 0) {
            break;
        }
        const ssize_t sent = _device->write_to_device(buf, count);
        if (sent <= 0) {
            break;
        }
        _writebuf.advance(sent);
        n -= sent;
    }
    if (n > 0) {
        _tx_credit = 0;
    }
}

// as ESP32::UARTDriver: last receive time less the line time of the packet and what is still buffered
uint64_t SimUARTDriver::receive_time_constraint_us(uint16_t nbytes)
{
    uint64_t last_receive_us = _receive_timestamp[_receive_timestamp_idx];
    if (_baudrate > 0) {
        last_receive_us -= (1000000ULL * 10U / _baudrate) * (nbytes + available());
    }
    return last_receive_us;
}

#endif  // HAL_ESP32_SIM_SERIAL_ENABLED
