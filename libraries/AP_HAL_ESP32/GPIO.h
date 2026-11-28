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

#pragma once

#include <AP_HAL/AP_HAL.h>
#include "hal/gpio_types.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

// number of pins that can have an interrupt handler at the same time
#ifndef HAL_ESP32_GPIO_IRQ_MAX
#define HAL_ESP32_GPIO_IRQ_MAX 8
#endif

class ESP32::GPIO : public AP_HAL::GPIO {
public:
    GPIO();
    void    init() override;
    void    pinMode(uint8_t pin, uint8_t output) override;
    uint8_t read(uint8_t pin) override;
    void    write(uint8_t pin, uint8_t value) override;
    void    toggle(uint8_t pin) override;

    /* Alternative interface: */
    AP_HAL::DigitalSource* channel(uint16_t n) override;

    /* Interrupt interface; a null handler detaches */
    bool    attach_interrupt(uint8_t pin,
                             irq_handler_fn_t fn,
                             INTERRUPT_TRIGGER_TYPE mode) override;
    bool    attach_interrupt(uint8_t pin,
                             AP_HAL::Proc proc,
                             INTERRUPT_TRIGGER_TYPE mode) override;

    /* block until the pin changes; a timeout of 0 waits forever, others round up to a tick */
    bool    wait_pin(uint8_t pin, INTERRUPT_TRIGGER_TYPE mode, uint32_t timeout_us) override;

    /* fails while a pin is shut off after an interrupt flood */
    bool    arming_checks(size_t buflen, char *buffer) const override;

    /* return true if USB cable is connected */
    bool    usb_connected(void) override;

    struct IrqSlot {
        irq_handler_fn_t fn;
        AP_HAL::Proc proc;
        SemaphoreHandle_t waiter;   // wait_pin() caller
        uint32_t window_start_us;   // flood detection
        uint16_t count;
        uint8_t pin;
        uint8_t type;               // gpio_int_type_t, GPIO_INTR_DISABLE when the slot is free
        bool flooded;
    };

private:
    /* inits with GPIO_MODE_DISABLE, which is safe */
    gpio_mode_t _gpio_mode_cache[GPIO_NUM_MAX];

    IrqSlot _irq[HAL_ESP32_GPIO_IRQ_MAX];
    bool _isr_service_installed;

    bool set_interrupt(uint8_t pin, irq_handler_fn_t fn, AP_HAL::Proc proc,
                       SemaphoreHandle_t waiter, INTERRUPT_TRIGGER_TYPE mode);
};

class ESP32::DigitalSource : public AP_HAL::DigitalSource {
public:
    DigitalSource(uint8_t pin);
    void    mode(uint8_t output) override;
    uint8_t read() override;
    void    write(uint8_t value) override;
    void    toggle() override;
private:
    uint8_t _pin;
};
