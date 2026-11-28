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
 *
 * DShot and bi-directional DShot on the RMT peripheral of the ESP32-S3.
 * Protocol handling follows AP_HAL_ChibiOS (RCOutput.cpp, RCOutput_bdshot.cpp, RCOutput_serial.cpp).
 * Design notes: docs/esp32s3-dshot.md
 */

#include "RCOutput.h"

#if HAL_ESP32_DSHOT_ENABLED

#include <AP_HAL/AP_HAL.h>
#include <AP_Math/AP_Math.h>
#include <GCS_MAVLink/GCS.h>

#include "sdkconfig.h"
#include "esp_attr.h"
#include "esp_rom_gpio.h"
#include "esp_private/rmt.h"
#include "hal/gpio_ll.h"
#include "soc/gpio_sig_map.h"
#include "soc/soc_caps.h"

#ifdef HAL_WITH_BIDIR_DSHOT
#include <AP_ESC_Telem/AP_ESC_Telem_Backend.h>
#endif

#ifndef CONFIG_IDF_TARGET_ESP32S3
#error "HAL_ESP32_DSHOT_ENABLED: DShot on RMT is only implemented for the ESP32-S3"
#endif
#if !HAL_DSHOT_ENABLED
#error "HAL_ESP32_DSHOT_ENABLED needs HAL_DSHOT_ENABLED"
#endif
#if defined(HAL_WITH_BIDIR_DSHOT) && defined(HAL_ESP32_RCIN)
#error "bidirectional DShot uses all four RMT RX channels: remove HAL_ESP32_RCIN and take RC from a UART (CRSF, SBUS...)"
#endif

using namespace ESP32;

extern const AP_HAL::HAL& hal;

// RMT tick: the 80 MHz APB clock undivided (12.5 ns), enough for DShot1200 and its reply
#define DSHOT_RMT_HZ 80000000U
#ifdef HAL_ESP32_RCIN
// RmtSigReader lets the driver pick the level, and an RMT group has a single one
#define DSHOT_INTR_PRIORITY 0
#else
// highest level that may still use FreeRTOS, to keep the turnaround after a frame short
#define DSHOT_INTR_PRIORITY 3
#endif
// the thread runs on core 1 so the main loop on core 0 only pays for a task notification
#define DSHOT_THREAD_CORE 1
#define DSHOT_THREAD_PRIO 24
#define DSHOT_THREAD_STACK 4096
// a frame that has not finished after this long is stuck
#define DSHOT_STUCK_US 3000U

#define DSHOT_EVT_PUSH   (1U<<0)
#define DSHOT_EVT_TICK   (1U<<1)
#define DSHOT_EVT_CONFIG (1U<<2)

RCOutput::dshot_chan RCOutput::dshot_chans[DSHOT_MAX_CHANNELS];
rmt_sync_manager_handle_t RCOutput::dshot_sync;

#if defined(HAL_WITH_BIDIR_DSHOT) && HAL_WITH_ESC_TELEM
// created on first use: the AP_ESC_Telem frontend does not exist yet when the HAL objects are constructed
class RCOutput::BDShotTelem : public AP_ESC_Telem_Backend {
public:
    using AP_ESC_Telem_Backend::update_rpm;
    using AP_ESC_Telem_Backend::update_telem_data;
};
#endif

/*
  main thread side
 */

// called by set_output_mode(): returns the part of the mask left to MCPWM and the mode to give it
uint32_t RCOutput::dshot_set_output_mode(uint32_t mask, enum output_mode &mode)
{
    if (!_initialized) {
        return mask;
    }
    const uint32_t all = (1U << max_channels) - 1;
    const uint32_t old_want = _dshot_want_mask;
    const enum output_mode old_mode = _dshot_mode;

    if (is_dshot_protocol(mode)) {
        _dshot_want_mask |= mask & all;
        _dshot_mode = mode;
    } else {
        _dshot_want_mask &= ~mask;
    }
    if (_dshot_want_mask != old_want || (_dshot_want_mask != 0 && _dshot_mode != old_mode)) {
        dshot_apply();
    }
    if (!is_dshot_protocol(mode)) {
        return mask;
    }
    // outputs that got no RMT channel fall back to PWM, as ChibiOS does without DMA
    mode = MODE_PWM_NORMAL;
    uint32_t left = 0;
    for (uint8_t chan = 0; chan < max_channels; chan++) {
        if ((mask & (1U << chan)) && pwm_chan_list[chan].dshot == nullptr) {
            left |= 1U << chan;
        }
    }
    return left;
}

