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
 * Code by Bayu Laksono
 */

#include "GPIO.h"

#include "hal/gpio_types.h"
#include "driver/gpio.h"
#include "esp_timer.h"

using namespace ESP32;

extern const AP_HAL::HAL& hal;

// guards the interrupt slots between tasks and the GPIO interrupt (either core)
static portMUX_TYPE irq_lock = portMUX_INITIALIZER_UNLOCKED;

// shut a pin off above 100k interrupts/s (10k per 100 ms), as the ChibiOS HAL does
#define GPIO_IRQ_FLOOD_COUNT 10000U
#define GPIO_IRQ_FLOOD_WINDOW_US 100000U

static gpio_num_t gpio_by_pin_num(uint8_t pin)
{
    if (pin < GPIO_NUM_MAX) {
        return (gpio_num_t)pin;
    }
    return GPIO_NUM_NC;
}

GPIO::GPIO()
{}

void GPIO::init()
{}

void GPIO::pinMode(uint8_t pin, uint8_t output)
{
    gpio_num_t g = gpio_by_pin_num(pin);
    gpio_mode_t target_mode = output ? GPIO_MODE_INPUT_OUTPUT : GPIO_MODE_INPUT;

    if (g != GPIO_NUM_NC &&
        _gpio_mode_cache[g] != target_mode) {

        gpio_config_t io_conf = {};
        io_conf.intr_type = GPIO_INTR_DISABLE;
        for (const auto &slot : _irq) {
            // keep an attached interrupt across a mode change
            if (slot.type != GPIO_INTR_DISABLE && slot.pin == pin) {
                io_conf.intr_type = (gpio_int_type_t)slot.type;
            }
        }
        io_conf.mode = target_mode;
        io_conf.pin_bit_mask = 1ULL<<g;
        io_conf.pull_down_en = output ? GPIO_PULLDOWN_DISABLE : GPIO_PULLDOWN_ENABLE;
        io_conf.pull_up_en = GPIO_PULLUP_DISABLE;
        gpio_config(&io_conf);
        _gpio_mode_cache[g] = target_mode;
    }
}

uint8_t GPIO::read(uint8_t pin)
{
    gpio_num_t g = gpio_by_pin_num(pin);
    if (g != GPIO_NUM_NC) {
        return gpio_get_level(g);
    }
    return 0;
}

void GPIO::write(uint8_t pin, uint8_t value)
{
    gpio_num_t g = gpio_by_pin_num(pin);
    if (g != GPIO_NUM_NC) {
        gpio_set_level(g, value);
    }
}

void GPIO::toggle(uint8_t pin)
{
    gpio_num_t g = gpio_by_pin_num(pin);
    if (g != GPIO_NUM_NC) {
        if (gpio_get_level(g)) {
            gpio_set_level(g, 0);
        }
        else {
            gpio_set_level(g, 1);
        }
    }
}

/* Alternative interface: */
AP_HAL::DigitalSource* GPIO::channel(uint16_t pin) {
    gpio_num_t g = gpio_by_pin_num(pin);
    if (g != GPIO_NUM_NC) {
        return NEW_NOTHROW DigitalSource(pin);
    }
    return nullptr;
}

/*
  handler for every attached pin, run by the IDF GPIO interrupt service
  with the pin's slot as argument
 */
static void IRAM_ATTR gpio_irq_handler(void *arg)
{
    const uint32_t now = esp_timer_get_time();
    GPIO::IrqSlot *slot = (GPIO::IrqSlot *)arg;

    portENTER_CRITICAL_ISR(&irq_lock);
    if (slot->type == GPIO_INTR_DISABLE) {
        // detached while this interrupt was pending
        portEXIT_CRITICAL_ISR(&irq_lock);
        return;
    }
    if (now - slot->window_start_us >= GPIO_IRQ_FLOOD_WINDOW_US) {
        slot->window_start_us = now;
        slot->count = 0;
    }
    if (++slot->count > GPIO_IRQ_FLOOD_COUNT) {
        // a floating or noisy input: stop it before it starves this core
        gpio_intr_disable((gpio_num_t)slot->pin);
        slot->flooded = true;
        portEXIT_CRITICAL_ISR(&irq_lock);
        return;
    }
    if (slot->waiter != nullptr) {
        // given under the lock so wait_pin() cannot delete the semaphore meanwhile
        BaseType_t woken = pdFALSE;
        xSemaphoreGiveFromISR(slot->waiter, &woken);
        portEXIT_CRITICAL_ISR(&irq_lock);
        portYIELD_FROM_ISR_ARG(woken);
        return;
    }
    const AP_HAL::GPIO::irq_handler_fn_t fn = slot->fn;
    const AP_HAL::Proc proc = slot->proc;
    const uint8_t pin = slot->pin;
    portEXIT_CRITICAL_ISR(&irq_lock);

    if (fn) {
        fn(pin, gpio_get_level((gpio_num_t)pin) != 0, now);
    } else if (proc != nullptr) {
        proc();
    }
}

