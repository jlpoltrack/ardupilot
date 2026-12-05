# Checks waiting for hardware

Everything here is unverified until run on a Nucleo-N657X0-Q. Add a line when a phase leaves something only the board can prove; tick it off with the date when done.

## Before the first power-up

- Boot jumpers for dev boot: JP2 at 2-3 (from ST's README, not the UM).
- Do not run ST examples that burn OTP fuses: build them with `NO_OTP_FUSE` (VDDIO3_HSLV is one-way).

## Phase 1 (ChibiOS on the chip)

- [ ] Image loads into AXISRAM over SWD in dev boot and reaches `main` (CubeProgrammer or ST's GDB server).
- [ ] Clock tree: CPU 600 MHz from HSE 48 MHz (MCO or timer measurement).
- [ ] ChibiOS RT test suite passes over USART1 VCP (PE5/PE6).
- [ ] FPU context switch with FP use in several threads (passes on QEMU); FPDSCR reads 0x00040000 after startup (QEMU always reads LTPSIZE 4, so only the board proves the crt0 fix).
- [ ] RT suite with ArduPilot's kernel debug options on the ALT port (passes on QEMU).
- [ ] Stack overflow in a thread reaches ArduPilot's non-fatal report (`PORT_ENABLE_THREAD_PSPLIM` FALSE; passes on QEMU).
- [ ] Idle WFI does not stop the system tick (LPEN bits). Phase 1 sets no sleep clocks: keep WFI in idle off until they are.
- [ ] Secure CPU reaches USART1/TIM2/GPIO through secure aliases with RIFSC at reset (Phase 1 relies on reading RM 6.3.2 / Table 79).
- [ ] DWT CYCCNT counts in secure state (all clock-setup timeouts use it); recheck when booting from flash with debug closed.
- [ ] HSE starts within the 2 ms delay (ST's example allows up to 100 ms).
- [ ] Red LED is on PG10 (from our notes only; green PG0 and blue PG8 confirmed by ST's headers).
- [ ] MPU has 16 regions on this silicon (MPU_TYPE.DREGION).
- [ ] Cache line size: read CCSIDR (assumed 32 bytes).
- [ ] DBGMCU IDCODE value on this silicon (ES_6).

## Phase 2 (DMA, MPU, caches)

- [ ] GPDMA and HPDMA move data into AXISRAM with RIF set (silent drop otherwise).
- [ ] Which RAMs each DMA reaches (not stated in RM).
- [ ] Non-cacheable MPU region behaves with D-cache on.

## Phase 3 onwards

- [ ] `Tools/scripts/stm32n6_devboot_load.sh` works in dev boot: CubeProgrammer HOTPLUG connect and halt, the RAMCFG read-backs show `SRAMSD` clear, `RCC_MEMENR` reads back with bits 0-3 and 10 set, the `.bin` verifies at 0x34200000, and `-g` starts it (takes MSP and PC from the vector table?). Never read AXISRAM3-7 before the enable: it freezes the system until a power cycle (RM0486 14).
- [ ] AXISRAM7 (CACHEAXI RAM) works as plain RAM with only `CACHEAXIRAMEN` set and `CACHEAXI_CR1.EN` 0 (RM says so; whether `CACHEAXIEN` in AHB5ENR is also needed is not stated). Only matters once the image passes 1792 KB.
- [ ] `stm32_clock_init()` switching AXISRAM3-6 on again leaves the code already loaded there intact, and switching the system bus clocks (sysd/IC11 feeds AXISRAM3-6) while running from them does not glitch.
- [ ] `SystemCoreClock` reads 600000000 once `main` runs (initialized data since the Phase 3 fix).
- [ ] IWDG starts with no RCC enable bit and a watchdog reset is reported as such (`RCC->RSR` flags, `watchdog.c`).
- [ ] ArduPilot boots and talks MAVLink over the VCP.
- [ ] ES_28 clock-mux restore makes software reset reliable.
- [ ] MX25UM51245G works through `AP_FlashIface` in octal DTR.
- [ ] Flash reads `C2 80 3A`, and CR2 0x40000000 shows the default-mode OTP bits unburned (powers up in 1-line).
- [ ] Highest XSPI 1-line clock without the HSLV fuse; 2 MB copy time.
- [ ] Boot ROM loads an unsigned (`-nk`) FSBL from flash.
