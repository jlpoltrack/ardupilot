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

#include "CANIface.h"

#if HAL_NUM_CAN_IFACES > 0

#include <AP_Common/ExpandingString.h>

#include "esp_twai_onchip.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "soc/soc_caps.h"

// core that serves the TWAI interrupt; -1 keeps the core that calls init()
#ifndef HAL_ESP32_CAN_ISR_CORE
#define HAL_ESP32_CAN_ISR_CORE 1
#endif

// a frame in flight this long without tx_done is resubmitted (a 1 Mbit/s frame takes ~0.13 ms)
static const uint64_t TX_STALL_US = 20000;

using namespace ESP32;

static_assert(HAL_NUM_CAN_IFACES <= SOC_TWAI_CONTROLLER_NUM, "more CAN interfaces than on-chip TWAI controllers");

#if !CONFIG_FREERTOS_UNICORE && HAL_ESP32_CAN_ISR_CORE >= 0
static_assert(HAL_ESP32_CAN_ISR_CORE < portNUM_PROCESSORS, "invalid HAL_ESP32_CAN_ISR_CORE");

struct NodeCreate {
    const twai_onchip_node_config_t *cfg;
    twai_node_handle_t node;
    esp_err_t err;
    SemaphoreHandle_t done;
};

static void node_create_task(void *arg)
{
    NodeCreate *nc = (NodeCreate *)arg;
    nc->err = twai_new_node_onchip(nc->cfg, &nc->node);
    xSemaphoreGive(nc->done);
    vTaskDelete(nullptr);
}
#endif

// the IDF allocates the TWAI interrupt on the core that creates the node (esp_intr_alloc);
// enable, disable and free work from any core afterwards
static esp_err_t new_node_on_isr_core(const twai_onchip_node_config_t *cfg, twai_node_handle_t *node)
{
#if !CONFIG_FREERTOS_UNICORE && HAL_ESP32_CAN_ISR_CORE >= 0
    if (xPortGetCoreID() != HAL_ESP32_CAN_ISR_CORE) {
        StaticSemaphore_t done_buf;
        NodeCreate nc { cfg, nullptr, ESP_FAIL, xSemaphoreCreateBinaryStatic(&done_buf) };
        // short-lived helper at the caller's priority; node creation never blocks, so boot waits only for it to run
        if (xTaskCreatePinnedToCore(node_create_task, "can_init", 4096, &nc, uxTaskPriorityGet(nullptr),
                                    nullptr, HAL_ESP32_CAN_ISR_CORE) == pdPASS) {
            xSemaphoreTake(nc.done, portMAX_DELAY);
            *node = nc.node;
            return nc.err;
        }
        // no memory for the helper: the interrupt stays on this core
    }
#endif
    return twai_new_node_onchip(cfg, node);
}

// pins come from ESP32_CAN lines in hwdef.dat
static const struct {
    gpio_num_t tx;
    gpio_num_t rx;
} can_pins[HAL_NUM_CAN_IFACES] = {
    { HAL_ESP32_CAN1_TX_PIN, HAL_ESP32_CAN1_RX_PIN },
#if HAL_NUM_CAN_IFACES > 1
    { HAL_ESP32_CAN2_TX_PIN, HAL_ESP32_CAN2_RX_PIN },
#endif
};

// true if a should be transmitted before b: bus priority first, then age
static inline bool tx_before(const AP_HAL::CANIface::CanTxItem &a, const AP_HAL::CANIface::CanTxItem &b)
{
    if (a.frame.priorityHigherThan(b.frame)) {
        return true;
    }
    if (b.frame.priorityHigherThan(a.frame)) {
        return false;
    }
    return int32_t(a.index - b.index) < 0;
}

CANIface::CANIface(uint8_t index) :
    _index(index),
    _inflight(-1)
{
    portMUX_INITIALIZE(&_lock);
}

