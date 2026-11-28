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
 * Code by Andrew Tridgell and Siddharth Bharat Purohit and David "Buzz" Bussenschutt
 */
#include <AP_HAL/AP_HAL.h>
#include <AP_Math/AP_Math.h>

#include "Util.h"

#include "RCOutput.h"

#include <AP_ROMFS/AP_ROMFS.h>
#include "SdCard.h"

#include <esp_timer.h>
#include <multi_heap.h>
#include <esp_heap_caps.h>

#include <stdlib.h>
#include <string.h>
#include "esp_log.h"
#include "esp_system.h"
#include "esp_heap_caps.h"
#include <AP_Common/ExpandingString.h>

#include "esp_mac.h"
#include "esp_attr.h"
#include <GCS_MAVLink/GCS_config.h>
#if HAL_GCS_ENABLED
#include <GCS_MAVLink/GCS.h>
#endif

extern const AP_HAL::HAL& hal;

using namespace ESP32;


/**
   how much free memory do we have in bytes.
*/
uint32_t Util::available_memory(void)
{
    // total free bytes, as ChibiOS reports: O(1). The largest free block walks the whole heap, and
    // AP_DAL reads this every EKF frame (3.6 % of core 0 in flight on the S3).
#if CONFIG_SPIRAM_USE_MALLOC
    // malloc() can use PSRAM, so count it (MALLOC_CAP_DEFAULT includes it)
    return heap_caps_get_free_size(MALLOC_CAP_DEFAULT);
#else
    // malloc() never uses PSRAM here, so callers checking room before an allocation must not count it
    return heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
#endif
}

// internal RAM headroom below which arming is refused; a new thread stack needs one contiguous block
#ifndef HAL_ESP32_MIN_INTERNAL_FREE
#define HAL_ESP32_MIN_INTERNAL_FREE 8192
#endif
#ifndef HAL_ESP32_MIN_INTERNAL_BLOCK
#define HAL_ESP32_MIN_INTERNAL_BLOCK 4096
#endif

static const uint32_t INTERNAL_CAPS = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;

void Util::mem_info(ExpandingString &str)
{
    struct {
        const char *name;
        uint32_t caps;
    } types[] = {
        { "internal", INTERNAL_CAPS },
        { "dma", MALLOC_CAP_DMA },
        { "psram", MALLOC_CAP_SPIRAM },
    };
    str.printf("type     free     min_free largest\n");
    for (const auto &t : types) {
        str.printf("%-8s %-8u %-8u %u\n", t.name,
                   (unsigned)heap_caps_get_free_size(t.caps),
                   (unsigned)heap_caps_get_minimum_free_size(t.caps),
                   (unsigned)heap_caps_get_largest_free_block(t.caps));
    }
}

bool Util::arming_checks(size_t buflen, char *buffer) const
{
    const uint32_t free_bytes = heap_caps_get_free_size(INTERNAL_CAPS);
    const uint32_t largest = heap_caps_get_largest_free_block(INTERNAL_CAPS);
    if (free_bytes < HAL_ESP32_MIN_INTERNAL_FREE || largest < HAL_ESP32_MIN_INTERNAL_BLOCK) {
        hal.util->snprintf(buffer, buflen, "Low internal RAM: %u free, largest block %u",
                           (unsigned)free_bytes, (unsigned)largest);
        return false;
    }
    return true;
}

// 1 Hz from the storage thread: warn once if internal RAM ever drops below the arming threshold
void Util::memory_check()
{
    if (_low_memory_warned) {
        return;
    }
    const uint32_t min_free = heap_caps_get_minimum_free_size(INTERNAL_CAPS);
    if (min_free < HAL_ESP32_MIN_INTERNAL_FREE) {
        _low_memory_warned = true;
#if HAL_GCS_ENABLED
        GCS_SEND_TEXT(MAV_SEVERITY_WARNING, "Internal RAM low: min %u bytes free", (unsigned)min_free);
#endif
    }
}