// have the DShot thread rebuild its RMT channels for _dshot_want_mask, _dshot_mode and _bdshot_mask
void RCOutput::dshot_apply()
{
    // free the pins of outputs that become DShot
    for (uint8_t chan = 0; chan < max_channels; chan++) {
        pwm_chan &ch = pwm_chan_list[chan];
        if ((_dshot_want_mask & (1U << chan)) && ch.h_gen != nullptr) {
            ESP_ERROR_CHECK(mcpwm_del_generator(ch.h_gen));
            ch.h_gen = nullptr;
        }
    }

    if (_dshot_task == nullptr) {
        _dshot_cfg_done = xSemaphoreCreateBinary();
        if (_dshot_cfg_done == nullptr ||
            xTaskCreatePinnedToCore(dshot_thread_trampoline, "APM_DSHOT", DSHOT_THREAD_STACK, this,
                                    DSHOT_THREAD_PRIO, &_dshot_task, DSHOT_THREAD_CORE) != pdPASS) {
            _dshot_task = nullptr;
            hal.console->printf("RCOut: no memory for the DShot thread\n");
        }
    }
    if (_dshot_task != nullptr) {
        xTaskNotify(_dshot_task, DSHOT_EVT_CONFIG, eSetBits);
        if (xSemaphoreTake(_dshot_cfg_done, pdMS_TO_TICKS(2000)) != pdTRUE) {
            // the thread may still be working on the channels: leave them alone
            hal.console->printf("RCOut: DShot setup timed out\n");
            return;
        }
    }

    // outputs that are not DShot (any more, or for lack of an RMT channel) get MCPWM back
    for (uint8_t chan = 0; chan < max_channels; chan++) {
        pwm_chan &ch = pwm_chan_list[chan];
        if (ch.dshot != nullptr) {
            continue;
        }
        if (_dshot_want_mask & (1U << chan)) {
            _dshot_want_mask &= ~(1U << chan);
            hal.console->printf("RCOut: no RMT channel for DShot on output %u\n", unsigned(chan + 1));
            GCS_SEND_TEXT(MAV_SEVERITY_WARNING, "RCOut: no RMT channel for DShot on output %u", unsigned(chan + 1));
        }
        if (ch.h_gen == nullptr) {
            mcpwm_attach_generator(ch);
        }
    }
}

// give an output its MCPWM generator back, set up as in init()
void RCOutput::mcpwm_attach_generator(pwm_chan &ch)
{
    mcpwm_generator_config_t generator_config {
        .gen_gpio_num = (gpio_num_t)ch.gpio_num,
    };
    ESP_ERROR_CHECK(mcpwm_new_generator(ch.group->h_oper, &generator_config, &ch.h_gen));
    ESP_ERROR_CHECK(mcpwm_generator_set_action_on_compare_event(ch.h_gen,
        MCPWM_GEN_COMPARE_EVENT_ACTION(MCPWM_TIMER_DIRECTION_UP, ch.h_cmpr, MCPWM_GEN_ACTION_LOW)));
    ESP_ERROR_CHECK(mcpwm_generator_set_action_on_timer_event(ch.h_gen,
        MCPWM_GEN_TIMER_EVENT_ACTION(MCPWM_TIMER_DIRECTION_UP, MCPWM_TIMER_EVENT_EMPTY, MCPWM_GEN_ACTION_HIGH)));
}

// called by push(): start a DShot cycle with the values just written
void RCOutput::dshot_trigger()
{
    // as ChibiOS: only the main thread starts a cycle, unless the rate thread forces it
    // (rate 0 is a steady 1 kHz from the thread itself)
    if (_dshot_task != nullptr && _dshot_want_mask != 0 && _dshot_rate != 0 &&
        (hal.scheduler->in_main_thread() || _force_trigger)) {
        xTaskNotify(_dshot_task, DSHOT_EVT_PUSH, eSetBits);
    }
}

/*
  enable bi-directional telemetry request for a mask of channels
 */
void RCOutput::set_bidir_dshot_mask(uint32_t mask)
{
#ifdef HAL_WITH_BIDIR_DSHOT
    if (mask == _bdshot_mask) {
        return;
    }
#if HAL_WITH_ESC_TELEM
    if (mask != 0 && _bdshot.telem == nullptr) {
        _bdshot.telem = NEW_NOTHROW BDShotTelem();
    }
#endif
    _bdshot_mask = mask;
    if (_dshot_want_mask != 0) {
        dshot_apply();
    }
#else
    (void)mask;
#endif
}

/*
  Set the dshot rate as a multiple of the loop rate (from AP_HAL_ChibiOS)
 */
void RCOutput::set_dshot_rate(uint8_t dshot_rate, uint16_t loop_rate_hz)
{
    // for low loop rates simply output at 1Khz on a timer
    if (loop_rate_hz <= 100 || dshot_rate == 0) {
        _dshot_period_us = 1000UL;
        _dshot_rate = 0;
        return;
    }

    uint16_t drate = dshot_rate * loop_rate_hz;
    // BLHeli32 uses a 16 bit counter for input calibration which at 48Mhz will wrap
    // at 732Hz so never allow rates below 800hz
    while (drate < 800) {
        dshot_rate++;
        drate = dshot_rate * loop_rate_hz;
    }
    // prevent stupidly high rate multiples
    while (dshot_rate > 1 && drate > MAX(4096, loop_rate_hz)) {
        dshot_rate--;
        drate = dshot_rate * loop_rate_hz;
    }
    _dshot_rate = dshot_rate;
    _dshot_period_us = 1000000UL / drate;
}

/*
  Set the dshot esc_type, which selects the bit timing (from AP_HAL_ChibiOS)
 */
void RCOutput::set_dshot_esc_type(DshotEscType dshot_esc_type)
{
    _dshot_esc_type = dshot_esc_type;
    switch (_dshot_esc_type) {
    case DSHOT_ESC_BLHELI_S:
    case DSHOT_ESC_BLHELI_EDT_S:
        DSHOT_BIT_WIDTH_TICKS = DSHOT_BIT_WIDTH_TICKS_S;
        DSHOT_BIT_0_TICKS = DSHOT_BIT_0_TICKS_S;
        DSHOT_BIT_1_TICKS = DSHOT_BIT_1_TICKS_S;
        break;
    default:
        DSHOT_BIT_WIDTH_TICKS = DSHOT_BIT_WIDTH_TICKS_DEFAULT;
        DSHOT_BIT_0_TICKS = DSHOT_BIT_0_TICKS_DEFAULT;
        DSHOT_BIT_1_TICKS = DSHOT_BIT_1_TICKS_DEFAULT;
        break;
    }
}

