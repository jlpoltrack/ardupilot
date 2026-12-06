/*
    ChibiOS - Copyright (C) 2006..2018 Giovanni Di Sirio

    Licensed under the Apache License, Version 2.0 (the "License");
    you may not use this file except in compliance with the License.
    You may obtain a copy of the License at

        http://www.apache.org/licenses/LICENSE-2.0

    Unless required by applicable law or agreed to in writing, software
    distributed under the License is distributed on an "AS IS" BASIS,
    WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
    See the License for the specific language governing permissions and
    limitations under the License.
*/
/*
  this header is modelled on the one for the Nucleo144 N657X0 demo from ChibiOS
 */
#pragma once

/*
 * STM32N6xx drivers configuration.
 * The following settings override the default settings present in
 * the various device driver implementation headers.
 * Note that the settings for each driver only have effect if the whole
 * driver is enabled in halconf.h.
 *
 * IRQ priorities:
 * 14...0       Lowest...Highest, 15 is reserved for PendSV by the ARMv8-M port.
 */

#ifndef MCUCONF_H
#define MCUCONF_H

/*
 * HAL driver general settings.
 */
#define STM32_NO_INIT                       FALSE

/*
 * PWR settings, external core supply and VOS low (CPU up to 600MHz).
 */
#define STM32_PWR_SUPPLY                    STM32_PWR_SUPPLY_EXTERNAL
#define STM32_VOS                           STM32_VOS_LOW
#define STM32_IOCOMP_WORKAROUND             TRUE

/*
 * Clock settings.
 * PLL1 1200MHz, CPU 600MHz (IC1), buses 400MHz (IC2), HCLK and PCLKx 200MHz,
 * timers 400MHz.
 */
#if STM32_HSECLK == 48000000U
#define STM32_HSE_ENABLED                   TRUE
#define STM32_PLL1SEL                       STM32_PLL1SEL_HSE
#define STM32_PLL1_DIVM                     4
#define STM32_PLL1_DIVN                     100
#else
#error "Unsupported HSE clock"
#endif

#define STM32_HSE_STABILIZATION_TIME        2000U
#define STM32_PLL1_ENABLED                  TRUE
#define STM32_PLL1_PDIV1                    1
#define STM32_PLL1_PDIV2                    1
#define STM32_IC1_DIV                       2
#define STM32_IC2_DIV                       3
#define STM32_IC6_DIV                       4
#define STM32_IC11_DIV                      3
#define STM32_CPUSW                         STM32_CPUSW_IC1
#define STM32_SYSSW                         STM32_SYSSW_IC2_IC6_IC11
#define STM32_HPRE                          STM32_HPRE_DIV2
#define STM32_TIMPRE                        STM32_TIMPRE_DIV1

/*
 * Peripherals clock sources, HSI as PCLK is above the 100MHz UART limit.
 */
#define STM32_USART1SEL                     STM32_UARTSEL_HSI
#define STM32_USART2SEL                     STM32_UARTSEL_HSI
#define STM32_USART3SEL                     STM32_UARTSEL_HSI
#define STM32_UART4SEL                      STM32_UARTSEL_HSI
#define STM32_UART5SEL                      STM32_UARTSEL_HSI
#define STM32_USART6SEL                     STM32_UARTSEL_HSI
#define STM32_UART7SEL                      STM32_UARTSEL_HSI
#define STM32_UART8SEL                      STM32_UARTSEL_HSI
#define STM32_UART9SEL                      STM32_UARTSEL_HSI
#define STM32_USART10SEL                    STM32_UARTSEL_HSI
#define STM32_LPUART1SEL                    STM32_UARTSEL_HSI

/*
 * I2C and SPI kernel clocks from HSI (64MHz): valid for all instances (PCLK
 * is above the 133MHz SPI4/5 limit), exact SPI rates, I2C TIMINGR assume it.
 */
#define STM32_I2C1SEL                       STM32_I2CSEL_HSI
#define STM32_I2C2SEL                       STM32_I2CSEL_HSI
#define STM32_I2C3SEL                       STM32_I2CSEL_HSI
#define STM32_I2C4SEL                       STM32_I2CSEL_HSI
#define STM32_SPI1SEL                       STM32_SPISEL_HSI
#define STM32_SPI2SEL                       STM32_SPISEL_HSI
#define STM32_SPI3SEL                       STM32_SPISEL_HSI
#define STM32_SPI4SEL                       STM32_SPISEL_HSI
#define STM32_SPI5SEL                       STM32_SPISEL_HSI
#define STM32_SPI6SEL                       STM32_SPISEL_HSI

