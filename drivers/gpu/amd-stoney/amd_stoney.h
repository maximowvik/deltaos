#ifndef DELTA_AMD_STONEY_H
#define DELTA_AMD_STONEY_H

#include <stdint.h>

/* Каркас кастомного KMD DeltaOS для Stoney Ridge (A9-9420,
 * Radeon R5, PCI 1002:98E4). Пока реализованы только идентификация
 * устройства, map BAR0 и безопасные обёртки доступа к регистрам.
 * Регистровых записей в DCE/MC/vi_common на этом этапе нет.
 *
 * Hex-смещения регистров намеренно НЕ захардкожены по памяти.
 * Перед реализацией этапов 1-8 чек-листа сверить их с исходниками
 * amdgpu: include/asic_reg/dce/dce_11_0_d.h, dce_11_0_sh_mask.h,
 * include/asic_reg/vi/vi.h (MM_INDEX/MM_DATA) и dce_v11_0.c. */

#define AMD_STONEY_VENDOR_ID      0x1002u
#define AMD_STONEY_DEVICE_ID      0x98E4u
#define AMD_STONEY_MMIO_SIZE      0x40000u /* 256 KiB BAR0 (проверить по BAR) */
#define AMD_STONEY_FW_DIR         "/system/firmware/amdgpu/"

/* TODO(milestone-1/2): сверить с asic_reg/vi/vi.h (или dce_11_0_d.h).
 * Значение 0xFFFFFFFFu — намеренный sentinel: непрямой доступ отключён,
 * пока реальные смещения не подтверждены по заголовкам. */
#define STONEY_MM_INDEX_OFFSET    0xFFFFFFFFu
#define STONEY_MM_DATA_OFFSET     0xFFFFFFFFu

typedef struct stoney_regs {
    volatile uint32_t *mmio;
    uint32_t size;
} stoney_regs_t;

/* Инициализировать контекст над уже замапленным BAR0. */
int stoney_regs_init(stoney_regs_t *regs, void *mmio, uint32_t size);

/* Прямой доступ к MMIO (offset в байтах, должен быть 4-байтно выровнен). */
uint32_t stoney_reg_read32(const stoney_regs_t *regs, uint32_t offset);
int stoney_reg_write32(stoney_regs_t *regs, uint32_t offset, uint32_t value);

/* Непрямой доступ MM_INDEX/MM_DATA. Пока STONEY_MM_INDEX_OFFSET/
 * STONEY_MM_DATA_OFFSET не подтверждены, возвращает -1. */
int stoney_reg_indirect_read(const stoney_regs_t *regs, uint32_t index,
                             uint32_t *value);
int stoney_reg_indirect_write(stoney_regs_t *regs, uint32_t index,
                              uint32_t value);

/* Проверка, что непрямой доступ настроен реальными смещениями. */
int stoney_reg_indirect_ready(const stoney_regs_t *regs);

#endif /* DELTA_AMD_STONEY_H */
