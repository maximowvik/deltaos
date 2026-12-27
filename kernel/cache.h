#ifndef KERNEL_CACHE_H
#define KERNEL_CACHE_H

/* kernel/cache.h — настройка PAT и MTRR до выхода на реальное железо.
 *
 * MTRR: default type WB для RAM, variable-диапазоны UC для reserved/MMIO
 * (кроме framebuffer) и WC для framebuffer (если CPU поддерживает WC).
 * PAT: таблица WB/WT/UC-/UC и WC в индексе 4 (PTE bit PAT + PWT=PCD=0);
 * на CPU с CPUID.PAT она активна без отдельного бита CR4.
 * Страницы framebuffer/VRAM маппятся с VM_PAGE_PAT (WC), MMIO — UC. */

#include <stdint.h>
#include <stdbool.h>

/* Инициализировать PAT и MTRR по boot_info/карте памяти. Вызывать до
 * первого обращения к framebuffer и до построения таблиц страниц. */
void cache_init(void);

/* Обновить MTRR после смены framebuffer (VBE modeset / SYS_DRV_FB_SET):
 * исключить новый диапазон из UC-дыр и сделать его WC, если поддерживается. */
void cache_set_framebuffer(uint64_t base, uint64_t size);

bool cache_mtrr_enabled(void);
bool cache_pat_enabled(void);
uint32_t cache_mtrr_var_count(void);

#endif /* KERNEL_CACHE_H */
