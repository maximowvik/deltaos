/* kernel/heap.c — slab-аллокатор кучи ядра (TODO 1.2.3).
 *
 * Слой без железа: страницы приходят через heap_ops_t, поэтому файл
 * собирается на хосте без physmem (tests/test_heap.c). См. heap.h. */

#include <stddef.h>

#include "heap.h"
#include "spinlock.h"

#if !defined(__STDC_HOSTED__) || !__STDC_HOSTED__
#include "panic.h"
#endif

/* SMP-001: единый рекурсивный лок slab-кучи. */
static spinlock_t g_heap_lock = SPINLOCK_INIT;

#define HEAP_MAGIC_SLAB  0x534C4142u /* 'SLAB' */
#define HEAP_MAGIC_LARGE 0x4C524745u /* 'LRGE' */

#define HEAP_MAX_SLAB_OBJECTS (HEAP_PAGE_SIZE / HEAP_ALIGN)
#define HEAP_SLAB_BITMAP_BYTES ((HEAP_MAX_SLAB_OBJECTS + 7u) / 8u)

struct slab_hdr {
    uint32_t magic;
    uint32_t obj_size;
    uint32_t page_count;
    uint32_t free_count;
    void *free_list;
    kmem_cache_t *cache;
    struct slab_hdr *next;
    /* HEAP-001: 1 — объект выдан вызывающему, 0 — свободен. */
    uint8_t alloc_bitmap[HEAP_SLAB_BITMAP_BYTES];
};

static const uint32_t g_class_sizes[HEAP_CLASS_COUNT] = {
    16u, 32u, 64u, 128u, 256u, 512u, 1024u
};

static heap_ops_t g_ops;
static bool g_ready;

/* Кэши и крупные аллокации лежат в служебной странице heap: статические
 * массивы не помещаются в ограниченную область загрузки ядра. */
static kmem_cache_t *g_builtin;
static kmem_cache_t *g_pools;
static kmem_cache_t *g_caches;
static struct slab_hdr *g_large_list;

static uint32_t g_pages_total;
static uint32_t g_pages_in_use;
static uint32_t g_large_count;
static uint32_t g_large_bytes;
static uint32_t g_allocations;
static uint32_t g_frees;
static uint32_t g_double_frees;
static uint32_t g_invalid_frees;
static uint32_t g_freelist_corruptions;

static void __attribute__((noinline)) heap_assert_locked(void)
{
    if (!spin_lock_owned(&g_heap_lock)) {
#if defined(__STDC_HOSTED__) && __STDC_HOSTED__
        __builtin_trap();
#else
        panic("heap: lock not held");
#endif
    }
}

static uint32_t align_up(uint32_t v, uint32_t a)
{
    return (v + a - 1u) & ~(a - 1u);
}

static uint32_t hdr_size(void)
{
    return align_up((uint32_t)sizeof(struct slab_hdr), HEAP_ALIGN);
}

/* HEAP-001: принадлежность указателя проверяется по спискам slab'ов и
 * крупных аллокаций до чтения заголовка: произвольный/чужой указатель не
 * приводит к чтению по плохому адресу. */
static struct slab_hdr *heap_find_page(const void *ptr)
{
    uintptr_t page = (uintptr_t)ptr & ~(uintptr_t)HEAP_PAGE_MASK;
    struct slab_hdr *h;
    kmem_cache_t *c;

    for (c = g_caches; c; c = c->next) {
        if (!c->in_use)
            continue;
        for (h = c->slabs; h; h = h->next) {
            if ((uintptr_t)h == page)
                return h;
        }
    }
    for (h = g_large_list; h; h = h->next) {
        if ((uintptr_t)h == page)
            return h;
    }
    return NULL;
}

static void heap_zero(void *dst, uint32_t n)
{
    uint8_t *p = (uint8_t *)dst;
    while (n--)
        *p++ = 0;
}

static void heap_copy(void *dst, const void *src, uint32_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    while (n--)
        *d++ = *s++;
}

static bool slab_object_index(const struct slab_hdr *h, const void *ptr,
                              uint32_t *idx)
{
    uintptr_t base;
    uintptr_t p;
    uint32_t off;
    uint32_t objs;

    if (!h || !ptr || !h->cache)
        return false;
    objs = h->cache->objs_per_slab;
    base = (uintptr_t)h + hdr_size();
    p = (uintptr_t)ptr;
    if (p < base)
        return false;
    if (p - base >= (uintptr_t)objs * h->obj_size)
        return false;
    off = (uint32_t)(p - base);
    if ((off % h->obj_size) != 0)
        return false;
    if (idx)
        *idx = off / h->obj_size;
    return true;
}

