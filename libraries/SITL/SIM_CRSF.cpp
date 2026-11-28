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
  Base class for CRSF telemetry
*/

#include "SIM_config.h"

#if AP_SIM_CRSF_ENABLED

#include "SIM_CRSF.h"
#include <AP_Math/crc.h>

using namespace SITL;

extern const AP_HAL::HAL& hal;

const char *CRSF::dataid_string(DataID id, ssize_t& len)
{
    switch (id) {
        case DataID::VTX_FRAME: {
            static const uint8_t vtx_frame[] = { 0xC8, 0x8, 0xF, 0xCE, 0x30, 0x8, 0x16, 0xE9, 0x0, 0x5F }; // VTX
            len = sizeof(vtx_frame);
            return (const char*)vtx_frame;
        }
            break;
        case DataID::VTX_TELEM: {
            static const uint8_t vtx_frame[] = { 0xC8, 0x7, 0x10, 0xCE, 0xE, 0x16, 0x65, 0x0, 0x1B }; // VTX Telem
            len = sizeof(vtx_frame);
            return (const char*)vtx_frame;
        }
            break;
        case DataID::VTX_UNKNOWN: {
            static const uint8_t vtx_frame[] = { 0xC8, 0x9, 0x8, 0x0, 0x9E, 0x0, 0x0, 0x0, 0x0, 0x0, 0x95}; // Battery 15.8v
            len = sizeof(vtx_frame);
            return (const char*)vtx_frame;
        }
        default:
            break;
    }

    return "UNKNOWN";
}

// write one frame: address, length (type + payload + crc), type, payload, crc
void CRSF::send_frame(uint8_t type, const uint8_t *payload, uint8_t len)
{
    uint8_t frame[64];
    if (len + 4U > sizeof(frame)) {
        return;
    }
    frame[0] = 0xC8;  // flight controller address
    frame[1] = len + 2;
    frame[2] = type;
    memcpy(&frame[3], payload, len);
    frame[3 + len] = crc8_dvb_s2_update(0, &frame[2], len + 1);
    write_to_autopilot((const char*)frame, len + 4);
}

// RC_CHANNELS_PACKED: 16 channels of 11 bits; sticks centred, throttle low, other channels low
void CRSF::send_rc_channels()
{
    uint8_t payload[22] {};
    uint32_t bits = 0;
    uint8_t nbits = 0;
    uint8_t idx = 0;
    for (uint8_t ch = 0; ch < 16; ch++) {
        const uint16_t pwm = (ch == 0 || ch == 1 || ch == 3) ? 1500 : 1000;
        const uint16_t ticks = (int32_t(pwm) - 1500) * 8 / 5 + 992;
        bits |= uint32_t(ticks & 0x7FF) << nbits;
        nbits += 11;
        while (nbits >= 8) {
            payload[idx++] = bits & 0xFF;
            bits >>= 8;
            nbits -= 8;
        }
    }
    send_frame(0x16, payload, sizeof(payload));
}

// LINK_STATISTICS: -50 dBm, LQ 100 %, CRSF 150 Hz RF mode
void CRSF::send_link_statistics()
{
    const uint8_t payload[10] { 50, 50, 100, 10, 0, 2, 2, 50, 100, 10 };
    send_frame(0x14, payload, sizeof(payload));
}

void CRSF::update()
{
    // telemetry from the autopilot is read and discarded
    const ssize_t n = read_from_autopilot(&_buffer[_buflen], ARRAY_SIZE(_buffer) - _buflen - 1);
    if (n != -1) {
        _buflen += n;
    }
    if (_send_rc) {
        _buflen = 0;
        const uint32_t now_us = AP_HAL::micros();
        if (now_us - _last_rc_us >= 6667) {
            // keep the 150 Hz cadence, but do not burst after a long gap
            _last_rc_us = (now_us - _last_rc_us > 20000) ? now_us : _last_rc_us + 6667;
            send_rc_channels();
            if (++_rc_count >= 15) {
                _rc_count = 0;
                send_link_statistics();
            }
        }
    }

    // update every 400ms
    uint32_t now = AP_HAL::millis();
    if (now - _last_update_ms < 400) {
        return;
    }

    _last_update_ms = now;

    ssize_t len = 0;
    ssize_t index = 0;
    const char* bytes = dataid_string(DataID(_id), len);

    while (len > 0) {
        const ssize_t nwrite = write_to_autopilot(&bytes[index], len);
        if (nwrite <= 0) {
            // no space, or the baud rates do not match
            break;
        }
        len -= nwrite;
        index += nwrite;
    }

    _id = (_id + 1) % MAX_DATA_FRAMES;

    if (_buflen == 0) {
        return;
    }
}

#endif  // AP_SIM_CRSF_ENABLED