/*
 * ADC kernel clock HSI / 2 = 32MHz, below the 70MHz limit (DS14791 table 98).
 */
#define STM32_ADC12SEL                      STM32_ADC12SEL_HSI
#define STM32_ADC12PRE                      2U

/*
 * FDCAN kernel clock IC19 = PLL1 / 15 = 80MHz, the clock CANFDIface expects.
 */
#define STM32_IC19_DIV                      15
#define STM32_FDCANSEL                      STM32_FDCANSEL_IC19

/*
 * XSPI2 (boot NOR on port 2, XSPIM in its direct-mode default): kernel clock
 * IC3 = PLL1 / 24 = 50MHz, 1-line SDR without the HSLV_VDDIO3 fuse.
 */
#define STM32_IC3_DIV                       24
#define STM32_XSPI2SEL                      STM32_XSPISEL_IC3
#if defined(STM32_WSPI_USE_XSPI2) && STM32_WSPI_USE_XSPI2 && defined(HAL_XSPI2_CLK)
#define STM32_WSPI_XSPI2_PRESCALER_VALUE    (STM32_XSPI2CLK / HAL_XSPI2_CLK)
#endif

/*
 * Memory settings, AXISRAM3..6 are off after reset and hold the RAM image.
 */
#define STM32_AXISRAM3_ENABLED              TRUE
#define STM32_AXISRAM4_ENABLED              TRUE
#define STM32_AXISRAM5_ENABLED              TRUE
#define STM32_AXISRAM6_ENABLED              TRUE

/*
 * MPU region for DMA buffers and DMA3 link lists: AHBSRAM1/2, non-cacheable (board.c).
 */
#define STM32_NOCACHE_MPU_REGION_1          MPU_REGION_5
#define STM32_NOCACHE_MPU_REGION_1_BASE     0x38000000U
#define STM32_NOCACHE_MPU_REGION_1_LIMIT    0x38007FFFU

/*
 * IRQ system settings.
 */
#define STM32_IRQ_EXTI0_PRIORITY            6
#define STM32_IRQ_EXTI1_PRIORITY            6
#define STM32_IRQ_EXTI2_PRIORITY            6
#define STM32_IRQ_EXTI3_PRIORITY            6
#define STM32_IRQ_EXTI4_PRIORITY            6
#define STM32_IRQ_EXTI5_PRIORITY            6
#define STM32_IRQ_EXTI6_PRIORITY            6
#define STM32_IRQ_EXTI7_PRIORITY            6
#define STM32_IRQ_EXTI8_PRIORITY            6
#define STM32_IRQ_EXTI9_PRIORITY            6
#define STM32_IRQ_EXTI10_PRIORITY           6
#define STM32_IRQ_EXTI11_PRIORITY           6
#define STM32_IRQ_EXTI12_PRIORITY           6
#define STM32_IRQ_EXTI13_PRIORITY           6
#define STM32_IRQ_EXTI14_PRIORITY           6
#define STM32_IRQ_EXTI15_PRIORITY           6

#define STM32_IRQ_I2C1_PRIORITY             5
#define STM32_IRQ_I2C2_PRIORITY             5
#define STM32_IRQ_I2C3_PRIORITY             5
#define STM32_IRQ_I2C4_PRIORITY             5

#define STM32_IRQ_SDMMC1_PRIORITY           9
#define STM32_IRQ_SDMMC2_PRIORITY           9

#define STM32_IRQ_SPI1_PRIORITY             10
#define STM32_IRQ_SPI2_PRIORITY             10
#define STM32_IRQ_SPI3_PRIORITY             10
#define STM32_IRQ_SPI4_PRIORITY             10
#define STM32_IRQ_SPI5_PRIORITY             10
#define STM32_IRQ_SPI6_PRIORITY             10

#define STM32_IRQ_TIM1_UP_PRIORITY          7
#define STM32_IRQ_TIM1_CC_PRIORITY          7
#define STM32_IRQ_TIM2_PRIORITY             7
#define STM32_IRQ_TIM3_PRIORITY             7
#define STM32_IRQ_TIM4_PRIORITY             7
#define STM32_IRQ_TIM5_PRIORITY             7
#define STM32_IRQ_TIM6_PRIORITY             7
#define STM32_IRQ_TIM7_PRIORITY             7
#define STM32_IRQ_TIM8_UP_PRIORITY          7
#define STM32_IRQ_TIM8_CC_PRIORITY          7
#define STM32_IRQ_TIM9_PRIORITY             7
#define STM32_IRQ_TIM10_PRIORITY            7
#define STM32_IRQ_TIM11_PRIORITY            7
#define STM32_IRQ_TIM12_PRIORITY            7
#define STM32_IRQ_TIM13_PRIORITY            7
#define STM32_IRQ_TIM14_PRIORITY            7
#define STM32_IRQ_TIM15_PRIORITY            7
#define STM32_IRQ_TIM16_PRIORITY            7
#define STM32_IRQ_TIM17_PRIORITY            7

