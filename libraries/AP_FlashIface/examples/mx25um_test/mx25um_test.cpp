/*
  AP_FlashIface_MX25UM test for a board with an "mx25um" WSPI device (Nucleo-N657X0-Q):
  ID and CR2 read, erase/program/verify of a scratch block, 2 MB read time. Runs once.
*/
#include <AP_HAL/AP_HAL.h>

const AP_HAL::HAL& hal = AP_HAL::get_HAL();

#if !defined(HAL_HAS_WSPI_MX25UM)

void setup() { }

void loop()
{
    hal.console->printf("No mx25um WSPI device on this board\n");
    hal.scheduler->delay(1000);
}

#else

#include <GCS_MAVLink/GCS_Dummy.h>
#include <AP_SerialManager/AP_SerialManager.h>
#include <AP_BoardConfig/AP_BoardConfig.h>
#include <AP_FlashIface/AP_FlashIface.h>

void setup();
void loop();

GCS_Dummy _gcs;
static AP_SerialManager serial_manager;
static AP_BoardConfig board_config;
static AP_FlashIface_MX25UM flash;

// scratch block above the app slot and parameter storage (docs/stm32n6/boot.md NOR layout)
static const uint32_t SCRATCH_OFFSET = 0x400000;
// app slot, for the read time
static const uint32_t APP_OFFSET = 0x100000;
static const uint32_t APP_SIZE = 2UL * 1024 * 1024;

static uint8_t buf[AP_FlashIface_MX25UM::PAGE_SIZE];
static uint8_t rbuf[4096];

static bool erase_scratch()
{
    uint32_t delay_ms, timeout_ms;
    const uint32_t sector = SCRATCH_OFFSET / flash.get_sector_size();
    const uint32_t start_ms = AP_HAL::millis();
    if (!flash.start_sector_erase(sector, delay_ms, timeout_ms)) {
        hal.console->printf("erase command failed\n");
        return false;
    }
    while (flash.is_device_busy()) {
        if (AP_HAL::millis() - start_ms > timeout_ms) {
            hal.console->printf("erase timed out\n");
            return false;
        }
        hal.scheduler->delay(5);
    }
    const uint32_t elapsed_ms = AP_HAL::millis() - start_ms;
    const bool ok = !flash.last_erase_failed() && flash.verify_sector_erase(sector);
    hal.console->printf("erase 64 KB at 0x%lx: %s, %lu ms (E_FAIL %u)\n", (unsigned long)SCRATCH_OFFSET,
                        ok ? "OK" : "FAILED", (unsigned long)elapsed_ms, unsigned(flash.last_erase_failed()));
    return ok;
}

static bool program_scratch()
{
    const uint32_t start_us = AP_HAL::micros();
    for (uint32_t ofs = 0; ofs < flash.get_sector_size(); ofs += sizeof(buf)) {
        for (uint32_t i = 0; i < sizeof(buf); i++) {
            buf[i] = uint8_t((ofs + i) * 7 + (ofs >> 8));
        }
        uint32_t programming, delay_us, timeout_us;
        if (!flash.start_program_offset(SCRATCH_OFFSET + ofs, buf, sizeof(buf), programming, delay_us, timeout_us) ||
            programming != sizeof(buf)) {
            hal.console->printf("program failed at 0x%lx (P_FAIL or timeout)\n", (unsigned long)(SCRATCH_OFFSET + ofs));
            return false;
        }
    }
    const uint32_t elapsed_us = AP_HAL::micros() - start_us;
    for (uint32_t ofs = 0; ofs < flash.get_sector_size(); ofs += sizeof(buf)) {
        if (!flash.read(SCRATCH_OFFSET + ofs, rbuf, sizeof(buf))) {
            hal.console->printf("read back failed at 0x%lx\n", (unsigned long)(SCRATCH_OFFSET + ofs));
            return false;
        }
        for (uint32_t i = 0; i < sizeof(buf); i++) {
            if (rbuf[i] != uint8_t((ofs + i) * 7 + (ofs >> 8))) {
                hal.console->printf("mismatch at 0x%lx\n", (unsigned long)(SCRATCH_OFFSET + ofs + i));
                return false;
            }
        }
    }
    hal.console->printf("program and verify 64 KB: OK, program %lu us\n", (unsigned long)elapsed_us);
    return true;
}

static void read_time()
{
    const uint32_t start_us = AP_HAL::micros();
    for (uint32_t ofs = 0; ofs < APP_SIZE; ofs += sizeof(rbuf)) {
        if (!flash.read(APP_OFFSET + ofs, rbuf, sizeof(rbuf))) {
            hal.console->printf("read failed at 0x%lx\n", (unsigned long)(APP_OFFSET + ofs));
            return;
        }
    }
    hal.console->printf("read 2 MB: %lu us\n", (unsigned long)(AP_HAL::micros() - start_us));
}

static void run_test()
{
    if (!flash.init()) {
        hal.console->printf("init failed (reset and ID C2 80 3A)\n");
        return;
    }
    hal.console->printf("init OK, ID C2 80 3A\n");

    // CR2 0x0: SOPI/DOPI 00 = SPI mode; 0x40000000: DEFSOPI#/DEFDOPI# 11 = not burned (datasheet 9-3)
    uint8_t cr2_0 = 0, cr2_otp = 0;
    if (flash.read_cr2(0x00000000, cr2_0) && flash.read_cr2(0x40000000, cr2_otp)) {
        hal.console->printf("CR2[0x0]=0x%02x (%s) CR2[0x40000000]=0x%02x (%s)\n",
                            cr2_0, (cr2_0 & 0x3) == 0 ? "SPI" : "NOT SPI",
                            cr2_otp, (cr2_otp & 0x3) == 0x3 ? "OTP boot mode SPI" : "OTP BITS CHANGED");
    } else {
        hal.console->printf("CR2 read failed\n");
    }

    if (erase_scratch() && program_scratch()) {
        // leave the scratch block erased
        erase_scratch();
    }
    read_time();
}

void setup()
{
    board_config.init();
    serial_manager.init();
}

void loop()
{
    static bool done;
    if (!done) {
        // give the console time to connect
        hal.scheduler->delay(3000);
        hal.console->printf("\nmx25um_test\n");
        run_test();
        done = true;
    }
    hal.scheduler->delay(1000);
}

#endif

AP_HAL_MAIN();
