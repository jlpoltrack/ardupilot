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
 * Code by Charles "Silvanosky" Villard, David "Buzz" Bussenschutt,
 * Andrey "ARg" Romanov, and Thomas "tpw_rules" Watson'
 *
 */

#pragma once


#include <AP_HAL/AP_HAL_Boards.h>
#include <AP_HAL/RCOutput.h>
#include "HAL_ESP32_Namespace.h"
#include <AP_HAL/Util.h>

#include "driver/gpio.h"
#include "driver/mcpwm_prelude.h"

#if HAL_ESP32_DSHOT_ENABLED
#include <AP_HAL/utility/RingBuffer.h>
#include "driver/rmt_tx.h"
#include "driver/rmt_rx.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#endif

namespace ESP32
{

class RCOutput : public AP_HAL::RCOutput
{
public:
    RCOutput() {};

    ~RCOutput() {};

    static RCOutput *from(AP_HAL::RCOutput *rcoutput)
    {
        return static_cast<RCOutput *>(rcoutput);
    }

    void init() override;

    void set_freq(uint32_t chmask, uint16_t freq_hz) override;
    uint16_t get_freq(uint8_t chan) override;

    void enable_ch(uint8_t chan) override;
    void disable_ch(uint8_t chan) override;

    void write(uint8_t chan, uint16_t period_us) override;
    uint16_t read(uint8_t ch) override;
    void read(uint16_t* period_us, uint8_t len) override;

    void set_output_mode(uint32_t mask, const enum output_mode mode) override;

    void cork() override;
    void push() override;

    void set_default_rate(uint16_t rate_hz) override;

    /*
       force the safety switch on, disabling PWM output from the IO board
       */
    bool force_safety_on() override;

    /*
       force the safety switch off, enabling PWM output from the IO board
       */
    void force_safety_off() override;

    /*
       set PWM to send to a set of channels when the safety switch is
       in the safe state
       */
    void set_safety_pwm(uint32_t chmask, uint16_t period_us) ;

    /*
       get safety switch state, used by Util.cpp
       */
    AP_HAL::Util::safety_state _safety_switch_state();

    /*
       set PWM to send to a set of channels if the FMU firmware dies
       */
    void set_failsafe_pwm(uint32_t chmask, uint16_t period_us) override;

    /*
       set safety mask for IOMCU
       */
    void set_safety_mask(uint32_t mask)
    {
        safety_mask = mask;
    }


    void timer_tick() override;

#if HAL_ESP32_DSHOT_ENABLED
    // DShot on the RMT peripheral, see RCOutput_dshot.cpp and docs/esp32s3-dshot.md
    bool get_output_mode_banner(char banner_msg[], uint8_t banner_msg_len) const override;
    void set_dshot_rate(uint8_t dshot_rate, uint16_t loop_rate_hz) override;
    uint32_t get_dshot_period_us() const override { return _dshot_period_us; }
    void set_dshot_esc_type(DshotEscType esc_type) override;
    DshotEscType get_dshot_esc_type() const override { return _dshot_esc_type; }
    void set_telem_request_mask(uint32_t mask) override { _telem_request_mask = mask; }
    void set_reversible_mask(uint32_t chanmask) override { _reversible_mask |= chanmask; }
    void set_reversed_mask(uint32_t chanmask) override { _reversed_mask |= chanmask; }
    uint32_t get_reversed_mask() override { return _reversed_mask; }
    void set_active_escs_mask(uint32_t mask) override { _active_escs_mask |= mask; }
    void update_channel_masks() override;
    void disable_channel_mask_updates() override { _disable_channel_mask_updates = true; }
    void enable_channel_mask_updates() override { _disable_channel_mask_updates = false; }
    void send_dshot_command(uint8_t command, uint8_t chan = ALL_CHANNELS, uint32_t command_timeout_ms = 0, uint16_t repeat_count = 10, bool priority = false) override;
    void force_trigger_groups(bool onoff) override { _force_trigger = onoff; }
    void set_bidir_dshot_mask(uint32_t mask) override;
#ifdef HAL_WITH_BIDIR_DSHOT
    void set_motor_poles(uint8_t poles) override { _bdshot.motor_poles = poles; }
    uint16_t get_erpm(uint8_t chan) const override;
    float get_erpm_error_rate(uint8_t chan) const override;
    bool new_erpm() override { return _bdshot.update_mask != 0; }
    uint32_t read_erpm(uint16_t* erpm, uint8_t len) override;
#endif
#endif // HAL_ESP32_DSHOT_ENABLED

private:

#if HAL_ESP32_DSHOT_ENABLED
    // the ESP32-S3 has four RMT TX channels and four RX channels
    static const uint8_t DSHOT_MAX_CHANNELS = 4;
    static const uint8_t DSHOT_FRAME_BITS = 16;
    // a reply is at most 21 level runs, so 11 symbols
    static const uint8_t BDSHOT_RX_SYMBOLS = 16;
    static const uint16_t INVALID_ERPM = 0xffffU;
    static const uint16_t ZERO_ERPM = 0x0fffU;