#define STM32_IRQ_USART1_PRIORITY           12
#define STM32_IRQ_USART2_PRIORITY           12
#define STM32_IRQ_USART3_PRIORITY           12
#define STM32_IRQ_UART4_PRIORITY            12
#define STM32_IRQ_UART5_PRIORITY            12
#define STM32_IRQ_USART6_PRIORITY           12
#define STM32_IRQ_UART7_PRIORITY            12
#define STM32_IRQ_UART8_PRIORITY            12
#define STM32_IRQ_UART9_PRIORITY            12
#define STM32_IRQ_USART10_PRIORITY          12
#define STM32_IRQ_LPUART1_PRIORITY          12

#define STM32_WSPI_XSPI1_IRQ_PRIORITY       10
#define STM32_WSPI_XSPI2_IRQ_PRIORITY       10
#define STM32_WSPI_XSPI3_IRQ_PRIORITY       10

/*
 * DMA driver system settings.
 * The channels are made secure and privileged like the CPU. Channels are
 * allocated by hwdef.h (STM32_DMA_STREAM_ID), there are no per-driver
 * *_DMA3_CHANNEL settings here.
 */
#define STM32_DMA3_SECURE_MODE              TRUE

/*
 * ADC driver system settings (ChibiOS STM32N6xx/hal_adc_lld.c). ADC1 is used
 * when hwdef.h has analog pins; ADC2 would mean dual mode, not supported.
 * MCU monitoring adds VREFINT (ADC1 channel 17) as the last ADC1 channel;
 * the temperature comes from the DTS (AnalogIn.cpp).
 */
#ifndef STM32_ADC_USE_ADC1
#if defined(HAL_ANALOG_PINS)
#define STM32_ADC_USE_ADC1                  TRUE
#else
#define STM32_ADC_USE_ADC1                  FALSE
#endif
#endif
#define STM32_ADC_USE_ADC2                  FALSE
#if !STM32_ADC_USE_ADC1 && !defined(HAL_USE_ADC)
#define HAL_USE_ADC                         FALSE
#endif
#define STM32_ADC_COMPACT_SAMPLES           FALSE
#define STM32_ADC_ADC1_DMA_PRIORITY         2
#define STM32_ADC_ADC2_DMA_PRIORITY         2
#define STM32_ADC_ADC1_DMA_IRQ_PRIORITY     5
#define STM32_ADC_ADC2_DMA_IRQ_PRIORITY     5
#define STM32_ADC_ADC12_IRQ_PRIORITY        5

/*
 * GPT driver system settings.
 */
#define STM32_GPT_USE_TIM1                  FALSE
#define STM32_GPT_USE_TIM2                  FALSE
#define STM32_GPT_USE_TIM3                  FALSE
#define STM32_GPT_USE_TIM4                  FALSE
#define STM32_GPT_USE_TIM5                  FALSE
#define STM32_GPT_USE_TIM6                  FALSE
#define STM32_GPT_USE_TIM7                  FALSE
#define STM32_GPT_USE_TIM8                  FALSE

/*
 * I2C driver system settings, the used buses are enabled by hwdef.h.
 */
#ifndef STM32_I2C_USE_I2C1
#define STM32_I2C_USE_I2C1                  FALSE
#endif
#ifndef STM32_I2C_USE_I2C2
#define STM32_I2C_USE_I2C2                  FALSE
#endif
#ifndef STM32_I2C_USE_I2C3
#define STM32_I2C_USE_I2C3                  FALSE
#endif
#ifndef STM32_I2C_USE_I2C4
#define STM32_I2C_USE_I2C4                  FALSE
#endif
#define STM32_I2C_BUSY_TIMEOUT              50
#define STM32_I2C_I2C1_DMA_PRIORITY         3
#define STM32_I2C_I2C2_DMA_PRIORITY         3
#define STM32_I2C_I2C3_DMA_PRIORITY         3
#define STM32_I2C_I2C4_DMA_PRIORITY         3
#define STM32_I2C_DMA_ERROR_HOOK(i2cp)      STM32_DMA_ERROR_HOOK(i2cp)