static bool slab_bit_test(const struct slab_hdr *h, uint32_t index)
{
    return (h->alloc_bitmap[index / 8u] &
            (uint8_t)(1u << (index % 8u))) != 0;
}

static void slab_bit_set(struct slab_hdr *h, uint32_t index)
{
    h->alloc_bitmap[index / 8u] |= (uint8_t)(1u << (index % 8u));
}

static void slab_bit_clear(struct slab_hdr *h, uint32_t index)
{
    h->alloc_bitmap[index / 8u] &= (uint8_t)~(1u << (index % 8u));
}

static void slab_rebuild_freelist(struct slab_hdr *h)
{
    uint8_t *objs;
    void *head = NULL;
    uint32_t i, n;

    h->free_list = NULL;
    h->free_count = 0;
    n = h->cache->objs_per_slab;
    objs = (uint8_t *)h + hdr_size();
    for (i = 0; i < n; i++) {
        void *obj;

        if (slab_bit_test(h, i))
            continue;
        obj = objs + (uint32_t)i * h->obj_size;
        *(void **)obj = head;
        head = obj;
        h->free_count++;
    }
    h->free_list = head;
}

static void *slab_take_object(struct slab_hdr *h)
{
    void *obj;
    void *next;
    uint32_t idx;

    if (!h || !h->cache)
        return NULL;
    obj = h->free_list;
    if (h->free_count == 0 || !obj ||
        !slab_object_index(h, obj, &idx) || slab_bit_test(h, idx)) {
        if (h->free_count != 0 || h->free_list != NULL) {
            g_freelist_corruptions++;
            slab_rebuild_freelist(h);
        }
        obj = h->free_list;
        if (!obj || !slab_object_index(h, obj, &idx) ||
            slab_bit_test(h, idx))
            return NULL;
    }
    next = *(void **)obj;
    h->free_list = next;
    slab_bit_set(h, idx);
    if (h->free_count > 0)
        h->free_count--;
    return obj;
}

static bool cache_setup(kmem_cache_t *cache, const char *name,
                        uint32_t obj_size, bool builtin)
{
    uint32_t size = align_up(obj_size ? obj_size : 1u, HEAP_ALIGN);
    uint32_t per_slab;

    if (size == 0 || size + hdr_size() > HEAP_PAGE_SIZE)
        return false;

    per_slab = (HEAP_PAGE_SIZE - hdr_size()) / size;
    if (per_slab == 0)
        return false;

    cache->name = name;
    cache->obj_size = size;
    cache->objs_per_slab = per_slab;
    cache->slab_count = 0;
    cache->total_objects = 0;
    cache->used_objects = 0;
    cache->slabs = NULL;
    cache->active = NULL;
    cache->next = NULL;
    cache->builtin = builtin;
    cache->in_use = true;
    return true;
}

static struct slab_hdr *slab_new(kmem_cache_t *cache)
{
    void *base;
    struct slab_hdr *h;
    uint8_t *objs;
    uint32_t i;

    base = g_ops.alloc_pages(g_ops.ud, 1);
    if (!base)
        return NULL;

    h = (struct slab_hdr *)base;
    h->magic = HEAP_MAGIC_SLAB;
    h->obj_size = cache->obj_size;
    h->page_count = 1;
    h->free_count = cache->objs_per_slab;
    h->free_list = NULL;
    h->cache = cache;
    h->next = cache->slabs;
    heap_zero(h->alloc_bitmap, (uint32_t)sizeof(h->alloc_bitmap));

    objs = (uint8_t *)base + hdr_size();
    for (i = 0; i < cache->objs_per_slab; i++) {
        void *obj = objs + i * cache->obj_size;
        *(void **)obj = h->free_list;
        h->free_list = obj;
    }

    cache->slabs = h;
    cache->active = h;
    cache->slab_count++;
    cache->total_objects += cache->objs_per_slab;
    g_pages_total++;
    g_pages_in_use++;
    return h;
}