// Send a dshot command, if command timout is 0 then 10 commands are sent (from AP_HAL_ChibiOS)
void RCOutput::send_dshot_command(uint8_t command, uint8_t chan, uint32_t command_timeout_ms, uint16_t repeat_count, bool priority)
{
    // once armed only priority commands will be accepted
    if (hal.util->get_soft_armed() && !priority) {
        return;
    }

    DshotCommandPacket pkt;
    pkt.command = command;
    pkt.chan = chan;
    if (command_timeout_ms == 0) {
        pkt.cycle = MAX(10, repeat_count);
    } else {
        pkt.cycle = MAX(command_timeout_ms * 1000 / _dshot_period_us, repeat_count);
    }

    // prioritize anything that is not an LED or BEEP command
    if (!_dshot_command_queue.push(pkt) && priority) {
        _dshot_command_queue.push_force(pkt);
    }
}

// Update the dshot outputs that should be reversible/3D at 1Hz (from AP_HAL_ChibiOS)
void RCOutput::update_channel_masks()
{
    // post arming dshot commands will not be accepted
    if (hal.util->get_soft_armed() || _disable_channel_mask_updates) {
        return;
    }

    for (uint8_t i = 0; i < max_channels; i++) {
        switch (_dshot_esc_type) {
        case DSHOT_ESC_BLHELI:
        case DSHOT_ESC_BLHELI_S:
        case DSHOT_ESC_BLHELI_EDT:
        case DSHOT_ESC_BLHELI_EDT_S:
            if (_reversible_mask & (1U<<i)) {
                send_dshot_command(DSHOT_3D_ON, i, 0, 10, true);
            }
            if (_reversed_mask & (1U<<i)) {
                send_dshot_command(DSHOT_REVERSE, i, 0, 10, true);
            }
            break;
        default:
            break;
        }
    }

    if (_dshot_esc_type == DSHOT_ESC_BLHELI_EDT || _dshot_esc_type == DSHOT_ESC_BLHELI_EDT_S) {
        send_dshot_command(DSHOT_EXTENDED_TELEMETRY_ENABLE, ALL_CHANNELS, 0, 10, true);
    }
}

/*
 * get output mode banner to inform user of how outputs are configured
 */
bool RCOutput::get_output_mode_banner(char banner_msg[], uint8_t banner_msg_len) const
{
    if (!hal.scheduler->is_system_initialized()) {
        hal.util->snprintf(banner_msg, banner_msg_len, "RCOut: Initialising");
        return true;
    }

    auto chan_mode = [this](uint8_t chan) {
        const pwm_chan &ch = pwm_chan_list[chan];
        return ch.dshot != nullptr ? _dshot_mode : ch.group->current_mode;
    };

    hal.util->snprintf(banner_msg, banner_msg_len, "RCOut:");
    // one entry per run of outputs in the same mode
    bool have_modes = false;
    uint8_t first = 0;
    for (uint8_t k = 1; k <= max_channels; k++) {
        if (k == max_channels || chan_mode(k) != chan_mode(first)) {
            if (chan_mode(first) != MODE_PWM_NONE) {
                append_to_banner(banner_msg, banner_msg_len, chan_mode(first), first + 1, k);
                have_modes = true;
            }
            first = k;
        }
    }
    if (!have_modes) {
        hal.util->snprintf(banner_msg, banner_msg_len, "RCOut: None");
    }
    return true;
}

/*
  DShot thread
 */

void RCOutput::dshot_thread_trampoline(void *arg)
{
    ((RCOutput *)arg)->dshot_thread();
}

void RCOutput::dshot_thread()
{
    const esp_timer_create_args_t timer_args = {
        .callback = dshot_tick_cb,
        .arg = this,
#ifdef CONFIG_ESP_TIMER_SUPPORTS_ISR_DISPATCH_METHOD
        .dispatch_method = ESP_TIMER_ISR,
#else
        .dispatch_method = ESP_TIMER_TASK,
#endif
        .name = "dshot",
        .skip_unhandled_events = true,
    };
    if (esp_timer_create(&timer_args, &_dshot_timer) != ESP_OK) {
        _dshot_timer = nullptr;
    }

    while (true) {
        // not tied to the loop rate: a frame every tick (1 kHz); else the timeout is a 250 Hz keep-alive
        const TickType_t wait = (_dshot_rate == 0) ? 1 : pdMS_TO_TICKS(4);
        uint32_t events = 0;
        xTaskNotifyWait(0, UINT32_MAX, &events, wait);

        if (events & DSHOT_EVT_CONFIG) {
            dshot_configure();
            xSemaphoreGive(_dshot_cfg_done);
        }
        // as ChibiOS: don't start outputting until fully configured
        if (!hal.scheduler->is_system_initialized()) {
            continue;
        }
        // a push() starts a cycle of _dshot_rate frames, the timer paces the rest of them
        if (_dshot_rate > 1) {
            if (events & DSHOT_EVT_PUSH) {
                _dshot_cycle = 1;
                dshot_arm_timer();
            } else if ((events & DSHOT_EVT_TICK) && ++_dshot_cycle < _dshot_rate) {
                dshot_arm_timer();
            }
        }
        dshot_send();
    }
}

void RCOutput::dshot_arm_timer()
{
    if (_dshot_timer != nullptr) {
        esp_timer_stop(_dshot_timer);
        esp_timer_start_once(_dshot_timer, _dshot_period_us);
    }
}