// I2Cv4 has one DMA switch for all buses: off if a used bus got no channel
#ifndef STM32_I2C_USE_DMA
#if (STM32_I2C_USE_I2C1 && !defined(STM32_I2C_I2C1_DMA3_CHANNEL)) || \
    (STM32_I2C_USE_I2C2 && !defined(STM32_I2C_I2C2_DMA3_CHANNEL)) || \
    (STM32_I2C_USE_I2C3 && !defined(STM32_I2C_I2C3_DMA3_CHANNEL)) || \
    (STM32_I2C_USE_I2C4 && !defined(STM32_I2C_I2C4_DMA3_CHANNEL))
#define STM32_I2C_USE_DMA                   FALSE
#else
#define STM32_I2C_USE_DMA                   TRUE
#endif
#endif

/*
 * ICU driver system settings.
 */
#define STM32_ICU_USE_TIM1                  FALSE
#define STM32_ICU_USE_TIM2                  FALSE
#define STM32_ICU_USE_TIM3                  FALSE
#define STM32_ICU_USE_TIM4                  FALSE
#define STM32_ICU_USE_TIM5                  FALSE
#define STM32_ICU_USE_TIM8                  FALSE

/*
 * SDC driver system settings, as on H7. The SDMMC kernel clock is HCLK
 * (200MHz), capped to 50MHz (high speed) on the card bus.
 */
#define STM32_SDC_SDMMC_UNALIGNED_SUPPORT   TRUE
#define STM32_SDC_SDMMC_WRITE_TIMEOUT       1000
#define STM32_SDC_SDMMC_READ_TIMEOUT        1000
#define STM32_SDC_SDMMC_CLOCK_DELAY         10
#define STM32_SDC_SDMMC_PWRSAV              TRUE
#ifndef STM32_SDC_MAX_CLOCK
#define STM32_SDC_MAX_CLOCK                 50000000
#endif

/*
 * SPI driver system settings, the used buses and their DMA3 channels come
 * from hwdef.h. SPIv4 always uses DMA.
 */
#ifndef STM32_SPI_USE_SPI1
#define STM32_SPI_USE_SPI1                  FALSE
#endif
#ifndef STM32_SPI_USE_SPI2
#define STM32_SPI_USE_SPI2                  FALSE
#endif
#ifndef STM32_SPI_USE_SPI3
#define STM32_SPI_USE_SPI3                  FALSE
#endif
#ifndef STM32_SPI_USE_SPI4
#define STM32_SPI_USE_SPI4                  FALSE
#endif
#ifndef STM32_SPI_USE_SPI5
#define STM32_SPI_USE_SPI5                  FALSE
#endif
#ifndef STM32_SPI_USE_SPI6
#define STM32_SPI_USE_SPI6                  FALSE
#endif
#define STM32_SPI_SPI1_DMA_PRIORITY         1
#define STM32_SPI_SPI2_DMA_PRIORITY         1
#define STM32_SPI_SPI3_DMA_PRIORITY         1
#define STM32_SPI_SPI4_DMA_PRIORITY         1
#define STM32_SPI_SPI5_DMA_PRIORITY         1
#define STM32_SPI_SPI6_DMA_PRIORITY         1
#define STM32_SPI_DMA_ERROR_HOOK(spip)      STM32_DMA_ERROR_HOOK(spip)

/*
 * ST driver system settings, TIM2 is a 32 bits timer.
 */
#define STM32_ST_IRQ_PRIORITY               8
#ifndef STM32_ST_USE_TIMER
#define STM32_ST_USE_TIMER                  2
#endif

/*
 * UART driver system settings.
 */
#define STM32_UART_DMA_ERROR_HOOK(uartp)    STM32_DMA_ERROR_HOOK(uartp)

/*
 * USB driver system settings, OTG1 (embedded HS PHY, full speed) when
 * hwdef.h enables it. OTG2 is not supported.
 */
#ifndef STM32_USB_USE_OTG1
#define STM32_USB_USE_OTG1                  FALSE
#endif
#define STM32_USB_USE_OTG2                  FALSE
#define STM32_USB_OTG1_IRQ_PRIORITY         14
#define STM32_USB_OTG1_RX_FIFO_SIZE         512
#define STM32_USB_HOST_WAKEUP_DURATION      2

#endif /* MCUCONF_H */