static void *slab_alloc(kmem_cache_t *cache)
{
    struct slab_hdr *h;
    void *obj;

    if (!cache || !cache->in_use)
        return NULL;
    h = cache->active;
    if (!h || (h->free_count == 0 && h->free_list == NULL)) {
        for (h = cache->slabs; h; h = h->next) {
            if (h == cache->active)
                continue;
            if (h->free_count > 0 || h->free_list != NULL)
                break;
        }
        if (!h)
            h = slab_new(cache);
        if (!h)
            return NULL;
        cache->active = h;
    }
    obj = slab_take_object(h);
    if (!obj)
        return NULL;
    cache->used_objects++;
    g_allocations++;
    return obj;
}

static void slab_free(kmem_cache_t *cache, void *ptr)
{
    struct slab_hdr *h;
    uint32_t idx;

    if (!cache) {
        g_invalid_frees++;
        return;
    }
    h = heap_find_page(ptr);
    if (!h || h->cache != cache) {
        g_invalid_frees++;
        return;
    }
    if (!slab_object_index(h, ptr, &idx)) {
        g_invalid_frees++;
        return;
    }
    if (!slab_bit_test(h, idx)) {
        g_double_frees++;
        return;
    }
    slab_bit_clear(h, idx);
    *(void **)ptr = h->free_list;
    h->free_list = ptr;
    h->free_count++;
    if (cache->used_objects > 0)
        cache->used_objects--;
    cache->active = h;
    g_frees++;
}

static void *large_alloc(uint32_t size)
{
    uint32_t hdr = hdr_size();
    uint32_t want;
    uint32_t pages;
    void *base;
    struct slab_hdr *h;

    if (size > 0xFFFFFFFFu - hdr)
        return NULL;
    want = size + hdr;
    pages = (want + HEAP_PAGE_MASK) / HEAP_PAGE_SIZE;
    base = g_ops.alloc_pages(g_ops.ud, pages);
    if (!base)
        return NULL;

    h = (struct slab_hdr *)base;
    h->magic = HEAP_MAGIC_LARGE;
    h->obj_size = 0;
    h->page_count = pages;
    h->free_count = 0;
    h->free_list = NULL;
    h->cache = NULL;
    h->next = g_large_list;
    g_large_list = h;

    g_pages_total += pages;
    g_pages_in_use += pages;
    g_large_count++;
    g_large_bytes += pages * HEAP_PAGE_SIZE;
    g_allocations++;
    return (uint8_t *)base + hdr;
}

static bool heap_init_locked(const heap_ops_t *ops)
{
    uint32_t i;
    void *meta;

    heap_assert_locked();
    g_ready = false;
    g_caches = NULL;
    g_large_list = NULL;
    g_builtin = NULL;
    g_pools = NULL;
    g_pages_total = 0;
    g_pages_in_use = 0;
    g_large_count = 0;
    g_large_bytes = 0;
    g_allocations = 0;
    g_frees = 0;
    g_double_frees = 0;
    g_invalid_frees = 0;
    g_freelist_corruptions = 0;

    if (!ops || !ops->alloc_pages || !ops->free_pages)
        return false;
    g_ops = *ops;
    meta = g_ops.alloc_pages(g_ops.ud, 1);
    if (!meta)
        return false;
    heap_zero(meta, HEAP_PAGE_SIZE);
    g_builtin = (kmem_cache_t *)meta;
    g_pools = g_builtin + HEAP_CLASS_COUNT;

    for (i = 0; i < HEAP_CLASS_COUNT; i++) {
        if (!cache_setup(&g_builtin[i], "kmalloc", g_class_sizes[i], true))
            return false;
    }
    for (i = 0; i < HEAP_CLASS_COUNT; i++) {
        g_builtin[i].next = (i + 1u < HEAP_CLASS_COUNT)
                                ? &g_builtin[i + 1u]
                                : NULL;
    }
    g_caches = &g_builtin[0];

    g_ready = true;
    return true;
}

bool heap_init(const heap_ops_t *ops)
{
    uint32_t lf = spin_lock_irqsave(&g_heap_lock);
    bool ok = heap_init_locked(ops);
    spin_unlock_irqrestore(&g_heap_lock, lf);
    return ok;
}

bool heap_ready(void)
{
    return g_ready;
}

static void *kmalloc_locked(uint32_t size)
{
    uint32_t i;

    heap_assert_locked();
    if (!g_ready || size == 0)
        return NULL;
    for (i = 0; i < HEAP_CLASS_COUNT; i++) {
        if (size <= g_class_sizes[i])
            return slab_alloc(&g_builtin[i]);
    }
    return large_alloc(size);
}