// esp_timer callback: time for the next frame of a cycle
void IRAM_ATTR RCOutput::dshot_tick_cb(void *arg)
{
    RCOutput *rcout = (RCOutput *)arg;
#ifdef CONFIG_ESP_TIMER_SUPPORTS_ISR_DISPATCH_METHOD
    BaseType_t woken = pdFALSE;
    xTaskNotifyFromISR(rcout->_dshot_task, DSHOT_EVT_TICK, eSetBits, &woken);
    if (woken) {
        esp_timer_isr_dispatch_need_yield();
    }
#else
    xTaskNotify(rcout->_dshot_task, DSHOT_EVT_TICK, eSetBits);
#endif
}

// bring the RMT channels in line with _dshot_want_mask, _dshot_mode and _bdshot_mask
void RCOutput::dshot_configure()
{
    // let frames in flight finish, then rebuild the synchronised set
    for (auto &c : dshot_chans) {
        if (c.tx != nullptr) {
            rmt_tx_wait_all_done(c.tx, 10);
        }
    }
    if (dshot_sync != nullptr) {
        rmt_del_sync_manager(dshot_sync);
        dshot_sync = nullptr;
    }

    for (auto &c : dshot_chans) {
        if (c.tx == nullptr) {
            continue;
        }
        if (!(_dshot_want_mask & (1U << c.chan))) {
            dshot_free_chan(c);
            continue;
        }
#ifdef HAL_WITH_BIDIR_DSHOT
        if (c.rx != nullptr && !(_bdshot_mask & (1U << c.chan))) {
            bdshot_free_rx(c);
        }
#endif
    }

    for (uint8_t chan = 0; chan < max_channels; chan++) {
        if (!(_dshot_want_mask & (1U << chan))) {
            continue;
        }
        dshot_chan *c = pwm_chan_list[chan].dshot;
        if (c == nullptr) {
            for (auto &slot : dshot_chans) {
                if (slot.tx == nullptr) {
                    if (dshot_setup_tx(slot, chan)) {
                        c = &slot;
                    }
                    break;
                }
            }
        }
        if (c == nullptr) {
            continue; // dshot_apply() reports it and falls back to PWM
        }
#ifdef HAL_WITH_BIDIR_DSHOT
        if ((_bdshot_mask & (1U << chan)) && c->rx == nullptr && !bdshot_setup_rx(*c)) {
            hal.console->printf("RCOut: no RMT RX channel, output %u is not bidirectional\n", unsigned(chan + 1));
        }
#endif
    }

    dshot_update_timing();

    rmt_channel_handle_t tx[DSHOT_MAX_CHANNELS];
    size_t n = 0;
    for (auto &c : dshot_chans) {
        if (c.tx != nullptr) {
            tx[n++] = c.tx;
        }
    }
    if (n > 1) {
        const rmt_sync_manager_config_t sync_config = {
            .tx_channel_array = tx,
            .array_size = n,
        };
        // without it the frames still go out, each a few microseconds after the other
        if (rmt_new_sync_manager(&sync_config, &dshot_sync) != ESP_OK) {
            dshot_sync = nullptr;
        }
    }
}

// move an output to an RMT TX channel
bool RCOutput::dshot_setup_tx(dshot_chan &c, uint8_t chan)
{
    const gpio_num_t gpio = (gpio_num_t)pwm_chan_list[chan].gpio_num;

    rmt_tx_channel_config_t tx_config {};
    tx_config.gpio_num = gpio;
    tx_config.clk_src = RMT_CLK_SRC_DEFAULT;
    tx_config.resolution_hz = DSHOT_RMT_HZ;
    tx_config.mem_block_symbols = SOC_RMT_MEM_WORDS_PER_CHANNEL;
    tx_config.trans_queue_depth = 1;
    tx_config.intr_priority = DSHOT_INTR_PRIORITY;
    if (rmt_new_tx_channel(&tx_config, &c.tx) != ESP_OK) {
        c.tx = nullptr;
        return false;
    }

    const rmt_copy_encoder_config_t encoder_config {};
    const rmt_tx_event_callbacks_t cbs = {
        .on_trans_done = dshot_tx_done_cb,
    };
    if (rmt_new_copy_encoder(&encoder_config, &c.encoder) != ESP_OK ||
        rmt_tx_register_event_callbacks(c.tx, &cbs, &c) != ESP_OK ||
        rmt_enable(c.tx) != ESP_OK) {
        dshot_free_chan(c);
        return false;
    }

    // RMT has no output-enable signal: let GPIO_ENABLE gate the driver so that a
    // bidirectional line can be released after each frame
    gpio_ll_set_output_enable_ctrl(&::GPIO, gpio, false, false);
    gpio_ll_output_enable(&::GPIO, gpio);

    c.chan = chan;
    c.gpio = gpio;
    pwm_chan_list[chan].dshot = &c;
    return true;
}

void RCOutput::dshot_free_chan(dshot_chan &c)
{
#ifdef HAL_WITH_BIDIR_DSHOT
    bdshot_free_rx(c);
#endif
    if (c.tx != nullptr) {
        rmt_disable(c.tx);
        rmt_del_channel(c.tx);
    }
    if (c.encoder != nullptr) {
        rmt_del_encoder(c.encoder);
    }
    if (pwm_chan_list[c.chan].dshot == &c) {
        pwm_chan_list[c.chan].dshot = nullptr;
    }
    memset((void *)&c, 0, sizeof(c));
}

