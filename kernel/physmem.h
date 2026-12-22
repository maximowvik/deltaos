#ifndef KERNEL_PHYSMEM_H
#define KERNEL_PHYSMEM_H

/* Физический аллокатор страниц (TODO 1.2.1): bitmap по карте памяти
 * из boot_info (нормализованные mem_region_t с 64-битными адресами от
 * загрузчика, см. boot/bootinfo.h). Страница — 4 KiB, управляется
 * память от 1 MiB (низкая память занята загрузчиком/ядром/BIOS).
 * Аллокатор отдаёт физические адреса и поддерживает RAM выше 4 GiB. */

#include <stdint.h>
#include <stdbool.h>

#include <boot/bootinfo.h>

#define PHYS_PAGE_SIZE 4096u
#define PHYS_BASE_ADDR 0x100000ULL /* 1 MiB: ниже — служебная память */

/* Инициализация из списка регионов. bitmap — внешний буфер (ядро кладёт
 * его в конец usable-региона; тесты — обычный статический массив);
 * если буфер меньше нужного, управляется память только в его пределах.
 * kernel_start/kernel_end при валидном диапазоне помечаются занятыми;
 * bitmap_phys при ненулевом значении — тоже (сам bitmap). */
void physmem_init_regions(const mem_region_t *regions, uint32_t count,
                          uint64_t kernel_start, uint64_t kernel_end,
                          uint64_t bitmap_phys,
                          uint8_t *bitmap, uint32_t bitmap_capacity);

/* Инициализация из boot_info (вызывает kernel.c на раннем старте):
 * берёт карту загрузчика, при её отсутствии — fallback-континуум
 * [1 MiB, 1 MiB + total_memory). Возвращает false, если памяти нет.
 * Bitmap размещается в usable-регионе ниже 4 GiB, чтобы он был доступен
 * до построения полной identity-карты выше 4 GiB в vmem_init(). */
bool physmem_init(void);

/* true после успешной physmem_init_regions()/physmem_init(). */
bool physmem_ready(void);

/* Выделить одну 4 KiB страницу; 0 при исчерпании. */
uint64_t alloc_page(void);
/* Освободить страницу (адрес из alloc_page/alloc_pages). */
void free_page(uint64_t phys);

/* Выделить count подряд идущих страниц; 0 при исчерпании. */
uint64_t alloc_pages(uint32_t count);
/* Освободить count подряд идущих страниц с адреса phys. */
void free_pages(uint64_t phys, uint32_t count);

/* Пометить диапазон [start, end) занятым (страницы, пересекающиеся с
 * диапазоном). Нужен до vmem_init()/heap_init(): области фиксированных
 * адресов (ELF-загрузка, scratch-буфер) не должны попасть в page tables
 * или slab'ы. Вне управляемого диапазона вызов игнорируется. */
void physmem_reserve(uint64_t start, uint64_t end);

uint32_t physmem_total_pages(void); /* управляемых страниц от 1 MiB */
uint64_t physmem_installed_bytes(void); /* сумма usable-регионов RAM */
uint32_t physmem_free_pages(void);
uint32_t physmem_usable_pages(void); /* страницы в usable-регионах выше 1 MiB */
uint32_t physmem_used_pages(void);   /* занятые страницы только из usable-регионов */

#endif /* KERNEL_PHYSMEM_H */