void *kmalloc(uint32_t size)
{
    uint32_t lf = spin_lock_irqsave(&g_heap_lock);
    void *p = kmalloc_locked(size);
    spin_unlock_irqrestore(&g_heap_lock, lf);
    return p;
}

void *kzalloc(uint32_t size)
{
    void *p = kmalloc(size);
    if (p)
        heap_zero(p, size);
    return p;
}

uint32_t heap_object_size(void *ptr)
{
    struct slab_hdr *h;
    uint32_t idx;

    if (!ptr || !g_ready)
        return 0;
    h = heap_find_page(ptr);
    if (!h)
        return 0;
    if (h->magic == HEAP_MAGIC_SLAB) {
        if (!slab_object_index(h, ptr, &idx) ||
            !slab_bit_test(h, idx))
            return 0;
        return h->obj_size;
    }
    if (h->magic == HEAP_MAGIC_LARGE) {
        uint32_t hdr = hdr_size();

        if (h->page_count == 0 ||
            (uint8_t *)ptr != (uint8_t *)h + hdr)
            return 0;
        return h->page_count * HEAP_PAGE_SIZE - hdr;
    }
    return 0;
}

static void large_free(struct slab_hdr *h, void *ptr)
{
    uint8_t *base = (uint8_t *)h;
    uint32_t pages = h ? h->page_count : 0;
    struct slab_hdr **link;

    if (!h || !ptr || h->magic != HEAP_MAGIC_LARGE ||
        (uint8_t *)ptr != base + hdr_size() || pages == 0) {
        g_invalid_frees++;
        return;
    }
    link = &g_large_list;
    while (*link && *link != h)
        link = &(*link)->next;
    if (!*link) {
        g_invalid_frees++;
        return;
    }
    *link = h->next;
    g_pages_total -= pages;
    g_pages_in_use -= pages;
    if (g_large_count > 0)
        g_large_count--;
    if (g_large_bytes >= pages * HEAP_PAGE_SIZE)
        g_large_bytes -= pages * HEAP_PAGE_SIZE;
    h->magic = 0;
    g_ops.free_pages(g_ops.ud, h, pages);
    g_frees++;
}

static void kfree_locked(void *ptr)
{
    struct slab_hdr *h;

    heap_assert_locked();
    if (!ptr || !g_ready)
        return;
    h = heap_find_page(ptr);
    if (!h) {
        g_invalid_frees++;
        return;
    }
    if (h->magic == HEAP_MAGIC_SLAB) {
        slab_free(h->cache, ptr);
        return;
    }
    if (h->magic == HEAP_MAGIC_LARGE) {
        large_free(h, ptr);
        return;
    }
    g_invalid_frees++;
}

void kfree(void *ptr)
{
    uint32_t lf = spin_lock_irqsave(&g_heap_lock);
    kfree_locked(ptr);
    spin_unlock_irqrestore(&g_heap_lock, lf);
}

static void *krealloc_locked(void *ptr, uint32_t size)
{
    uint32_t cap;
    void *next;

    heap_assert_locked();
    if (!ptr)
        return kmalloc(size);
    if (size == 0) {
        kfree_locked(ptr);
        return NULL;
    }

    cap = heap_object_size(ptr);
    if (cap >= size)
        return ptr;

    next = kmalloc(size);
    if (!next)
        return NULL;
    heap_copy(next, ptr, cap);
    kfree_locked(ptr);
    return next;
}

void *krealloc(void *ptr, uint32_t size)
{
    uint32_t lf = spin_lock_irqsave(&g_heap_lock);
    void *p = krealloc_locked(ptr, size);
    spin_unlock_irqrestore(&g_heap_lock, lf);
    return p;
}

static kmem_cache_t *kmem_cache_create_locked(const char *name,
                                              uint32_t obj_size)
{
    kmem_cache_t *cache = NULL;
    uint32_t i;

    heap_assert_locked();
    if (!g_ready || obj_size == 0)
        return NULL;
    for (i = 0; i < HEAP_MAX_POOLS; i++) {
        if (!g_pools[i].in_use) {
            cache = &g_pools[i];
            break;
        }
    }
    if (!cache)
        return NULL;
    if (!cache_setup(cache, name ? name : "pool", obj_size, false)) {
        cache->in_use = false;
        return NULL;
    }
    cache->next = g_caches;
    g_caches = cache;
    return cache;
}

kmem_cache_t *kmem_cache_create(const char *name, uint32_t obj_size)
{
    uint32_t lf = spin_lock_irqsave(&g_heap_lock);
    kmem_cache_t *c = kmem_cache_create_locked(name, obj_size);
    spin_unlock_irqrestore(&g_heap_lock, lf);
    return c;
}

