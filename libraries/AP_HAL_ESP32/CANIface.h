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
// CAN on ESP-IDF's node-based TWAI driver (esp_driver_twai): classic CAN only, never blocks

#pragma once

#include <AP_HAL/AP_HAL.h>
#include "HAL_ESP32_Class.h"

#if HAL_NUM_CAN_IFACES > 0

#include "freertos/FreeRTOS.h"
#include "esp_twai.h"

#ifndef HAL_CAN_RX_QUEUE_SIZE
#define HAL_CAN_RX_QUEUE_SIZE 128
#endif

// frames waiting in the driver; the controller itself holds one frame
#ifndef HAL_ESP32_CAN_TX_QUEUE_SIZE
#define HAL_ESP32_CAN_TX_QUEUE_SIZE 16
#endif

static_assert(HAL_CAN_RX_QUEUE_SIZE <= 254, "Invalid CAN Rx queue size");
static_assert(HAL_ESP32_CAN_TX_QUEUE_SIZE <= 127, "Invalid CAN Tx queue size");

class ESP32::CANIface : public AP_HAL::CANIface
{
public:
    CANIface(uint8_t index);

    bool init(const uint32_t bitrate) override;

    // returns negative on error, 0 when the queue is full, 1 when queued
    int16_t send(const AP_HAL::CANFrame& frame, uint64_t tx_deadline,
                 CanIOFlags flags) override;

    // returns negative on error, 0 when nothing is waiting, 1 on a frame
    int16_t receive(AP_HAL::CANFrame& out_frame, uint64_t& out_timestamp_us,
                    CanIOFlags& out_flags) override;

    bool select(bool &read, bool &write,
                const AP_HAL::CANFrame* const pending_tx,
                uint64_t blocking_deadline) override;

    bool set_event_handle(AP_HAL::BinarySemaphore *handle) override;

    uint32_t getErrorCount() const override;

    // results available via @SYS/can0_stats.txt
    void get_stats(ExpandingString &str) override;

    const bus_stats_t *get_statistics(void) const override
    {
        return &stats;
    }

    // true from a bus-off until the controller has rejoined the bus
    bool is_busoff() const override
    {
        return _busoff;
    }

    void flush_tx() override;
    void clear_rx() override;

    bool is_initialized() const override
    {
        return _initialised;
    }

protected:
    bool add_to_rx_queue(const CanRxItem &rx_item) override;

    int8_t get_iface_num(void) const override
    {
        return _index;
    }

private:
    struct bus_stats : public AP_HAL::CANIface::bus_stats_t {
        uint32_t num_events;
        uint32_t bus_errors;    // bit, form, stuff and ACK errors seen by the controller
        uint32_t arb_lost;
        uint32_t tx_stalled;    // frames resubmitted after no tx_done for TX_STALL_US
        uint32_t last_error_flags;
    } stats;

    const uint8_t _index;
    twai_node_handle_t _node;
    AP_HAL::BinarySemaphore *_event_handle;

    // guards everything below; taken in tasks and in the TWAI interrupt (either core)
    portMUX_TYPE _lock;

    // receive ring, allocated in init() (from PSRAM when there is any)
    CanRxItem *_rx_buf;
    uint8_t _rx_head;
    uint8_t _rx_count;

    // transmit queue: the controller is handed the best frame, one at a time
    CanTxItem _tx[HAL_ESP32_CAN_TX_QUEUE_SIZE];
    twai_frame_t _hw_frame;     // what the IDF driver points at while a frame is in flight
    uint32_t _tx_seq;
    int8_t _inflight;           // index into _tx, or -1
    uint64_t _inflight_us;      // when the frame in flight was handed to the driver
    bool _tx_arb_lost;          // the frame in flight lost arbitration

    bool _initialised;
    volatile bool _busoff;
    bool _recovering;

    void deinit();
    bool rx_push_locked(const CanRxItem &rx_item);
    bool tx_select_locked(uint64_t now);
    void tx_kick(uint64_t now);
    void poll(uint64_t now);
    void check_available(bool &read, bool &write, const AP_HAL::CANFrame *pending_tx);

    // interrupt side, called from the IDF driver's callbacks
    void handle_rx();
    void handle_tx_done(bool success);
    void handle_state_change(twai_error_state_t old_state, twai_error_state_t new_state);
    void handle_error(twai_error_flags_t flags);

    static bool on_rx_done(twai_node_handle_t handle, const twai_rx_done_event_data_t *edata, void *ctx);
    static bool on_tx_done(twai_node_handle_t handle, const twai_tx_done_event_data_t *edata, void *ctx);
    static bool on_state_change(twai_node_handle_t handle, const twai_state_change_event_data_t *edata, void *ctx);
    static bool on_error(twai_node_handle_t handle, const twai_error_event_data_t *edata, void *ctx);
};

#endif // HAL_NUM_CAN_IFACES > 0