// bit timing of _dshot_mode and the shortest spacing of frames
void RCOutput::dshot_update_timing()
{
    uint32_t bitrate;
    switch (_dshot_mode) {
    case MODE_PWM_DSHOT300:
        bitrate = 300000;
        break;
    case MODE_PWM_DSHOT600:
        bitrate = 600000;
        break;
    case MODE_PWM_DSHOT1200:
        bitrate = 1200000;
        break;
    default:
        bitrate = 150000;
        break;
    }
    // rounded down, so never slower than the nominal bit rate, which BLHeli_S needs
    _dshot_bit_ticks = DSHOT_RMT_HZ / bitrate;

    // DShot wants at least 40 us between frames
    uint32_t gap_us = DSHOT_FRAME_BITS * 1000000U / bitrate + 1 + 40;

#ifdef HAL_WITH_BIDIR_DSHOT
    // the reply runs at 5/4 of the bit rate
    const uint32_t reply_bit_ns = 800000000U / bitrate;
    _bdshot.bit_ticks = (DSHOT_RMT_HZ / 5 * 4 + bitrate / 2) / bitrate;
    // glitch filter of a quarter bit; six bits without an edge end the reply (the longest run is three)
    _bdshot.rx_cfg.signal_range_min_ns = reply_bit_ns / 4;
    _bdshot.rx_cfg.signal_range_max_ns = reply_bit_ns * 6;
    for (auto &c : dshot_chans) {
        if (c.rx != nullptr) {
            // 30 us turnaround, 21 reply bits, the six idle bits and some slack for a slow ESC
            gap_us += 30 + (21 + 6) * reply_bit_ns / 1000 + 20;
            break;
        }
    }
#endif
    _dshot_min_gap_us = gap_us;
}

/*
  create a DSHOT 16 bit packet. Based on prepareDshotPacket from betaflight
 */
uint16_t RCOutput::create_dshot_packet(const uint16_t value, bool telem_request, bool bidir_telem)
{
    uint16_t packet = (value << 1);

    if (telem_request) {
        packet |= 1;
    }

    // compute checksum
    uint16_t csum = 0;
    uint16_t csum_data = packet;
    for (uint8_t i = 0; i < 3; i++) {
        csum ^= csum_data;
        csum_data >>= 4;
    }
    // trigger bi-dir dshot telemetry
    if (bidir_telem) {
        csum = ~csum;
    }

    // append checksum
    csum &= 0xf;
    packet = (packet << 4) | csum;

    return packet;
}

// restart every TX channel after a frame that never finished
void RCOutput::dshot_recover()
{
    for (auto &c : dshot_chans) {
        if (c.tx != nullptr) {
            rmt_disable(c.tx);
            rmt_enable(c.tx);
            c.tx_busy = false;
            c.listen = false;
        }
    }
}

/*
  send one frame on every DShot output: the pending command, or the last value written.
  Runs in the DShot thread.
 */