    // one DShot output: an RMT TX channel, plus an RX channel on the same pin when bidirectional
    struct dshot_chan {
        rmt_channel_handle_t tx;
        rmt_channel_handle_t rx;
        rmt_encoder_handle_t encoder;
        uint8_t chan;                   // output channel number
        uint8_t gpio;
        uint8_t rx_sig;                 // GPIO matrix input signal of the RX channel
        uint8_t tx_len;                 // symbols in tx_symbols for this cycle
        bool have_frame;                // a real frame goes out this cycle (else the line just idles)
        bool rx_armed;
        bool reply_expected;            // count a missing or bad reply to the last frame as an error
        volatile bool tx_busy;          // cleared by the TX-done interrupt
        volatile bool listen;           // TX-done interrupt: release the line and connect the receiver
        volatile bool rx_done;          // set by the RX-done interrupt
        volatile uint8_t rx_count;      // symbols received
        uint16_t erpm;
        uint16_t erpm_errors;
        uint16_t erpm_clean_frames;
        uint32_t erpm_last_stats_ms;
        rmt_symbol_word_t tx_symbols[DSHOT_FRAME_BITS];
        rmt_symbol_word_t rx_symbols[BDSHOT_RX_SYMBOLS];
    };
    static dshot_chan dshot_chans[DSHOT_MAX_CHANNELS];
    // starts all DShot frames of a cycle together
    static rmt_sync_manager_handle_t dshot_sync;
#endif

    struct pwm_group {
        // SDK objects for the group
        uint8_t mcpwm_group_id;
        mcpwm_timer_handle_t h_timer;
        mcpwm_oper_handle_t h_oper;

        uint32_t rc_frequency; // frequency in Hz
        uint32_t ch_mask; // mask of channels in this group
        enum output_mode current_mode; // output mode (none, normal, brushed)
    };

    struct pwm_chan {
        // SDK objects for the channel
        mcpwm_cmpr_handle_t h_cmpr;
        mcpwm_gen_handle_t h_gen;
        pwm_group *group; // associated group

        uint8_t gpio_num; // associated GPIO number (always defined)
        int value; // output value in microseconds
#if HAL_ESP32_DSHOT_ENABLED
        dshot_chan *dshot; // set while the output is in a DShot mode (h_gen is then released)
#endif
    };

    uint32_t fast_channel_mask;

    uint32_t constrain_freq(pwm_group &group);

    esp_err_t set_group_mode(pwm_group &group);

    void write_int(uint8_t chan, uint16_t period_us);

    static pwm_group pwm_group_list[];
    static pwm_chan pwm_chan_list[];
    static const uint8_t max_channels;