/*
  attach one of a functor, a plain function or a wait_pin() semaphore to a
  pin, or detach whatever is attached when all three are null
 */
bool GPIO::set_interrupt(uint8_t pin, irq_handler_fn_t fn, AP_HAL::Proc proc,
                         SemaphoreHandle_t waiter, INTERRUPT_TRIGGER_TYPE mode)
{
    const gpio_num_t g = gpio_by_pin_num(pin);
    if (g == GPIO_NUM_NC) {
        return false;
    }

    if (!fn && proc == nullptr && waiter == nullptr) {
        for (auto &slot : _irq) {
            if (slot.type == GPIO_INTR_DISABLE || slot.pin != pin) {
                continue;
            }
            // removing the handler also masks the pin's interrupt
            gpio_isr_handler_remove(g);
            gpio_set_intr_type(g, GPIO_INTR_DISABLE);
            portENTER_CRITICAL(&irq_lock);
            slot = {};
            portEXIT_CRITICAL(&irq_lock);
        }
        return true;
    }

    gpio_int_type_t type;
    switch (mode) {
    case INTERRUPT_FALLING:
        type = GPIO_INTR_NEGEDGE;
        break;
    case INTERRUPT_RISING:
        type = GPIO_INTR_POSEDGE;
        break;
    case INTERRUPT_BOTH:
        type = GPIO_INTR_ANYEDGE;
        break;
    default:
        return false;
    }

    if (!_isr_service_installed) {
        // the shared GPIO interrupt is served on the core of the first caller
        const esp_err_t err = gpio_install_isr_service(0);
        if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
            return false;
        }
        _isr_service_installed = true;
    }

    // claim a free slot, unless the pin already has a handler
    IrqSlot *slot = nullptr;
    portENTER_CRITICAL(&irq_lock);
    for (auto &s : _irq) {
        if (s.type == GPIO_INTR_DISABLE) {
            if (slot == nullptr) {
                slot = &s;
            }
        } else if (s.pin == pin) {
            slot = nullptr;
            break;
        }
    }
    if (slot != nullptr) {
        slot->fn = fn;
        slot->proc = proc;
        slot->waiter = waiter;
        slot->window_start_us = 0;
        slot->count = 0;
        slot->pin = pin;
        slot->flooded = false;
        slot->type = type;
    }
    portEXIT_CRITICAL(&irq_lock);
    if (slot == nullptr) {
        return false;
    }

    // adding the handler unmasks the pin's interrupt
    if (gpio_set_intr_type(g, type) != ESP_OK ||
        gpio_isr_handler_add(g, gpio_irq_handler, slot) != ESP_OK) {
        portENTER_CRITICAL(&irq_lock);
        *slot = {};
        portEXIT_CRITICAL(&irq_lock);
        return false;
    }
    return true;
}

bool GPIO::attach_interrupt(uint8_t pin, irq_handler_fn_t fn, INTERRUPT_TRIGGER_TYPE mode)
{
    return set_interrupt(pin, fn, nullptr, nullptr, mode);
}

bool GPIO::attach_interrupt(uint8_t pin, AP_HAL::Proc proc, INTERRUPT_TRIGGER_TYPE mode)
{
    return set_interrupt(pin, nullptr, proc, nullptr, mode);
}

bool GPIO::wait_pin(uint8_t pin, INTERRUPT_TRIGGER_TYPE mode, uint32_t timeout_us)
{
    StaticSemaphore_t storage;
    const SemaphoreHandle_t sem = xSemaphoreCreateBinaryStatic(&storage);

    // fails if the pin already has a handler or another waiter
    if (!set_interrupt(pin, nullptr, nullptr, sem, mode)) {
        vSemaphoreDelete(sem);
        return false;
    }

    TickType_t ticks = portMAX_DELAY;
    if (timeout_us != 0) {
        ticks = pdMS_TO_TICKS(timeout_us / 1000U + ((timeout_us % 1000U) != 0 ? 1U : 0U));
    }
    const bool changed = xSemaphoreTake(sem, ticks) == pdTRUE;

    set_interrupt(pin, nullptr, nullptr, nullptr, INTERRUPT_NONE);
    vSemaphoreDelete(sem);
    return changed;
}

bool GPIO::arming_checks(size_t buflen, char *buffer) const
{
    for (const auto &slot : _irq) {
        if (slot.flooded) {
            hal.util->snprintf(buffer, buflen, "Pin %u disabled (ISR flood)", slot.pin);
            return false;
        }
    }
    return true;
}

bool GPIO::usb_connected(void)
{
    return false;
}

DigitalSource::DigitalSource(uint8_t pin) :
    _pin(pin)
{}

void DigitalSource::mode(uint8_t output)
{
    hal.gpio->pinMode(_pin, output);
}

uint8_t DigitalSource::read() {
    return hal.gpio->read(_pin);
}

void DigitalSource::write(uint8_t value) {
    hal.gpio->write(_pin, value);
}

void DigitalSource::toggle() {
    hal.gpio->toggle(_pin);
}