void RCOutput::dshot_send()
{
    const uint64_t now = AP_HAL::micros64();
    if (now - _dshot_last_send_us < _dshot_min_gap_us) {
        return; // the last frame, or its reply, is still on the wire
    }

    bool have_chan = false;
    bool busy = false;
    for (auto &c : dshot_chans) {
        if (c.tx != nullptr) {
            have_chan = true;
            busy |= c.tx_busy;
        }
    }
    if (!have_chan) {
        return;
    }
    if (busy) {
        if (now - _dshot_last_send_us < DSHOT_STUCK_US) {
            return;
        }
        // a frame never finished, which also holds back the rest of the synchronised set
        dshot_recover();
    }

#ifdef HAL_WITH_BIDIR_DSHOT
    // decode the replies to the previous frames
    for (auto &c : dshot_chans) {
        if (c.rx != nullptr) {
            bdshot_collect(c);
        }
    }
#endif

    // queue up a command if there is one
    if (_dshot_current_command.cycle == 0 && !_dshot_command_queue.pop(_dshot_current_command)) {
        _dshot_current_command.cycle = 0;
    }
    const bool command = _dshot_current_command.cycle > 0;

    const bool safety_on = hal.util->safety_switch_state() == AP_HAL::Util::SAFETY_DISARMED;
    const bool armed = hal.util->get_soft_armed();
    const uint32_t bit = _dshot_bit_ticks;
    const uint32_t bit_0 = (bit * DSHOT_BIT_0_TICKS + DSHOT_BIT_WIDTH_TICKS / 2) / DSHOT_BIT_WIDTH_TICKS;
    const uint32_t bit_1 = (bit * DSHOT_BIT_1_TICKS + DSHOT_BIT_WIDTH_TICKS / 2) / DSHOT_BIT_WIDTH_TICKS;
    bool any_frame = false;

    for (auto &c : dshot_chans) {
        if (c.tx == nullptr) {
            continue;
        }
        const uint32_t chan_mask = 1U << c.chan;
        // bidirectional DShot inverts the line: it idles high
        const uint32_t idle = c.rx != nullptr ? 1 : 0;
        uint16_t packet = 0;
        c.have_frame = false;

        if (command) {
            // as ChibiOS: the other ESCs get zero throttle rather than nothing, to keep them armed
            if (_dshot_current_command.chan == ALL_CHANNELS || _dshot_current_command.chan == c.chan) {
                packet = create_dshot_packet(_dshot_current_command.command, true, idle);
            } else {
                packet = create_dshot_packet(0, false, idle);
            }
            c.have_frame = true;
        } else {
            const int period_us = pwm_chan_list[c.chan].value;
            // no value written, or safety on: don't output anything
            if (period_us != 0 && !(safety_on && !(safety_mask & chan_mask))) {
                const uint16_t pwm = constrain_int16(period_us, 1000, 2000);
                uint16_t value = MIN(2 * (pwm - 1000), 1999);

                if ((chan_mask & _reversible_mask) != 0) {
                    // this is a DShot-3D output, map so that 1500 PWM is zero throttle reversed
                    if (value < 1000) {
                        value = 1999 - value;
                    } else if (value > 1000) {
                        value = value - 1000;
                    } else {
                        // mid-throttle is off
                        value = 0;
                    }
                }

                // dshot values are from 48 to 2047. 48 means off.
                if (value != 0) {
                    value += DSHOT_ZERO_THROTTLE;
                }

                if (!armed) {
                    // when disarmed we always send a zero value
                    value = 0;
                }

                const bool request_telemetry = _telem_request_mask & chan_mask;
                packet = create_dshot_packet(value, request_telemetry, idle);
                if (request_telemetry) {
                    _telem_request_mask &= ~chan_mask;
                }
                c.have_frame = true;
            }
        }

        if (c.have_frame) {
            // each bit: the active level for bit_0 or bit_1 ticks, then idle for the rest of the bit
            for (uint8_t i = 0; i < DSHOT_FRAME_BITS; i++) {
                const uint32_t active = (packet & 0x8000) ? bit_1 : bit_0;
                packet <<= 1;
                c.tx_symbols[i].val = active | ((idle ^ 1U) << 15) | ((bit - active) << 16) | (idle << 31);
            }
            c.tx_len = DSHOT_FRAME_BITS;
            any_frame = true;
        } else {
            // nothing to send, but a synchronised set only starts once every member transmits
            c.tx_symbols[0].val = bit | (idle << 15) | (bit << 16) | (idle << 31);
            c.tx_len = 1;
        }
    }
    if (!any_frame) {
        return;
    }

    for (auto &c : dshot_chans) {
        if (c.tx == nullptr || (!c.have_frame && dshot_sync == nullptr)) {
            continue;
        }
#ifdef HAL_WITH_BIDIR_DSHOT
        if (c.rx != nullptr) {
            // the receiver must not see our own frame: feed it a constant high until the
            // TX-done interrupt connects it to the pin again. Then drive the line
            esp_rom_gpio_connect_in_signal(GPIO_MATRIX_CONST_ONE_INPUT, c.rx_sig, false);
            gpio_ll_output_enable(&::GPIO, c.gpio);
            if (!c.rx_armed && rmt_receive(c.rx, c.rx_symbols, sizeof(c.rx_symbols), &_bdshot.rx_cfg) == ESP_OK) {
                c.rx_armed = true;
            }
            // commands are not answered
            c.reply_expected = c.have_frame && !command;
            c.listen = c.have_frame;
        }
#endif
        c.tx_busy = true;
    }

    if (dshot_sync != nullptr) {
        rmt_sync_reset(dshot_sync);
    }
    rmt_transmit_config_t tx_config {};
    tx_config.flags.queue_nonblocking = 1;
    for (auto &c : dshot_chans) {
        if (c.tx == nullptr || !c.tx_busy) {
            continue;
        }
        tx_config.flags.eot_level = c.rx != nullptr ? 1 : 0;
        if (rmt_transmit(c.tx, c.encoder, c.tx_symbols, c.tx_len * sizeof(rmt_symbol_word_t), &tx_config) != ESP_OK) {
            c.tx_busy = false;
            c.listen = false;
        }
    }

    _dshot_last_send_us = now;
    if (command) {
        _dshot_current_command.cycle--;
    }
}

// RMT interrupt: a frame has ended
bool IRAM_ATTR RCOutput::dshot_tx_done_cb(rmt_channel_handle_t chan, const rmt_tx_done_event_data_t *edata, void *ctx)
{
    dshot_chan &c = *(dshot_chan *)ctx;
#ifdef HAL_WITH_BIDIR_DSHOT
    // The ESC answers about 30 us from now. The frames of a synchronised set end together, so the
    // first of their interrupts turns all the lines around (c.listen: not a member that only idled)
    if (c.listen) {
        for (auto &o : dshot_chans) {
            if (o.listen && (dshot_sync != nullptr || &o == &c)) {
                // connect the receiver while the line is still driven high, then release the line
                esp_rom_gpio_connect_in_signal(o.gpio, o.rx_sig, false);
                gpio_ll_output_disable(&::GPIO, o.gpio);
                o.listen = false;
            }
        }
    }
#endif
    c.tx_busy = false;
    return false;
}

#ifdef HAL_WITH_BIDIR_DSHOT
/*
  bi-directional DShot: the ESC answers each frame on the same wire with a GCR encoded eRPM
  (or extended telemetry) word. Decoding follows AP_HAL_ChibiOS/RCOutput_bdshot.cpp
 */