static void kmem_cache_destroy_locked(kmem_cache_t *cache)
{
    struct slab_hdr *h;
    kmem_cache_t **link;

    heap_assert_locked();
    if (!cache || !g_ready || cache->builtin || !cache->in_use)
        return;

    for (link = &g_caches; *link; link = &(*link)->next) {
        if (*link == cache) {
            *link = cache->next;
            break;
        }
    }

    h = cache->slabs;
    while (h) {
        struct slab_hdr *next = h->next;
        h->magic = 0;
        g_ops.free_pages(g_ops.ud, h, 1);
        if (g_pages_total > 0)
            g_pages_total--;
        if (g_pages_in_use > 0)
            g_pages_in_use--;
        h = next;
    }

    cache->slabs = NULL;
    cache->active = NULL;
    cache->slab_count = 0;
    cache->total_objects = 0;
    cache->used_objects = 0;
    cache->next = NULL;
    cache->in_use = false;
}

void kmem_cache_destroy(kmem_cache_t *cache)
{
    uint32_t lf = spin_lock_irqsave(&g_heap_lock);
    kmem_cache_destroy_locked(cache);
    spin_unlock_irqrestore(&g_heap_lock, lf);
}

static void *kmem_cache_alloc_locked(kmem_cache_t *cache)
{
    heap_assert_locked();
    if (!g_ready || !cache || !cache->in_use)
        return NULL;
    return slab_alloc(cache);
}

void *kmem_cache_alloc(kmem_cache_t *cache)
{
    uint32_t lf = spin_lock_irqsave(&g_heap_lock);
    void *p = kmem_cache_alloc_locked(cache);
    spin_unlock_irqrestore(&g_heap_lock, lf);
    return p;
}

static void kmem_cache_free_locked(kmem_cache_t *cache, void *ptr)
{
    heap_assert_locked();
    if (!g_ready || !ptr)
        return;
    if (!cache || !cache->in_use) {
        g_invalid_frees++;
        return;
    }
    slab_free(cache, ptr);
}

void kmem_cache_free(kmem_cache_t *cache, void *ptr)
{
    uint32_t lf = spin_lock_irqsave(&g_heap_lock);
    kmem_cache_free_locked(cache, ptr);
    spin_unlock_irqrestore(&g_heap_lock, lf);
}

static void heap_get_stats_locked(heap_stats_t *out)
{
    kmem_cache_t *c;
    uint32_t objs_total = 0;
    uint32_t objs_used = 0;
    uint32_t slabs = 0;
    uint32_t used_bytes = 0;

    heap_assert_locked();
    if (!out)
        return;
    heap_zero(out, (uint32_t)sizeof(*out));

    for (c = g_caches; c; c = c->next) {
        if (!c->in_use)
            continue;
        objs_total += c->total_objects;
        objs_used += c->used_objects;
        slabs += c->slab_count;
        used_bytes += c->used_objects * c->obj_size;
    }

    out->pages_total = g_pages_total;
    out->pages_in_use = g_pages_in_use;
    out->slabs = slabs;
    out->objects_total = objs_total;
    out->objects_used = objs_used;
    out->bytes_total = g_pages_total * HEAP_PAGE_SIZE;
    out->bytes_used = used_bytes + g_large_bytes;
    out->large_count = g_large_count;
    out->large_bytes = g_large_bytes;
    out->allocations = g_allocations;
    out->frees = g_frees;
    out->double_frees = g_double_frees;
    out->invalid_frees = g_invalid_frees;
    out->freelist_corruptions = g_freelist_corruptions;
}

void heap_get_stats(heap_stats_t *out)
{
    uint32_t lf = spin_lock_irqsave(&g_heap_lock);
    heap_get_stats_locked(out);
    spin_unlock_irqrestore(&g_heap_lock, lf);
}

uint32_t heap_cache_count(void)
{
    uint32_t n = 0;
    kmem_cache_t *c;

    for (c = g_caches; c; c = c->next) {
        if (c->in_use)
            n++;
    }
    return n;
}

kmem_cache_t *heap_cache_at(uint32_t index)
{
    kmem_cache_t *c;

    for (c = g_caches; c; c = c->next) {
        if (!c->in_use)
            continue;
        if (index == 0)
            return c;
        index--;
    }
    return NULL;
}
