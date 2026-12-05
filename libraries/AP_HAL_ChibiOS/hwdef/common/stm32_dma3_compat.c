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
  the stream DMA API (dmaStream*) on top of the ChibiOS DMA3 driver.
  TODO(N6): compiles for STM32N6, not yet run on hardware
 */
#include "hal.h"

#if defined(STM32_DMA3_PRESENT) && defined(STM32_DMA3_REQUIRED)

#include <string.h>
#include "stm32_dma3_compat.h"

/*
  DMA3 has no peripheral/memory registers, only source and destination, so
  the stream settings are kept here until dmaStreamEnable() knows the direction
 */
static struct stream_state {
    uint32_t mode;
    uint32_t periph;
    uint32_t memory;
    uint16_t size;
    // data items left when the stream was last disabled
    uint16_t remaining;
    uint8_t request;
    // true from dmaStreamDisable() to dmaStreamEnable(): the channel registers are reset
    bool stopped;
} stream_state[STM32_DMA3_NUM_CHANNELS];

static struct stream_state *get_state(const stm32_dma_stream_t *dmastp)
{
    return &stream_state[dmastp - __stm32_dma3_channels];
}

// log2 of the source data width in bytes
static uint32_t source_width_log2(uint32_t mode)
{
    if ((mode & STM32_DMA_CR_DIR_MASK) == STM32_DMA_CR_DIR_M2P) {
        return (mode & STM32_DMA_CR_MSIZE_MASK) >> STM32_DMA_CR_MSIZE_POS;
    }
    return (mode & STM32_DMA_CR_PSIZE_MASK) >> STM32_DMA_CR_PSIZE_POS;
}

// log2 of the destination data width in bytes
static uint32_t dest_width_log2(uint32_t mode)
{
    if ((mode & STM32_DMA_CR_DIR_MASK) == STM32_DMA_CR_DIR_M2P) {
        return (mode & STM32_DMA_CR_PSIZE_MASK) >> STM32_DMA_CR_PSIZE_POS;
    }
    return (mode & STM32_DMA_CR_MSIZE_MASK) >> STM32_DMA_CR_MSIZE_POS;
}

/*
  data items not yet written to the destination. BNDT is the source bytes left
  to read, FIFOL the destination beats still in the FIFO (RM0486 19.8.8)
 */
static uint16_t items_remaining(const stm32_dma_stream_t *dmastp, const struct stream_state *st)
{
    const uint32_t fifol = (dmastp->channel->CSR & DMA_CSR_FIFOL_Msk) >> DMA_CSR_FIFOL_Pos;
    const uint32_t bytes = dma3ChannelGetTransactionSize(dmastp) + (fifol << dest_width_log2(st->mode));
    return (uint16_t)(bytes >> source_width_log2(st->mode));
}

/*
  request a suspend. EN is written as 0, which is ignored (RM0486 19.8.9), so
  a channel that completes during this update is not enabled again
 */
static void suspend_channel(DMA_Channel_TypeDef *chp, uint32_t extra)
{
    chp->CCR = (chp->CCR & ~STM32_DMA3_CCR_EN) | STM32_DMA3_CCR_SUSP | extra;
}

const stm32_dma_stream_t *dmaStreamAllocI(uint32_t id, uint32_t priority,
                                          stm32_dmaisr_t func, void *param)
{
    if (id >= STM32_DMA_STREAMS) {
        return NULL;
    }
    // a one-bit mask makes the driver allocate exactly this channel
    const stm32_dma_stream_t *dmastp = dma3ChannelAllocI(1U << id, priority, func, param);
    if (dmastp != NULL) {
        struct stream_state *st = get_state(dmastp);
        memset(st, 0, sizeof(*st));
        st->stopped = true;
    }
    return dmastp;
}

const stm32_dma_stream_t *dmaStreamAlloc(uint32_t id, uint32_t priority,
                                         stm32_dmaisr_t func, void *param)
{
    osalSysLock();
    const stm32_dma_stream_t *dmastp = dmaStreamAllocI(id, priority, func, param);
    osalSysUnlock();
    return dmastp;
}

void dmaStreamFreeI(const stm32_dma_stream_t *dmastp)
{
    dma3ChannelFreeI(dmastp);
}

void dmaStreamFree(const stm32_dma_stream_t *dmastp)
{
    dma3ChannelFree(dmastp);
}

void dmaSetRequestSource(const stm32_dma_stream_t *dmastp, uint32_t per)
{
    osalDbgAssert(per <= (STM32_DMA3_CTR2_REQSEL_MASK >> STM32_DMA3_CTR2_REQSEL_POS), "bad DMA3 request");
    get_state(dmastp)->request = (uint8_t)per;
}

void dmaStreamSetPeripheral(const stm32_dma_stream_t *dmastp, volatile const void *addr)
{
    get_state(dmastp)->periph = (uint32_t)addr;
}

void dmaStreamSetMemory0(const stm32_dma_stream_t *dmastp, volatile const void *addr)
{
    get_state(dmastp)->memory = (uint32_t)addr;
}

void dmaStreamSetTransactionSize(const stm32_dma_stream_t *dmastp, size_t size)
{
    osalDbgAssert(size <= STM32_DMA3_MAX_TRANSFER, "DMA3 transaction too long");
    get_state(dmastp)->size = (uint16_t)size;
}

