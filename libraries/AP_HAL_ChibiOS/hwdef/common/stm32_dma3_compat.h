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
/*
  the stream DMA API of the ChibiOS DMAv1/DMAv2 drivers (dmaStream*) on top
  of the DMA3 driver (GPDMA, HPDMA). Include after hal.h, on DMA3 MCUs only
 */
#pragma once

#include "hal.h"

#if !defined(STM32_DMA3_PRESENT)
#error "stm32_dma3_compat.h needs an MCU with the ChibiOS DMA3 driver"
#endif

// no FIFO control register; the request line is set with dmaSetRequestSource()
#define STM32_DMA_ADVANCED          FALSE
#define STM32_DMA_SUPPORTS_DMAMUX   TRUE

// stream ids are DMA3 channel ids: unit 1 (GPDMA1) first, then unit 2
#define STM32_DMA_STREAMS           STM32_DMA3_NUM_CHANNELS
#define STM32_DMA_STREAM_ID(dma, stream) STM32_DMA3_CHANNEL_ID(dma, stream)
#define STM32_DMA_STREAM(id)        STM32_DMA3_CHANNEL(id)

/*
  mode flags for dmaStreamSetMode(): CCR interrupt enable and priority bits, the rest in
  reserved CCR bits. No STM32_DMA_CR_CIRC (needs a DMA3 linked list) or DIR_M2M: unused
 */
#define STM32_DMA_CR_TCIE           STM32_DMA3_CCR_TCIE
#define STM32_DMA_CR_HTIE           STM32_DMA3_CCR_HTIE
#define STM32_DMA_CR_TEIE           (STM32_DMA3_CCR_TOIE | STM32_DMA3_CCR_USEIE | \
                                     STM32_DMA3_CCR_ULEIE | STM32_DMA3_CCR_DTEIE)
#define STM32_DMA_CR_DMEIE          0U
#define STM32_DMA_CR_PL_MASK        STM32_DMA3_CCR_PRIO_MASK
#define STM32_DMA_CR_PL(n)          STM32_DMA3_CCR_PRIO(n)
#define STM32_DMA_CR_CHSEL_MASK     0U
#define STM32_DMA_CR_CHSEL(n)       0U
#define STM32_DMA_CR_DIR_MASK       (1U << 24)
#define STM32_DMA_CR_DIR_P2M        0U
#define STM32_DMA_CR_DIR_M2P        (1U << 24)
#define STM32_DMA_CR_PINC           (1U << 26)
#define STM32_DMA_CR_MINC           (1U << 27)
#define STM32_DMA_CR_PSIZE_POS      28U
#define STM32_DMA_CR_PSIZE_MASK     (3U << STM32_DMA_CR_PSIZE_POS)
#define STM32_DMA_CR_PSIZE_BYTE     (0U << STM32_DMA_CR_PSIZE_POS)
#define STM32_DMA_CR_PSIZE_HWORD    (1U << STM32_DMA_CR_PSIZE_POS)
#define STM32_DMA_CR_PSIZE_WORD     (2U << STM32_DMA_CR_PSIZE_POS)
#define STM32_DMA_CR_MSIZE_POS      30U
#define STM32_DMA_CR_MSIZE_MASK     (3U << STM32_DMA_CR_MSIZE_POS)
#define STM32_DMA_CR_MSIZE_BYTE     (0U << STM32_DMA_CR_MSIZE_POS)
#define STM32_DMA_CR_MSIZE_HWORD    (1U << STM32_DMA_CR_MSIZE_POS)
#define STM32_DMA_CR_MSIZE_WORD     (2U << STM32_DMA_CR_MSIZE_POS)

// callback flags are the channel status register (CSR) bits
#define STM32_DMA_ISR_FEIF          0U
#define STM32_DMA_ISR_DMEIF         0U
#define STM32_DMA_ISR_TEIF          STM32_DMA3_CSR_ERRORS
#define STM32_DMA_ISR_HTIF          STM32_DMA3_CSR_HTF
#define STM32_DMA_ISR_TCIF          STM32_DMA3_CSR_TCF

// a stream is a DMA3 channel, so dmastp->channel and dmastp->vector are valid
typedef stm32_dma3isr_t stm32_dmaisr_t;
typedef stm32_dma3_channel_t stm32_dma_stream_t;

#ifdef __cplusplus
extern "C" {
#endif

// allocate the DMA3 channel with this id, NULL if it is taken
const stm32_dma_stream_t *dmaStreamAllocI(uint32_t id, uint32_t priority,
                                          stm32_dmaisr_t func, void *param);
const stm32_dma_stream_t *dmaStreamAlloc(uint32_t id, uint32_t priority,
                                         stm32_dmaisr_t func, void *param);
void dmaStreamFreeI(const stm32_dma_stream_t *dmastp);
void dmaStreamFree(const stm32_dma_stream_t *dmastp);

// the settings below are stored and take effect at the next dmaStreamEnable()

// per is a STM32_DMA3_REQ_* request line
void dmaSetRequestSource(const stm32_dma_stream_t *dmastp, uint32_t per);
void dmaStreamSetPeripheral(const stm32_dma_stream_t *dmastp, volatile const void *addr);
void dmaStreamSetMemory0(const stm32_dma_stream_t *dmastp, volatile const void *addr);
// size in data items of the source width, as on the stream DMA
void dmaStreamSetTransactionSize(const stm32_dma_stream_t *dmastp, size_t size);
void dmaStreamSetMode(const stm32_dma_stream_t *dmastp, uint32_t mode);

void dmaStreamEnable(const stm32_dma_stream_t *dmastp);
// stop and reset the channel, no callback results from this
void dmaStreamDisable(const stm32_dma_stream_t *dmastp);
// data items not yet written to the destination, valid after dmaStreamDisable() too
size_t dmaStreamGetTransactionSize(const stm32_dma_stream_t *dmastp);

// suspend a running stream; its callback then runs with STM32_DMA3_CSR_SUSPF set
void dma3StreamSuspend(const stm32_dma_stream_t *dmastp);
// true while the stream is enabled and not suspended
bool dma3StreamIsActive(const stm32_dma_stream_t *dmastp);

#ifdef __cplusplus
}
#endif
