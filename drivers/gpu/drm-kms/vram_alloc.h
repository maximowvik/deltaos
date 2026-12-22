#ifndef DELTA_GPU_DRM_VRAM_ALLOC_H
#define DELTA_GPU_DRM_VRAM_ALLOC_H

#include <stdint.h>

/* Небольшой VRAM-аллокатор со списком свободных блоков, разбиением при
 * выделении и слиянием при освобождении (8.3.3). Используется драйвером
 * drm-kms и host-тестами. */

#define DELTA_VRAM_MAX_FREE 48u

typedef struct delta_vram_block {
    uint32_t offset;
    uint32_t size;
} delta_vram_block_t;

typedef struct delta_vram_alloc {
    uint32_t total;
    uint32_t count;
    delta_vram_block_t blocks[DELTA_VRAM_MAX_FREE];
} delta_vram_alloc_t;

static inline uint32_t delta_vram_align_up(uint32_t value, uint32_t align)
{
    if (align <= 1u)
        return value;
    return ((value + align - 1u) / align) * align;
}

static inline void delta_vram_init(delta_vram_alloc_t *a, uint32_t total)
{
    uint32_t i;

    if (!a)
        return;
    a->total = total;
    a->count = 0;
    for (i = 0; i < DELTA_VRAM_MAX_FREE; i++) {
        a->blocks[i].offset = 0;
        a->blocks[i].size = 0;
    }
    if (total) {
        a->blocks[0].offset = 0;
        a->blocks[0].size = total;
        a->count = 1;
    }
}

static inline uint32_t delta_vram_used(const delta_vram_alloc_t *a)
{
    uint32_t free_bytes = 0;
    uint32_t i;

    if (!a)
        return 0;
    for (i = 0; i < a->count; i++)
        free_bytes += a->blocks[i].size;
    return a->total > free_bytes ? a->total - free_bytes : 0u;
}

static inline int delta_vram_alloc(delta_vram_alloc_t *a, uint32_t size,
                                   uint32_t align, uint32_t *offset_out)
{
    uint32_t i;

    if (!a || !offset_out || size == 0u || a->total == 0u)
        return -1;
    if (align == 0u)
        align = 1u;
    for (i = 0; i < a->count; i++) {
        uint64_t block_start = a->blocks[i].offset;
        uint64_t block_end = block_start + a->blocks[i].size;
        uint64_t start = delta_vram_align_up(a->blocks[i].offset, align);
        uint64_t end = start + (uint64_t)size;
        uint32_t head, tail;
        unsigned j;

        if (start < block_start || end > block_end)
            continue;
        head = (uint32_t)(start - block_start);
        tail = (uint32_t)(block_end - end);
        if (head && tail) {
            if (a->count >= DELTA_VRAM_MAX_FREE)
                continue;
            for (j = a->count; j > i; j--)
                a->blocks[j] = a->blocks[j - 1];
            a->blocks[i].offset = a->blocks[i].offset;
            a->blocks[i].size = head;
            a->blocks[i + 1].offset = (uint32_t)end;
            a->blocks[i + 1].size = tail;
            a->count++;
        } else if (head) {
            a->blocks[i].size = head;
        } else if (tail) {
            a->blocks[i].offset = (uint32_t)end;
            a->blocks[i].size = tail;
        } else {
            for (j = i + 1; j < a->count; j++)
                a->blocks[j - 1] = a->blocks[j];
            a->count--;
        }
        *offset_out = (uint32_t)start;
        return 0;
    }
    return -1;
}

static inline void delta_vram_free(delta_vram_alloc_t *a, uint32_t offset,
                                   uint32_t size)
{
    uint32_t i, j;

    if (!a || size == 0u)
        return;
    if (a->count >= DELTA_VRAM_MAX_FREE)
        return;
    a->blocks[a->count].offset = offset;
    a->blocks[a->count].size = size;
    a->count++;
    /* Сортировка по offset (объём списка мал). */
    for (i = 1; i < a->count; i++) {
        delta_vram_block_t cur = a->blocks[i];
        j = i;
        while (j > 0 && a->blocks[j - 1].offset > cur.offset) {
            a->blocks[j] = a->blocks[j - 1];
            j--;
        }
        a->blocks[j] = cur;
    }
    /* Слияние соприкасающихся/пересекающихся блоков. */
    i = 0;
    while (i + 1 < a->count) {
        uint32_t end = a->blocks[i].offset + a->blocks[i].size;
        if (end >= a->blocks[i + 1].offset) {
            uint32_t next_end = a->blocks[i + 1].offset +
                                a->blocks[i + 1].size;
            if (next_end > end)
                a->blocks[i].size = next_end - a->blocks[i].offset;
            for (j = i + 1; j + 1 < a->count; j++)
                a->blocks[j] = a->blocks[j + 1];
            a->count--;
        } else {
            i++;
        }
    }
}

#endif /* DELTA_GPU_DRM_VRAM_ALLOC_H */