    bool _corked;
    uint32_t _pending_mask;
    uint16_t _pending[12];
    uint16_t safe_pwm[12]; // pwm to use when safety is on

    // safety switch state
    AP_HAL::Util::safety_state safety_state;
    uint32_t safety_update_ms;
    uint8_t led_counter;
    int8_t safety_button_counter;
    uint8_t safety_press_count; // 0.1s units

    // mask of channels to allow when safety on
    uint32_t safety_mask;

    // update safety switch and LED
    void safety_update(void);


    bool _initialized;

#if HAL_ESP32_DSHOT_ENABLED
    struct DshotCommandPacket {
        uint8_t command;
        uint32_t cycle;
        uint8_t chan;
    };

    // main thread side
    uint32_t dshot_set_output_mode(uint32_t mask, enum output_mode &mode);
    void dshot_apply();
    void dshot_trigger();
    void mcpwm_attach_generator(pwm_chan &ch);

    // DShot thread (core 1): owns the RMT channels and sends every frame
    static void dshot_thread_trampoline(void *arg);
    void dshot_thread();
    void dshot_configure();
    bool dshot_setup_tx(dshot_chan &c, uint8_t chan);
    void dshot_free_chan(dshot_chan &c);
    void dshot_update_timing();
    void dshot_arm_timer();
    void dshot_send();
    void dshot_recover();
    static uint16_t create_dshot_packet(const uint16_t value, bool telem_request, bool bidir_telem);
    static bool dshot_tx_done_cb(rmt_channel_handle_t chan, const rmt_tx_done_event_data_t *edata, void *ctx);
    static void dshot_tick_cb(void *arg);

    TaskHandle_t _dshot_task;
    SemaphoreHandle_t _dshot_cfg_done;
    esp_timer_handle_t _dshot_timer;
    uint32_t _dshot_want_mask;      // outputs requested in a DShot mode
    enum output_mode _dshot_mode;   // one bit rate for all DShot outputs
    uint32_t _dshot_period_us = 1000;
    uint8_t _dshot_rate;            // frames per main loop, 0 for 1 kHz not tied to the loop
    uint8_t _dshot_cycle;           // frames sent since the last push()
    uint16_t _dshot_bit_ticks;
    uint32_t _dshot_min_gap_us;     // shortest time between the starts of two frames
    uint64_t _dshot_last_send_us;
    bool _force_trigger;

    ObjectBuffer<DshotCommandPacket> _dshot_command_queue{8};
    DshotCommandPacket _dshot_current_command;
    DshotEscType _dshot_esc_type;
    bool _disable_channel_mask_updates;
    uint32_t _telem_request_mask;
    uint32_t _reversible_mask;
    uint32_t _reversed_mask;
    uint32_t _active_escs_mask;
    uint32_t _bdshot_mask;          // outputs requested bidirectional

#ifdef HAL_WITH_BIDIR_DSHOT
    class BDShotTelem;

    bool bdshot_setup_rx(dshot_chan &c);
    void bdshot_free_rx(dshot_chan &c);
    void bdshot_collect(dshot_chan &c);
    uint32_t bdshot_decode_telemetry_packet(const rmt_symbol_word_t *symbols, uint8_t count) const;
    static uint32_t bdshot_decode_gcr_erpm(uint32_t value);
    void bdshot_decode_telemetry_from_erpm(uint16_t encodederpm, dshot_chan &c);
    static bool bdshot_rx_done_cb(rmt_channel_handle_t chan, const rmt_rx_done_event_data_t *edata, void *ctx);

    struct {
        uint8_t motor_poles;
        uint16_t bit_ticks;         // reply bit time (5/4 of the DShot bit rate)
        volatile uint32_t update_mask;
        rmt_receive_config_t rx_cfg;
        BDShotTelem *telem;
    } _bdshot;
#endif
#endif // HAL_ESP32_DSHOT_ENABLED

};

}
