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

#include <AP_HAL/AP_HAL.h>
#include <AP_HAL_Empty/AP_HAL_Empty_Private.h>

#include "HAL_ESP32_Class.h"
#include "Scheduler.h"
#include "I2CDevice.h"
#include "SPIDevice.h"
#include "UARTDriver.h"
#include "WiFiDriver.h"
#include "WiFiUdpDriver.h"
#include "RCInput.h"
#include "RCOutput.h"
#include "GPIO.h"
#include "Storage.h"
#include "AnalogIn.h"
#include "Util.h"
#include "CANIface.h"
#if AP_SIM_ENABLED
#include <AP_HAL/SIMState.h>
#endif

static ESP32::UARTDriver cons(0);
#ifdef HAL_ESP32_WIFI
#if HAL_ESP32_WIFI == 1
static ESP32::WiFiDriver serial1Driver; //tcp, client should connect to 192.168.4.1 port 5760
#elif HAL_ESP32_WIFI == 2
static ESP32::WiFiUdpDriver serial1Driver; //udp
#else
static Empty::UARTDriver serial1Driver;
#endif
#else
static Empty::UARTDriver serial1Driver;
#endif
static ESP32::UARTDriver serial2Driver(2);
static ESP32::UARTDriver serial3Driver(1);
static Empty::UARTDriver serial4Driver;
static Empty::UARTDriver serial5Driver;
static Empty::UARTDriver serial6Driver;
static Empty::UARTDriver serial7Driver;
static Empty::UARTDriver serial8Driver;
static Empty::UARTDriver serial9Driver;

#include "SimUARTDriver.h"
#if HAL_ESP32_SIM_SERIAL_ENABLED
// SIM-on-hardware: the SERIALn ports the hwdef names are virtual UARTs to SITL device models
#ifdef HAL_ESP32_SIM_SERIAL_GPS
static ESP32::SimUARTDriver simSerialGPS(ESP32::SimUARTDriver::Device::GPS, 230400);
#endif
#ifdef HAL_ESP32_SIM_SERIAL_CRSF
static ESP32::SimUARTDriver simSerialCRSF(ESP32::SimUARTDriver::Device::CRSF, 416666);
#endif
static AP_HAL::UARTDriver *sim_serial(uint8_t sernum, AP_HAL::UARTDriver *driver)
{
#ifdef HAL_ESP32_SIM_SERIAL_GPS
    if (sernum == HAL_ESP32_SIM_SERIAL_GPS) {
        return &simSerialGPS;
    }
#endif
#ifdef HAL_ESP32_SIM_SERIAL_CRSF
    if (sernum == HAL_ESP32_SIM_SERIAL_CRSF) {
        return &simSerialCRSF;
    }
#endif
    return driver;
}
#define ESP32_SERIAL_DRIVER(sernum, driver) sim_serial(sernum, driver)
#else
#define ESP32_SERIAL_DRIVER(sernum, driver) (driver)
#endif  // HAL_ESP32_SIM_SERIAL_ENABLED

#if HAL_WITH_DSP
static Empty::DSP dspDriver;
#endif

static ESP32::I2CDeviceManager i2cDeviceManager;
#if AP_SIM_ENABLED && defined(HAL_ESP32_SIM_SPI_DEVICES)
// SIM-on-hardware: SPI devices are SITL chip models (SimSPIDevice.h)
#include "SimSPIDevice.h"
static ESP32::SimSPIDeviceManager spiDeviceManager;
#elif defined(HAL_ESP32_SPI_BUSES)
static ESP32::SPIDeviceManager spiDeviceManager;
#else
static Empty::SPIDeviceManager spiDeviceManager;
#endif
#if AP_HAL_ANALOGIN_ENABLED
static ESP32::AnalogIn analogIn;
#else
static Empty::AnalogIn analogIn;
#endif
#ifdef HAL_USE_EMPTY_STORAGE
static Empty::Storage storageDriver;
#else
static ESP32::Storage storageDriver;
#endif
static ESP32::GPIO gpioDriver;
#if AP_SIM_ENABLED && !HAL_ESP32_DSHOT_ENABLED
extern const AP_HAL::HAL& hal;
// SIM-on-hardware: outputs go to the simulated motors, as AP_HAL_ChibiOS does
// (a DShot board uses ESP32::RCOutput, which also feeds the simulator and honours SIM_OH_MASK)
class SimRCOutput : public Empty::RCOutput {
    void write(uint8_t ch, uint16_t period_us) override {
        if (ch < ARRAY_SIZE(hal.simstate->pwm_output)) {
            hal.simstate->pwm_output[ch] = period_us;
        }
    }
    uint16_t read(uint8_t ch) override {
        return ch < ARRAY_SIZE(hal.simstate->pwm_output) ? hal.simstate->pwm_output[ch] : 0;
    }
    void read(uint16_t* period_us, uint8_t len) override {
        for (uint8_t i = 0; i < len; i++) {
            period_us[i] = read(i);
        }
    }
};
static SimRCOutput rcoutDriver;
#else
static ESP32::RCOutput rcoutDriver;
#endif
static ESP32::RCInput rcinDriver;
static ESP32::Scheduler schedulerInstance;
static ESP32::Util utilInstance;
static Empty::OpticalFlow opticalFlowDriver;
static Empty::Flash flashDriver;

#if HAL_NUM_CAN_IFACES > 0
// filled in by AP_CANManager for each interface that has a driver configured
static ESP32::CANIface* canDrivers[HAL_NUM_CAN_IFACES];
#endif

#if AP_SIM_ENABLED
static AP_HAL::SIMState xsimstate;
#endif

extern const AP_HAL::HAL& hal;

HAL_ESP32::HAL_ESP32() :
    AP_HAL::HAL(
        &cons, //Console/mavlink
        ESP32_SERIAL_DRIVER(1, &serial1Driver), //Telem 1
        ESP32_SERIAL_DRIVER(2, &serial2Driver), //Telem 2
        ESP32_SERIAL_DRIVER(3, &serial3Driver), //GPS 1
        ESP32_SERIAL_DRIVER(4, &serial4Driver), //GPS 2
        ESP32_SERIAL_DRIVER(5, &serial5Driver), //Extra 1
        ESP32_SERIAL_DRIVER(6, &serial6Driver), //Extra 2
        ESP32_SERIAL_DRIVER(7, &serial7Driver), //Extra 3
        ESP32_SERIAL_DRIVER(8, &serial8Driver), //Extra 4
        ESP32_SERIAL_DRIVER(9, &serial9Driver), //Extra 5
        &i2cDeviceManager,
        &spiDeviceManager,
        nullptr,
        &analogIn,
        &storageDriver,
        &cons,
        &gpioDriver,
        &rcinDriver,
        &rcoutDriver,
        &schedulerInstance,
        &utilInstance,
        &opticalFlowDriver,
        &flashDriver,
#if AP_SIM_ENABLED
        &xsimstate,
#endif
#if HAL_WITH_DSP
        &dspDriver,
#endif
#if HAL_NUM_CAN_IFACES > 0
        (AP_HAL::CANIface**)canDrivers
#else
        nullptr
#endif
    )
{}

void HAL_ESP32::run(int argc, char * const argv[], Callbacks* callbacks) const
{
#if AP_SIM_ENABLED
    AP::sitl()->init();
#endif  // AP_SIM_ENABLED

    ((ESP32::Scheduler *)hal.scheduler)->set_callbacks(callbacks);
    hal.scheduler->init();
}

void AP_HAL::init()
{
}