bool CANIface::init(const uint32_t bitrate)
{
    if (_index >= ARRAY_SIZE(can_pins) || bitrate == 0) {
        return false;
    }
    if (_node != nullptr) {
        if (bitrate == bitrate_) {
            return true;
        }
        deinit();
    }

    if (_rx_buf == nullptr) {
        // PSRAM is fine here: the TWAI interrupt never runs while the flash cache is off
        _rx_buf = (CanRxItem *)heap_caps_calloc_prefer(HAL_CAN_RX_QUEUE_SIZE, sizeof(CanRxItem), 2,
                                                       MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT,
                                                       MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        if (_rx_buf == nullptr) {
            return false;
        }
    }

    twai_onchip_node_config_t cfg {};
    cfg.io_cfg.tx = can_pins[_index].tx;
    cfg.io_cfg.rx = can_pins[_index].rx;
    cfg.io_cfg.quanta_clk_out = GPIO_NUM_NC;
    cfg.io_cfg.bus_off_indicator = GPIO_NUM_NC;
    cfg.bit_timing.bitrate = bitrate;
    cfg.bit_timing.sp_permill = 875;    // sample point DroneCAN recommends
    // one attempt per request: retries come from our queue, so priority and deadlines hold
    cfg.fail_retry_cnt = 0;
    cfg.tx_queue_depth = 1;
#if defined(HAL_ESP32_CAN_SELF_TEST) && HAL_ESP32_CAN_SELF_TEST
    // bench test only: frames loop back inside the chip and need no ACK, so a board without a transceiver
    // sees a working bus (TX and RX share the TX pin)
    cfg.io_cfg.rx = cfg.io_cfg.tx;
    cfg.flags.enable_self_test = 1;
    cfg.flags.enable_loopback = 1;
#endif

    if (new_node_on_isr_core(&cfg, &_node) != ESP_OK) {
        _node = nullptr;
        return false;
    }

    twai_event_callbacks_t cbs {};
    cbs.on_tx_done = on_tx_done;
    cbs.on_rx_done = on_rx_done;
    cbs.on_state_change = on_state_change;
    cbs.on_error = on_error;
    if (twai_node_register_event_callbacks(_node, &cbs, this) != ESP_OK ||
        twai_node_enable(_node) != ESP_OK) {
        deinit();
        return false;
    }

    bitrate_ = bitrate;
    _initialised = true;
    return true;
}

void CANIface::deinit()
{
    _initialised = false;
    // a node that is already off the bus refuses the disable, which is fine
    twai_node_disable(_node);
    twai_node_delete(_node);
    _node = nullptr;

    portENTER_CRITICAL(&_lock);
    for (auto &txi : _tx) {
        txi.setup = false;
    }
    _inflight = -1;
    _busoff = false;
    _recovering = false;
    _rx_head = 0;
    _rx_count = 0;
    portEXIT_CRITICAL(&_lock);
}

int16_t CANIface::send(const AP_HAL::CANFrame& frame, uint64_t tx_deadline, CanIOFlags flags)
{
    if (!_initialised || frame.isErrorFrame() || frame.isCanFDFrame() || frame.dlc > 8) {
        return -1;
    }

    bool queued = false;
    portENTER_CRITICAL(&_lock);
    stats.tx_requests++;
    for (auto &txi : _tx) {
        if (txi.setup) {
            continue;
        }
        txi.deadline = tx_deadline;
        txi.frame = frame;
        txi.index = _tx_seq++;
        txi.loopback = (flags & Loopback) != 0;
        txi.abort_on_error = (flags & AbortOnError) != 0;
        txi.setup = true;
        queued = true;
        break;
    }
    if (!queued) {
        stats.tx_overflow++;
    }
    const bool never_sent = stats.tx_success == 0;
    portEXIT_CRITICAL(&_lock);

    if (!queued) {
        if (never_sent) {
            // no frame was ever acknowledged: with no bus attached, still serve
            // the frame callbacks (MAVCAN), as the ChibiOS driver does
            return AP_HAL::CANIface::send(frame, tx_deadline, flags);
        }
        return 0;
    }

    tx_kick(AP_HAL::micros64());

    // also pass the frame to the frame callbacks; their failure is not ours
    AP_HAL::CANIface::send(frame, tx_deadline, flags);
    return 1;
}

int16_t CANIface::receive(AP_HAL::CANFrame& out_frame, uint64_t& out_timestamp_us, CanIOFlags& out_flags)
{
    portENTER_CRITICAL(&_lock);
    if (_rx_count == 0) {
        portEXIT_CRITICAL(&_lock);
        return 0;
    }
    const CanRxItem &rx_item = _rx_buf[_rx_head];
    out_frame = rx_item.frame;
    out_timestamp_us = rx_item.timestamp_us;
    out_flags = rx_item.flags;
    _rx_head = (_rx_head + 1U) % HAL_CAN_RX_QUEUE_SIZE;
    _rx_count--;
    portEXIT_CRITICAL(&_lock);

    return AP_HAL::CANIface::receive(out_frame, out_timestamp_us, out_flags);
}

bool CANIface::rx_push_locked(const CanRxItem &rx_item)
{
    if (_rx_buf == nullptr || _rx_count >= HAL_CAN_RX_QUEUE_SIZE) {
        stats.rx_overflow++;
        return false;
    }
    _rx_buf[(_rx_head + _rx_count) % HAL_CAN_RX_QUEUE_SIZE] = rx_item;
    _rx_count++;
    return true;
}

bool CANIface::add_to_rx_queue(const CanRxItem &rx_item)
{
    portENTER_CRITICAL(&_lock);
    const bool ret = rx_push_locked(rx_item);
    portEXIT_CRITICAL(&_lock);
    return ret;
}

/*
  drop expired frames, then hand the best waiting frame to the controller if it is free.
  Returns true when _hw_frame has been filled in and must be passed to twai_node_transmit()
 */
bool CANIface::tx_select_locked(uint64_t now)
{
    int8_t best = -1;
    for (int8_t i = 0; i < int8_t(ARRAY_SIZE(_tx)); i++) {
        CanTxItem &txi = _tx[i];
        if (!txi.setup || i == _inflight) {
            continue;
        }
        if (txi.deadline < now) {
            txi.setup = false;
            stats.tx_timedout++;
            continue;
        }
        if (best < 0 || tx_before(txi, _tx[best])) {
            best = i;
        }
    }
    if (best < 0 || _inflight >= 0 || _busoff) {
        return false;
    }

    AP_HAL::CANFrame &frame = _tx[best].frame;
    const bool rtr = frame.isRemoteTransmissionRequest();
    _hw_frame.header.id = frame.id & (frame.isExtended() ? AP_HAL::CANFrame::MaskExtID : AP_HAL::CANFrame::MaskStdID);
    _hw_frame.header.dlc = frame.dlc;
    _hw_frame.header.ide = frame.isExtended();
    _hw_frame.header.rtr = rtr;
    _hw_frame.buffer = frame.data;
    _hw_frame.buffer_len = rtr ? 0 : frame.dlc;
    _inflight = best;
    _inflight_us = now;
    _tx_arb_lost = false;
    return true;
}

// start a transmission from a task if the controller is idle
void CANIface::tx_kick(uint64_t now)
{
    portENTER_CRITICAL(&_lock);
    const bool start = tx_select_locked(now);
    portEXIT_CRITICAL(&_lock);

    if (start && twai_node_transmit(_node, &_hw_frame, 0) != ESP_OK) {
        // refused by the driver: the frame stays queued for the next attempt
        portENTER_CRITICAL(&_lock);
        _inflight = -1;
        portEXIT_CRITICAL(&_lock);
    }
}

// housekeeping from task context: bus-off recovery, expired frames, stalled transmit queue
void CANIface::poll(uint64_t now)
{
    if (_busoff && !_recovering) {
        // the controller rejoins after 128 runs of 11 recessive bits; on_state_change reports it
        _recovering = true;
        if (twai_node_recover(_node) != ESP_OK) {
            _recovering = false;
        }
    }

    // a cross-core race in the IDF driver can strand a queued frame with no tx_done to follow;
    // resubmitting restarts the controller, at worst sending that frame twice
    bool resubmit = false;
    portENTER_CRITICAL(&_lock);
    if (_inflight >= 0 && !_busoff && now - _inflight_us > TX_STALL_US) {
        _inflight_us = now;
        stats.tx_stalled++;
        resubmit = true;
    }
    portEXIT_CRITICAL(&_lock);
    if (resubmit) {
        IGNORE_RETURN(twai_node_transmit(_node, &_hw_frame, 0));
    }

    tx_kick(now);
}

void CANIface::check_available(bool &read, bool &write, const AP_HAL::CANFrame *pending_tx)
{
    write = false;
    portENTER_CRITICAL(&_lock);
    read = _rx_count > 0;
    if (pending_tx != nullptr) {
        for (const auto &txi : _tx) {
            if (!txi.setup) {
                write = true;
                break;
            }
        }
    }
    portEXIT_CRITICAL(&_lock);
}

bool CANIface::select(bool &read, bool &write,
                      const AP_HAL::CANFrame* const pending_tx,
                      uint64_t blocking_deadline)
{
    const bool in_read = read;
    const bool in_write = write;

    if (!_initialised || (!read && !write)) {
        return false;
    }

    uint64_t now = AP_HAL::micros64();
    poll(now);

    check_available(read, write, pending_tx);
    if ((read && in_read) || (write && in_write)) {
        return true;
    }

    while (now < blocking_deadline) {
        if (_event_handle == nullptr) {
            break;
        }
        // woken by a received frame or a completed transmission
        IGNORE_RETURN(_event_handle->wait(blocking_deadline - now));
        check_available(read, write, pending_tx);
        if ((read && in_read) || (write && in_write)) {
            return true;
        }
        now = AP_HAL::micros64();
    }
    return true;
}

bool CANIface::set_event_handle(AP_HAL::BinarySemaphore *handle)
{
    _event_handle = handle;
    return true;
}

void CANIface::flush_tx()
{
    portENTER_CRITICAL(&_lock);
    for (int8_t i = 0; i < int8_t(ARRAY_SIZE(_tx)); i++) {
        // the frame in flight belongs to the controller until it reports back
        if (i != _inflight) {
            _tx[i].setup = false;
        }
    }
    portEXIT_CRITICAL(&_lock);
}

void CANIface::clear_rx()
{
    portENTER_CRITICAL(&_lock);
    _rx_head = 0;
    _rx_count = 0;
    portEXIT_CRITICAL(&_lock);
}

uint32_t CANIface::getErrorCount() const
{
    return stats.num_busoff_err +
           stats.rx_errors +
           stats.rx_overflow +
           stats.tx_rejected +
           stats.tx_abort +
           stats.tx_timedout;
}

void CANIface::get_stats(ExpandingString &str)
{
    twai_node_status_t status {};
    if (_node != nullptr) {
        twai_node_get_info(_node, &status, nullptr);
    }
    portENTER_CRITICAL(&_lock);
    const bus_stats s = stats;
    portEXIT_CRITICAL(&_lock);

    // state: 0 error active, 1 warning, 2 error passive, 3 bus-off
    str.printf("tx_requests:    %lu\n"
               "tx_rejected:    %lu\n"
               "tx_overflow:    %lu\n"
               "tx_success:     %lu\n"
               "tx_timedout:    %lu\n"
               "tx_abort:       %lu\n"
               "rx_received:    %lu\n"
               "rx_overflow:    %lu\n"
               "rx_errors:      %lu\n"
               "num_busoff_err: %lu\n"
               "num_events:     %lu\n"
               "bus_errors:     %lu\n"
               "arb_lost:       %lu\n"
               "tx_stalled:     %lu\n"
               "error_flags:    %lx\n"
               "state:          %u\n"
               "tec:            %u\n"
               "rec:            %u\n",
               (unsigned long)s.tx_requests,
               (unsigned long)s.tx_rejected,
               (unsigned long)s.tx_overflow,
               (unsigned long)s.tx_success,
               (unsigned long)s.tx_timedout,
               (unsigned long)s.tx_abort,
               (unsigned long)s.rx_received,
               (unsigned long)s.rx_overflow,
               (unsigned long)s.rx_errors,
               (unsigned long)s.num_busoff_err,
               (unsigned long)s.num_events,
               (unsigned long)s.bus_errors,
               (unsigned long)s.arb_lost,
               (unsigned long)s.tx_stalled,
               (unsigned long)s.last_error_flags,
               unsigned(status.state),
               unsigned(status.tx_error_count),
               unsigned(status.rx_error_count));
}

/*
  interrupt side. The IDF driver calls these from its TWAI interrupt, in
  the order error, state change, receive, transmit done
 */

void CANIface::handle_rx()
{
    CanRxItem rx_item;
    rx_item.timestamp_us = esp_timer_get_time();

    twai_frame_t rx {};
    rx.buffer = rx_item.frame.data;
    rx.buffer_len = sizeof(rx_item.frame.data);
    if (twai_node_receive_from_isr(_node, &rx) != ESP_OK) {
        stats.rx_errors++;
        return;
    }

    if (rx.header.ide) {
        rx_item.frame.id = (rx.header.id & AP_HAL::CANFrame::MaskExtID) | AP_HAL::CANFrame::FlagEFF;
    } else {
        rx_item.frame.id = rx.header.id & AP_HAL::CANFrame::MaskStdID;
    }
    if (rx.header.rtr) {
        rx_item.frame.id |= AP_HAL::CANFrame::FlagRTR;
    }
    rx_item.frame.dlc = rx.header.dlc > 8 ? 8 : rx.header.dlc;

    portENTER_CRITICAL_ISR(&_lock);
    if (rx_push_locked(rx_item)) {
        stats.rx_received++;
    }
    portEXIT_CRITICAL_ISR(&_lock);

    if (_event_handle != nullptr) {
        stats.num_events++;
        _event_handle->signal_ISR();
    }
}

void CANIface::handle_tx_done(bool success)
{
    const uint64_t now = esp_timer_get_time();
    bool start = false;

    portENTER_CRITICAL_ISR(&_lock);
    if (_inflight >= 0) {
        CanTxItem &txi = _tx[_inflight];
        if (success) {
            stats.tx_success++;
            stats.last_transmit_us = now;
            if (txi.loopback) {
                CanRxItem rx_item;
                rx_item.frame = txi.frame;
                rx_item.timestamp_us = now;
                rx_item.flags = AP_HAL::CANIface::Loopback;
                rx_push_locked(rx_item);
            }
            txi.setup = false;
        } else if (txi.abort_on_error && !_tx_arb_lost) {
            stats.tx_abort++;
            txi.setup = false;
        }
        // any other failed frame stays queued and competes again
        _inflight = -1;
    }
    // after a bus error the retry waits for the next poll from a task, which
    // bounds the interrupt rate on a bus with no other node or no transceiver
    if (success || _tx_arb_lost) {
        start = tx_select_locked(now);
    }
    portEXIT_CRITICAL_ISR(&_lock);

    // the driver queues this and starts it as soon as this callback returns
    if (start && twai_node_transmit(_node, &_hw_frame, 0) != ESP_OK) {
        portENTER_CRITICAL_ISR(&_lock);
        _inflight = -1;
        portEXIT_CRITICAL_ISR(&_lock);
    }

    if (success && _event_handle != nullptr) {
        stats.num_events++;
        _event_handle->signal_ISR();
    }
}

void CANIface::handle_state_change(twai_error_state_t old_state, twai_error_state_t new_state)
{
    portENTER_CRITICAL_ISR(&_lock);
    if (new_state == TWAI_ERROR_BUS_OFF) {
        if (!_busoff) {
            stats.num_busoff_err++;
        }
        _busoff = true;
    } else if (_busoff) {
        // back on the bus. The driver forgets the frame it held, so it competes again
        _busoff = false;
        _recovering = false;
        _inflight = -1;
    }
    portEXIT_CRITICAL_ISR(&_lock);

    // wake the protocol thread: its next select() starts the recovery or restarts transmission
    if (_event_handle != nullptr) {
        _event_handle->signal_ISR();
    }
}

void CANIface::handle_error(twai_error_flags_t flags)
{
    // the driver only refreshes the other flags on a bus error, so with arb_lost set they are stale
    if (flags.arb_lost) {
        stats.arb_lost++;
        _tx_arb_lost = true;
    } else {
        stats.bus_errors++;
        stats.last_error_flags = flags.val;
        _tx_arb_lost = false;
    }
}

// the callbacks return false: signal_ISR() has already requested any context switch

bool CANIface::on_rx_done(twai_node_handle_t handle, const twai_rx_done_event_data_t *edata, void *ctx)
{
    ((CANIface *)ctx)->handle_rx();
    return false;
}

bool CANIface::on_tx_done(twai_node_handle_t handle, const twai_tx_done_event_data_t *edata, void *ctx)
{
    ((CANIface *)ctx)->handle_tx_done(edata->is_tx_success);
    return false;
}

bool CANIface::on_state_change(twai_node_handle_t handle, const twai_state_change_event_data_t *edata, void *ctx)
{
    ((CANIface *)ctx)->handle_state_change(edata->old_sta, edata->new_sta);
    return false;
}

bool CANIface::on_error(twai_node_handle_t handle, const twai_error_event_data_t *edata, void *ctx)
{
    ((CANIface *)ctx)->handle_error(edata->err_flags);
    return false;
}

#endif // HAL_NUM_CAN_IFACES > 0
