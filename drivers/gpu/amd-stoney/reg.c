/* reg.c — слой доступа к регистрам Stoney KMD (заготовка).
 *
 * Прямой путь: sizeof(uint32_t) по замапленному BAR0.
 * Непрямой путь: MM_INDEX/MM_DATA; реальные смещения должны быть
 * взяты из include/asic_reg/vi/vi.h / dce_11_0_d.h и подставлены в
 * STONEY_MM_INDEX_OFFSET / STONEY_MM_DATA_OFFSET в amd_stoney.h.
 * До этого непрямой доступ безопасно возвращает -1 и ничего не пишет. */

#include "amd_stoney.h"

static int stoney_reg_offset_ok(const stoney_regs_t *regs, uint32_t offset)
{
    if (!regs || !regs->mmio || regs->size < sizeof(uint32_t))
        return 0;
    if ((offset & 3u) != 0u)
        return 0;
    return offset <= regs->size - (uint32_t)sizeof(uint32_t);
}

int stoney_regs_init(stoney_regs_t *regs, void *mmio, uint32_t size)
{
    if (!regs || !mmio || size < sizeof(uint32_t))
        return -1;
    regs->mmio = (volatile uint32_t *)mmio;
    regs->size = size;
    return 0;
}

uint32_t stoney_reg_read32(const stoney_regs_t *regs, uint32_t offset)
{
    if (!stoney_reg_offset_ok(regs, offset))
        return 0xFFFFFFFFu;
    return regs->mmio[offset / 4u];
}

int stoney_reg_write32(stoney_regs_t *regs, uint32_t offset, uint32_t value)
{
    if (!stoney_reg_offset_ok(regs, offset))
        return -1;
    regs->mmio[offset / 4u] = value;
    return 0;
}

int stoney_reg_indirect_ready(const stoney_regs_t *regs)
{
    if (!regs || !regs->mmio)
        return 0;
    if (STONEY_MM_INDEX_OFFSET == 0xFFFFFFFFu ||
        STONEY_MM_DATA_OFFSET == 0xFFFFFFFFu)
        return 0;
    /* TODO(milestone-1/2): проверить готовность MM_INDEX/MM_DATA по
     * статусному регистру из заголовков (ожидание перед доступом к
     * PLL/audio-indirect блокам DCE 11). */
    return stoney_reg_offset_ok(regs, STONEY_MM_INDEX_OFFSET) &&
           stoney_reg_offset_ok(regs, STONEY_MM_DATA_OFFSET);
}

int stoney_reg_indirect_read(const stoney_regs_t *regs, uint32_t index,
                             uint32_t *value)
{
    if (!value || !stoney_reg_indirect_ready(regs))
        return -1;
    if (stoney_reg_write32((stoney_regs_t *)regs,
                           STONEY_MM_INDEX_OFFSET, index) != 0)
        return -1;
    /* TODO(milestone-1/2): wait for MM_INDEX/MM_DATA ready (per headers). */
    *value = stoney_reg_read32(regs, STONEY_MM_DATA_OFFSET);
    return 0;
}

int stoney_reg_indirect_write(stoney_regs_t *regs, uint32_t index,
                              uint32_t value)
{
    if (!stoney_reg_indirect_ready(regs))
        return -1;
    if (stoney_reg_write32(regs, STONEY_MM_INDEX_OFFSET, index) != 0)
        return -1;
    /* TODO(milestone-1/2): wait for MM_INDEX/MM_DATA ready (per headers). */
    return stoney_reg_write32(regs, STONEY_MM_DATA_OFFSET, value);
}
