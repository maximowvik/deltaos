#ifndef KERNEL_HEAP_H
#define KERNEL_HEAP_H

/* kernel/heap.h — куча ядра: slab-аллокатор (TODO 1.2.3).
 *
 * Файл, как и physmem/vmem, разделён на слой без железа и подключение:
 *
 *   1. Слой без железа (kmalloc/kfree/kmem_cache_*): не содержит asm и не
 *      зависит от physmem. Страницы берутся через heap_ops_t, поэтому
 *      модуль собирается и тестируется на хосте (tests/test_heap.c)
 *      поверх фейковой RAM.
 *   2. Подключение к ядру — в kernel.c: heap_init() с alloc_pages()/
 *      free_pages() из physmem (identity-карта, виртуальный адрес кадра
 *      совпадает с физическим).
 *
 * Устройство:
 *   - Объекты размером до HEAP_MAX_SLAB_OBJECT обслуживаются кэшами
 *     (size classes 16..1024 байт). Кэш — список slab'ов по одной
 *     странице 4 KiB. В начале страницы лежит служебный заголовок,
 *     дальше нарезаны объекты одинакового размера; свободные объекты
 *     связаны в intrusive-список (указатель хранится в самом объекте).
 *   - Аллокации больше последнего класса идут «крупным» путём:
 *     ceil((size + заголовок)/4 KiB) подряд идущих страниц, заголовок
 *     в первой странице.
 *   - kfree() проверяет принадлежность страницы указателя по спискам
 *     slab'ов и крупных аллокаций, не читая произвольный адрес. В каждом
 *     slab ведётся bitmap занятости объектов (HEAP-001), поэтому
 *     double-free, невыровненный/внутри-объектный указатель и повреждение
 *     freelist диагностируются счётчиками и не портят список свободных
 *     объектов.
 *   - Memory pools: kmem_cache_create()/destroy() создают собственный
 *     кэш фиксированного размера (например, для структур VFS или
 *     процессов), не смешивая их с общими size classes.
 *
 * Память, отданная slab'ам, не возвращается физическому аллокатору до
 * kmem_cache_destroy(): пустой slab остаётся в кэше как запас свободных
 * объектов. Это осознанный компромисс ради скорости; крупные
 * аллокации освобождаются сразу. */

#include <stdint.h>
#include <stdbool.h>

#define HEAP_PAGE_SIZE 4096u
#define HEAP_PAGE_MASK (HEAP_PAGE_SIZE - 1u)
#define HEAP_ALIGN 16u
#define HEAP_MAX_POOLS 16u
#define HEAP_CLASS_COUNT 7u
#define HEAP_MAX_SLAB_OBJECT 1024u

/* Операции над страницами. alloc_pages() возвращает указатель на
 * выровненный на 4 KiB блок из count подряд идущих страниц или NULL.
 * В ядре это (void *)(uintptr_t)alloc_pages(count); в host-тесте —
 * указатель внутрь фейковой RAM. */
typedef struct heap_ops {
    void *ud;
    void *(*alloc_pages)(void *ud, uint32_t count);
    void (*free_pages)(void *ud, void *page, uint32_t count);
} heap_ops_t;

typedef struct slab_hdr slab_hdr_t;

typedef struct kmem_cache {
    const char *name;
    uint32_t obj_size;
    uint32_t objs_per_slab;
    uint32_t slab_count;
    uint32_t total_objects;
    uint32_t used_objects;
    slab_hdr_t *slabs;
    slab_hdr_t *active;
    struct kmem_cache *next;
    bool builtin;
    bool in_use;
} kmem_cache_t;

typedef struct heap_stats {
    uint32_t pages_total;
    uint32_t pages_in_use;
    uint32_t slabs;
    uint32_t objects_total;
    uint32_t objects_used;
    uint32_t bytes_total;
    uint32_t bytes_used;
    uint32_t large_count;
    uint32_t large_bytes;
    /* HEAP-001: диагностические счётчики. */
    uint32_t allocations;
    uint32_t frees;
    uint32_t double_frees;
    uint32_t invalid_frees;
    uint32_t freelist_corruptions;
} heap_stats_t;

/* Инициализация поверх операций со страницами. false — нет callback'ов.
 * Повторный вызов сбрасывает состояние (страницы прежнего пула не
 * освобождаются: это делает вызывающий, как в host-тестах). */
bool heap_init(const heap_ops_t *ops);
bool heap_ready(void);

void *kmalloc(uint32_t size);
void *kzalloc(uint32_t size);
void *krealloc(void *ptr, uint32_t size);
void kfree(void *ptr);

/* Memory pools фиксированного размера. */
kmem_cache_t *kmem_cache_create(const char *name, uint32_t obj_size);
void kmem_cache_destroy(kmem_cache_t *cache);
void *kmem_cache_alloc(kmem_cache_t *cache);
void kmem_cache_free(kmem_cache_t *cache, void *ptr);

/* Ёмкость выделения в байтах (для креalloc/диагностики), 0 — не наша
 * память или nullptr. */
uint32_t heap_object_size(void *ptr);

void heap_get_stats(heap_stats_t *out);
uint32_t heap_cache_count(void);
kmem_cache_t *heap_cache_at(uint32_t index);

#endif /* KERNEL_HEAP_H */