// add an RMT RX channel on the pin of a DShot output
bool RCOutput::bdshot_setup_rx(dshot_chan &c)
{
    const gpio_num_t gpio = (gpio_num_t)c.gpio;

    rmt_rx_channel_config_t rx_config {};
    rx_config.gpio_num = gpio;
    rx_config.clk_src = RMT_CLK_SRC_DEFAULT;
    rx_config.resolution_hz = DSHOT_RMT_HZ;
    rx_config.mem_block_symbols = SOC_RMT_MEM_WORDS_PER_CHANNEL;
    rx_config.intr_priority = DSHOT_INTR_PRIORITY;
    if (rmt_new_rx_channel(&rx_config, &c.rx) != ESP_OK) {
        c.rx = nullptr;
        return false;
    }

    int rx_id = 0;
    const rmt_rx_event_callbacks_t cbs = {
        .on_recv_done = bdshot_rx_done_cb,
    };
    if (rmt_get_channel_id(c.rx, &rx_id) != ESP_OK ||
        rmt_rx_register_event_callbacks(c.rx, &cbs, &c) != ESP_OK ||
        rmt_enable(c.rx) != ESP_OK) {
        rmt_del_channel(c.rx);
        c.rx = nullptr;
        return false;
    }
    c.rx_sig = RMT_SIG_IN0_IDX + rx_id;
    // nothing to hear until a frame of ours has ended; the pull-up holds the line while both ends listen
    esp_rom_gpio_connect_in_signal(GPIO_MATRIX_CONST_ONE_INPUT, c.rx_sig, false);
    gpio_pullup_en(gpio);

    // an inverted line idles high: send two idle bit times to leave it there
    const uint32_t bit = DSHOT_RMT_HZ / 150000U;
    c.tx_symbols[0].val = bit | (1U << 15) | (bit << 16) | (1U << 31);
    rmt_transmit_config_t tx_config {};
    tx_config.flags.eot_level = 1;
    if (rmt_transmit(c.tx, c.encoder, c.tx_symbols, sizeof(rmt_symbol_word_t), &tx_config) == ESP_OK) {
        rmt_tx_wait_all_done(c.tx, 10);
    }
    return true;
}

void RCOutput::bdshot_free_rx(dshot_chan &c)
{
    if (c.rx == nullptr) {
        return;
    }
    rmt_disable(c.rx);
    rmt_del_channel(c.rx);
    c.rx = nullptr;
    c.rx_armed = false;
    c.rx_done = false;
    c.listen = false;
    c.reply_expected = false;
    // the line may have been left released
    gpio_ll_output_enable(&::GPIO, c.gpio);
    gpio_pullup_dis((gpio_num_t)c.gpio);
}

// RMT interrupt: the line went idle after a reply, the symbols are in c.rx_symbols
bool IRAM_ATTR RCOutput::bdshot_rx_done_cb(rmt_channel_handle_t chan, const rmt_rx_done_event_data_t *edata, void *ctx)
{
    dshot_chan &c = *(dshot_chan *)ctx;
    c.rx_count = edata->num_symbols;
    c.rx_done = true;
    return false;
}

// take in the reply to the previous frame and keep the error statistics
void RCOutput::bdshot_collect(dshot_chan &c)
{
    const bool expected = c.reply_expected;
    c.reply_expected = false;

    bool valid = false;
    if (c.rx_done) {
        const uint32_t value = bdshot_decode_telemetry_packet(c.rx_symbols, c.rx_count);
        // the receiver stops after each reply, dshot_send() arms it again
        c.rx_done = false;
        c.rx_armed = false;
        if (expected && value != INVALID_ERPM) {
            valid = true;
            bdshot_decode_telemetry_from_erpm(value, c);
        }
    }
    if (!expected) {
        return;
    }

    if (valid) {
        c.erpm_clean_frames++;
        _active_escs_mask |= 1U << c.chan; // we know the ESC is functional at this point
    } else {
        c.erpm_errors++;
    }
    // reset statistics periodically
    const uint32_t now_ms = AP_HAL::millis();
    if (now_ms - c.erpm_last_stats_ms > 5000) {
        c.erpm_clean_frames = 0;
        c.erpm_errors = 0;
        c.erpm_last_stats_ms = now_ms;
    }
}

// decode the four GCR quintets of a 20 bit telemetry word and verify the checksum
uint32_t RCOutput::bdshot_decode_gcr_erpm(uint32_t value)
{
    // 0xff marks the sixteen quintets GCR never emits
    static const uint8_t decode[32] = {
        0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 9, 10, 11, 0xff, 13, 14, 15,
        0xff, 0xff, 2, 3, 0xff, 5, 6, 7, 0xff, 0, 8, 1, 0xff, 4, 12, 0xff };

    const uint32_t n0 = decode[value & 0x1fU];
    const uint32_t n1 = decode[(value >> 5U) & 0x1fU];
    const uint32_t n2 = decode[(value >> 10U) & 0x1fU];
    const uint32_t n3 = decode[(value >> 15U) & 0x1fU];

    if ((n0 | n1 | n2 | n3) > 0x0fU) {
        return INVALID_ERPM;
    }

    uint32_t decodedValue = n0 | (n1 << 4U) | (n2 << 8U) | (n3 << 12U);

    uint32_t csum = decodedValue;
    csum = csum ^ (csum >> 8U); // xor bytes
    csum = csum ^ (csum >> 4U); // xor nibbles

    if ((csum & 0xfU) != 0xfU) {
        return INVALID_ERPM;
    }
    decodedValue >>= 4;

    return decodedValue;
}

/*
  decode a telemetry packet from the level runs RMT captured: 21 bits, a change of level is a GCR 1.
  see https://github.com/betaflight/betaflight/pull/8554#issuecomment-512507625
 */
uint32_t RCOutput::bdshot_decode_telemetry_packet(const rmt_symbol_word_t *symbols, uint8_t count) const
{
    const uint32_t bit = _bdshot.bit_ticks;
    uint32_t value = 0;
    uint32_t bits = 0;
    bool started = false;

    for (uint8_t i = 0; i < count * 2 && bits < 21U; i++) {
        const rmt_symbol_word_t &s = symbols[i / 2];
        const uint32_t duration = (i & 1) ? s.duration1 : s.duration0;
        const uint32_t level = (i & 1) ? s.level1 : s.level0;
        if (!started) {
            // the reply starts with a low bit
            if (level) {
                continue;
            }
            started = true;
        }
        if (duration == 0) {
            break; // the line went idle
        }
        const uint32_t len = (duration + bit / 2U) / bit;
        if (len == 0) {
            return INVALID_ERPM; // a glitch
        }
        if (bits + len > 21U) {
            if (!level) {
                return INVALID_ERPM; // not a reply
            }
            break; // high into the idle time
        }
        value <<= len;
        value |= 1U << (len - 1U);
        bits += len;
    }
    if (!started) {
        return INVALID_ERPM;
    }
    // the last run ends with the packet, not with an edge
    if (bits < 21U) {
        const uint32_t len = 21U - bits;
        value <<= len;
        value |= 1U << (len - 1U);
    }

    return bdshot_decode_gcr_erpm(value);
}