/*
    Special Allocation Routines
*/

void* Util::malloc_type(size_t size, AP_HAL::Util::Memory_Type mem_type)
{

    // https://docs.espressif.com/projects/esp-idf/en/v4.0.2/api-reference/system/mem_alloc.html
    // esp32 has DRAM, IRAM and D/IRAM that can be used as either

    /*
    DRAM (Data RAM) is memory used to hold data. This is the most common kind of memory accessed as heap.

    IRAM (Instruction RAM) usually holds executable data only. If accessed as generic memory, all accesses must be 32-bit aligned.

    D/IRAM is RAM which can be used as either Instruction or Data RAM.
    */

    //The ESP-IDF malloc() implementation internally calls heap_caps_malloc(size, MALLOC_CAP_8BIT) in order to allocate DRAM that is byte-addressable.

    //For most purposes, the standard libc malloc() and free() functions can be used for heap allocation without any special consideration.
    //	return malloc(size);

    switch (mem_type) {
    case AP_HAL::Util::MEM_DMA_SAFE:
        return heap_caps_calloc(1, size, MALLOC_CAP_DMA);
    case AP_HAL::Util::MEM_FAST:
        // hot data (the EKF cores): internal RAM, falling back to anywhere rather than failing
        if (void *p = heap_caps_calloc(1, size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)) {
            return p;
        }
        return heap_caps_calloc(1, size, MALLOC_CAP_8BIT);
    case AP_HAL::Util::MEM_FILESYSTEM:
    default:
        // malloc policy: PSRAM above CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL when SPIRAM_USE_MALLOC is set
        return calloc(1, size);
    }
}

void Util::free_type(void *ptr, size_t size, AP_HAL::Util::Memory_Type mem_type)
{
    if (ptr != NULL) {
        heap_caps_free(ptr);
    }
}


/*
  get safety switch state
 */
Util::safety_state Util::safety_switch_state(void)
{

#if HAL_USE_PWM == TRUE
    return ((RCOutput *)hal.rcout)->_safety_switch_state();
#else
    return SAFETY_NONE;
#endif
}

#ifdef HAL_PWM_ALARM
struct Util::ToneAlarmPwmGroup Util::_toneAlarm_pwm_group = HAL_PWM_ALARM;

bool Util::toneAlarm_init()
{
    _toneAlarm_pwm_group.pwm_cfg.period = 1000;
    pwmStart(_toneAlarm_pwm_group.pwm_drv, &_toneAlarm_pwm_group.pwm_cfg);

    return true;
}

void Util::toneAlarm_set_buzzer_tone(float frequency, float volume, uint32_t duration_ms)
{
    if (is_zero(frequency) || is_zero(volume)) {
        pwmDisableChannel(_toneAlarm_pwm_group.pwm_drv, _toneAlarm_pwm_group.chan);
    } else {
        pwmChangePeriod(_toneAlarm_pwm_group.pwm_drv,
                        roundf(_toneAlarm_pwm_group.pwm_cfg.frequency/frequency));

        pwmEnableChannel(_toneAlarm_pwm_group.pwm_drv, _toneAlarm_pwm_group.chan, roundf(volume*_toneAlarm_pwm_group.pwm_cfg.frequency/frequency)/2);
    }
}
#endif // HAL_PWM_ALARM

/*
  set HW RTC in UTC microseconds
*/
void Util::set_hw_rtc(uint64_t time_utc_usec)
{
    //stm32_set_utc_usec(time_utc_usec);
}

/*
  get system clock in UTC microseconds
*/
uint64_t Util::get_hw_rtc() const
{
    return esp_timer_get_time();
}

#if !defined(HAL_NO_FLASH_SUPPORT) && !defined(HAL_NO_ROMFS_SUPPORT)

