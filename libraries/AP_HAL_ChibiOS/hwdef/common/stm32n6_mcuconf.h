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

/*
 * DMA driver system settings.
 * The channels are made secure and privileged like the CPU. Channels are
 * allocated by hwdef.h (STM32_DMA_STREAM_ID), there are no per-driver
 * *_DMA3_CHANNEL settings here.
 */
#define STM32_DMA3_SECURE_MODE              TRUE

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
 * ICU driver system settings.
 */
#define STM32_ICU_USE_TIM1                  FALSE
#define STM32_ICU_USE_TIM2                  FALSE
#define STM32_ICU_USE_TIM3                  FALSE
#define STM32_ICU_USE_TIM4                  FALSE
#define STM32_ICU_USE_TIM5                  FALSE
#define STM32_ICU_USE_TIM8                  FALSE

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

#endif /* MCUCONF_H */