// update ESC telemetry information from a valid telemetry word
void RCOutput::bdshot_decode_telemetry_from_erpm(uint16_t encodederpm, dshot_chan &c)
{
    // eRPM = m << e (see https://github.com/bird-sanctuary/extended-dshot-telemetry)
    const uint8_t expo = (encodederpm >> 9U) & 0x7U;    // 3bits
    const uint16_t value = encodederpm & 0x1ffU;        // 9bits

#if HAL_WITH_ESC_TELEM
    BDShotTelem *telem = _bdshot.telem;
    if (telem == nullptr) {
        return; // no memory for the backend
    }
#endif

    if (!(value & 0x100U) && (_dshot_esc_type == DSHOT_ESC_BLHELI_EDT || _dshot_esc_type == DSHOT_ESC_BLHELI_EDT_S)) {
        switch (expo) {
        case 0b001: { // Temperature C
#if HAL_WITH_ESC_TELEM
            const AP_ESC_Telem_Backend::TelemetryData t {
                .temperature_cdeg = int16_t(value * 100)
            };
            telem->update_telem_data(c.chan, t, AP_ESC_Telem_Backend::TelemetryType::TEMPERATURE);
#endif
            return;
        }
        case 0b010: { // Voltage 0.25v
#if HAL_WITH_ESC_TELEM
            const AP_ESC_Telem_Backend::TelemetryData t {
                .voltage = 0.25f * value
            };
            telem->update_telem_data(c.chan, t, AP_ESC_Telem_Backend::TelemetryType::VOLTAGE);
#endif
            return;
        }
        case 0b011: { // Current A
#if HAL_WITH_ESC_TELEM
            const AP_ESC_Telem_Backend::TelemetryData t {
                .current = float(value)
            };
            telem->update_telem_data(c.chan, t, AP_ESC_Telem_Backend::TelemetryType::CURRENT);
#endif
            return;
        }
        case 0b100:  // Debug 1
        case 0b101:  // Debug 2
            return;
        case 0b110: { // Stress level
#if HAL_WITH_ESC_TELEM && AP_EXTENDED_DSHOT_TELEM_V2_ENABLED
            const AP_ESC_Telem_Backend::TelemetryData t {
                .edt2_stress = value
            };
            telem->update_telem_data(c.chan, t, AP_ESC_Telem_Backend::TelemetryType::EDT2_STRESS);
#endif
            return;
        }
        case 0b111: { // Status
#if HAL_WITH_ESC_TELEM && AP_EXTENDED_DSHOT_TELEM_V2_ENABLED
            const AP_ESC_Telem_Backend::TelemetryData t {
                .edt2_status = value
            };
            telem->update_telem_data(c.chan, t, AP_ESC_Telem_Backend::TelemetryType::EDT2_STATUS);
#endif
            return;
        }
        default:     // eRPM
            break;
        }
    }

    uint16_t erpm = value << expo;

    if (!erpm) {    // decoded as 0 is an error
        return;
    }

    erpm = (1000000U * 60U / 100U + erpm / 2U) / erpm;

    if (encodederpm == ZERO_ERPM) { // the special 0 encoding
        erpm = 0;
    }

    // update the ESC telemetry data
    if (erpm < INVALID_ERPM) {
        c.erpm = erpm;
        _bdshot.update_mask |= 1U << c.chan;
#if HAL_WITH_ESC_TELEM
        const uint8_t poles = _bdshot.motor_poles != 0 ? _bdshot.motor_poles : 14;
        telem->update_rpm(c.chan, erpm * 200U / poles, get_erpm_error_rate(c.chan));
#endif
    }
}

uint16_t RCOutput::get_erpm(uint8_t chan) const
{
    if (chan >= max_channels || pwm_chan_list[chan].dshot == nullptr) {
        return 0;
    }
    return pwm_chan_list[chan].dshot->erpm;
}

float RCOutput::get_erpm_error_rate(uint8_t chan) const
{
    if (chan >= max_channels || pwm_chan_list[chan].dshot == nullptr) {
        return 100.0f;
    }
    const dshot_chan &c = *pwm_chan_list[chan].dshot;
    return 100.0f * float(c.erpm_errors) / (1 + c.erpm_errors + c.erpm_clean_frames);
}

uint32_t RCOutput::read_erpm(uint16_t* erpm, uint8_t len)
{
    for (uint8_t chan = 0; chan < len; chan++) {
        erpm[chan] = get_erpm(chan);
    }
    const uint32_t mask = _bdshot.update_mask;
    _bdshot.update_mask = 0;
    return mask;
}

#endif // HAL_WITH_BIDIR_DSHOT

#elif defined(HAL_WITH_BIDIR_DSHOT)
#error "HAL_WITH_BIDIR_DSHOT needs HAL_ESP32_DSHOT_ENABLED 1"
#endif // HAL_ESP32_DSHOT_ENABLED