#if !HAL_GCS_ENABLED
#define Debug(fmt, args ...)  do { hal.console->printf(fmt, ## args); } while (0)
#else
#include <GCS_MAVLink/GCS.h>
#define Debug(fmt, args ...)  do { GCS_SEND_TEXT(MAV_SEVERITY_INFO, fmt, ## args); } while (0)
#endif

Util::FlashBootloader Util::flash_bootloader()
{
    //    ....esp32 too
    return FlashBootloader::FAIL;
}
#endif // !HAL_NO_FLASH_SUPPORT && !HAL_NO_ROMFS_SUPPORT

/*
  display system identifier - board type and serial number
 */


bool Util::get_system_id(char buf[50])
{
    //uint8_t serialid[12];
    char board_name[] = HAL_ESP32_BOARD_NAME" ";

    uint8_t base_mac_addr[6] = {0};
    esp_err_t ret = esp_efuse_mac_get_custom(base_mac_addr);
    if (ret != ESP_OK) {
        ret = esp_efuse_mac_get_default(base_mac_addr);
    }

    char board_mac[20] = "                   ";
    snprintf(board_mac,20, "%x %x %x %x %x %x",
             base_mac_addr[0], base_mac_addr[1], base_mac_addr[2], base_mac_addr[3], base_mac_addr[4], base_mac_addr[5]);

    // null terminate both
    //board_name[13] = 0;
    board_mac[19] = 0;

    // tack strings together
    snprintf(buf, 40, "%s %s", board_name, board_mac);
    // and null terminate that too..
    buf[39] = 0;
    return true;
}

bool Util::get_system_id_unformatted(uint8_t buf[], uint8_t &len)
{
    uint8_t base_mac_addr[6] = {0};
    esp_err_t ret = esp_efuse_mac_get_custom(base_mac_addr);
    if (ret != ESP_OK) {
        ret = esp_efuse_mac_get_default(base_mac_addr);
    }

    len = MIN(len, ARRAY_SIZE(base_mac_addr));
    memcpy(buf, (const void *)base_mac_addr, len);

    return true;
}

namespace {
struct PersistentStore {
    uint32_t magic;
    uint32_t size;
    AP_HAL::Util::PersistentData data;
};
// survives software, panic and watchdog resets; garbage after power-on, hence the magic
RTC_NOINIT_ATTR PersistentStore rtc_persistent;
const uint32_t PERSISTENT_MAGIC = 0x41505044;
}

// return true if the reason for the reboot was a watchdog reset
bool Util::was_watchdog_reset() const
{
    return _was_watchdog_reset;
}

// call once, early in boot, before anything reads was_watchdog_reset()
void Util::persistent_data_load()
{
    const esp_reset_reason_t reason = esp_reset_reason();
    _was_watchdog_reset = reason == ESP_RST_PANIC
                          || reason == ESP_RST_INT_WDT
                          || reason == ESP_RST_TASK_WDT
                          || reason == ESP_RST_WDT
                          || reason == ESP_RST_CPU_LOCKUP;
    if (_was_watchdog_reset && rtc_persistent.magic == PERSISTENT_MAGIC &&
        rtc_persistent.size == sizeof(rtc_persistent.data)) {
        persistent_data = rtc_persistent.data;
        last_persistent_data = persistent_data;
    } else {
        // kept valid after a watchdog reset, so a second reset before the next save still restores it
        rtc_persistent.magic = 0;
    }
}

// called at 10 Hz from a core-1 thread, so it still runs while the main loop is stuck
void Util::persistent_data_save()
{
    rtc_persistent.data = persistent_data;
    rtc_persistent.size = sizeof(rtc_persistent.data);
    rtc_persistent.magic = PERSISTENT_MAGIC;
}

/*
  display stack usage as text buffer for @SYS/threads.txt
 */
void Util::thread_info(ExpandingString &str)
{
    // a header to allow for machine parsers to determine format
    str.printf("ThreadsV1\n");

    //    char buffer[1024];
    //    vTaskGetRunTimeStats(buffer);
    //    snprintf(buf, bufsize,"\n\n%s\n", buffer);
}