void dmaStreamSetMode(const stm32_dma_stream_t *dmastp, uint32_t mode)
{
    get_state(dmastp)->mode = mode;
}

void dmaStreamEnable(const stm32_dma_stream_t *dmastp)
{
    struct stream_state *st = get_state(dmastp);
    const uint32_t mode = st->mode;
    const uint32_t psize = (mode & STM32_DMA_CR_PSIZE_MASK) >> STM32_DMA_CR_PSIZE_POS;
    const uint32_t msize = (mode & STM32_DMA_CR_MSIZE_MASK) >> STM32_DMA_CR_MSIZE_POS;
    const uint32_t cr = (mode & (STM32_DMA_CR_PL_MASK | STM32_DMA_CR_TEIE |
                                 STM32_DMA_CR_HTIE | STM32_DMA_CR_TCIE)) | STM32_DMA3_CCR_LAP_MEM;
    // the block size is in bytes of the source width
    const uint32_t bndt = (uint32_t)st->size << source_width_log2(mode);
    uint32_t tr1;
    uint32_t tr2 = STM32_DMA3_CTR2_REQSEL((uint32_t)st->request);
    uint32_t sar;
    uint32_t dar;

    if ((mode & STM32_DMA_CR_DIR_MASK) == STM32_DMA_CR_DIR_M2P) {
        // memory to peripheral, the request comes from the destination
        tr1 = STM32_DMA3_CTR1_SAP_MEM | STM32_DMA3_CTR1_SDW_LOG2(msize) |
              STM32_DMA3_CTR1_DAP_PER | STM32_DMA3_CTR1_DDW_LOG2(psize);
        if ((mode & STM32_DMA_CR_MINC) != 0U) {
            tr1 |= STM32_DMA3_CTR1_SINC;
        }
        if ((mode & STM32_DMA_CR_PINC) != 0U) {
            tr1 |= STM32_DMA3_CTR1_DINC;
        }
        tr2 |= STM32_DMA3_CTR2_DREQ;
        sar = st->memory;
        dar = st->periph;
    } else {
        tr1 = STM32_DMA3_CTR1_SAP_PER | STM32_DMA3_CTR1_SDW_LOG2(psize) |
              STM32_DMA3_CTR1_DAP_MEM | STM32_DMA3_CTR1_DDW_LOG2(msize);
        if ((mode & STM32_DMA_CR_PINC) != 0U) {
            tr1 |= STM32_DMA3_CTR1_SINC;
        }
        if ((mode & STM32_DMA_CR_MINC) != 0U) {
            tr1 |= STM32_DMA3_CTR1_DINC;
        }
        sar = st->periph;
        dar = st->memory;
    }

    osalDbgAssert(bndt <= STM32_DMA3_MAX_TRANSFER, "DMA3 block over 65535 bytes");
    osalDbgAssert((dmastp->channel->CCR & STM32_DMA3_CCR_EN) == 0U, "DMA3 stream still enabled");

    // a reset leaves BR1, SAR and DAR undefined, so all registers are written each time
    dma3ChannelSetupTransfer(dmastp, cr, tr1, tr2, STM32_DMA3_CBR1_BNDT(bndt),
                             (volatile const void *)sar, (volatile void *)dar, 0U);
    st->stopped = false;
    dma3ChannelEnable(dmastp);
}

void dmaStreamDisable(const stm32_dma_stream_t *dmastp)
{
    struct stream_state *st = get_state(dmastp);

    // abort sequence of RM0486 19.4.4, as dma3ChannelDisable() but counting the FIFO level
    suspend_channel(dmastp->channel, 0U);
    dma3ChannelWaitIdle(dmastp);
    if (!st->stopped) {
        // TODO(N6): data still in the FIFO is dropped by the reset, check on hardware
        st->remaining = items_remaining(dmastp, st);
        st->stopped = true;
    }
    dma3ChannelReset(dmastp);
    dmastp->channel->CCR = 0U;
    dmastp->channel->CFCR = STM32_DMA3_CFCR_ALL_FLAGS;
}

size_t dmaStreamGetTransactionSize(const stm32_dma_stream_t *dmastp)
{
    const struct stream_state *st = get_state(dmastp);
    if (st->stopped) {
        return st->remaining;
    }
    return items_remaining(dmastp, st);
}

/*
  on the stream DMA clearing EN raises the transfer complete interrupt, here
  the suspend interrupt does it. TODO(N6): check on hardware
 */
void dma3StreamSuspend(const stm32_dma_stream_t *dmastp)
{
    DMA_Channel_TypeDef *chp = dmastp->channel;
    if ((chp->CCR & STM32_DMA3_CCR_EN) != 0U) {
        suspend_channel(chp, STM32_DMA3_CCR_SUSPIE);
    }
}

bool dma3StreamIsActive(const stm32_dma_stream_t *dmastp)
{
    return (dmastp->channel->CCR & (STM32_DMA3_CCR_EN | STM32_DMA3_CCR_SUSP)) == STM32_DMA3_CCR_EN;
}

#endif // STM32_DMA3_PRESENT && STM32_DMA3_REQUIRED
