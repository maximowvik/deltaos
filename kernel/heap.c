/* kernel/heap.c — slab-аллокатор кучи ядра (TODO 1.2.3).
 *
 * Слой без железа: страницы приходят через heap_ops_t, поэтому файл
 * собирается на хосте без physmem (tests/test_heap.c). См. heap.h. */

#include <stddef.h>

#include "heap.h"
#include "spinlock.h"

/* SMP-001: единый рекурсивный лок slab-кучи. */
static spinlock_t g_heap_lock = SPINLOCK_INIT;

#define HEAP_MAGIC_SLAB  0x534C4142u /* 'SLAB' */
#define HEAP_MAGIC_LARGE 0x4C524745u /* 'LRGE' */

struct slab_hdr {
    uint32_t magic;
    uint32_t obj_size;
    uint32_t page_count;
    uint32_t free_count;
    void *free_list;
    kmem_cache_t *cache;
    struct slab_hdr *next;
};

static const uint32_t g_class_sizes[HEAP_CLASS_COUNT] = {
    16u, 32u, 64u, 128u, 256u, 512u, 1024u
};

static heap_ops_t g_ops;
static bool g_ready;

static kmem_cache_t g_builtin[HEAP_CLASS_COUNT];
static kmem_cache_t g_pools[HEAP_MAX_POOLS];
static kmem_cache_t *g_caches;

static uint32_t g_pages_total;
static uint32_t g_pages_in_use;
static uint32_t g_large_count;
static uint32_t g_large_bytes;

static uint32_t align_up(uint32_t v, uint32_t a)
{
    return (v + a - 1u) & ~(a - 1u);
}

static uint32_t hdr_size(void)
{
    return align_up((uint32_t)sizeof(struct slab_hdr), HEAP_ALIGN);
}

static struct slab_hdr *hdr_of(const void *ptr)
{
    return (struct slab_hdr *)((uintptr_t)ptr & ~(uintptr_t)HEAP_PAGE_MASK);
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
    struct slab_hdr *h = cache->active;
    void *obj;

    if (!h || h->free_count == 0) {
        h = cache->slabs;
        while (h && h->free_count == 0)
            h = h->next;
        if (!h)
            h = slab_new(cache);
        if (!h)
            return NULL;
        cache->active = h;
    }

    obj = h->free_list;
    if (!obj)
        return NULL;
    h->free_list = *(void **)obj;
    h->free_count--;
    cache->used_objects++;
    return obj;
}

static void slab_free(kmem_cache_t *cache, void *ptr)
{
    struct slab_hdr *h = hdr_of(ptr);

    if (!cache)
        return;
    if (h->magic != HEAP_MAGIC_SLAB || h->cache != cache)
        return;
    if (h->free_count >= cache->objs_per_slab)
        return;

    *(void **)ptr = h->free_list;
    h->free_list = ptr;
    h->free_count++;
    if (cache->used_objects > 0)
        cache->used_objects--;
    cache->active = h;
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
    h->next = NULL;

    g_pages_total += pages;
    g_pages_in_use += pages;
    g_large_count++;
    g_large_bytes += pages * HEAP_PAGE_SIZE;
    return (uint8_t *)base + hdr;
}

static bool heap_init_locked(const heap_ops_t *ops)
{
    uint32_t i;

    g_ready = false;
    g_caches = NULL;
    g_pages_total = 0;
    g_pages_in_use = 0;
    g_large_count = 0;
    g_large_bytes = 0;
    heap_zero(g_builtin, (uint32_t)sizeof(g_builtin));
    heap_zero(g_pools, (uint32_t)sizeof(g_pools));

    if (!ops || !ops->alloc_pages || !ops->free_pages)
        return false;
    g_ops = *ops;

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

    if (!ptr || !g_ready)
        return 0;
    h = hdr_of(ptr);
    if (h->magic == HEAP_MAGIC_SLAB)
        return h->obj_size;
    if (h->magic == HEAP_MAGIC_LARGE) {
        uint32_t hdr = hdr_size();
        if (h->page_count == 0)
            return 0;
        return h->page_count * HEAP_PAGE_SIZE - hdr;
    }
    return 0;
}

static void kfree_locked(void *ptr)
{
    struct slab_hdr *h;

    if (!ptr || !g_ready)
        return;
    h = hdr_of(ptr);

    if (h->magic == HEAP_MAGIC_SLAB) {
        slab_free(h->cache, ptr);
        return;
    }
    if (h->magic == HEAP_MAGIC_LARGE) {
        uint32_t pages = h->page_count;
        if (pages == 0)
            return;
        g_pages_total -= pages;
        g_pages_in_use -= pages;
        if (g_large_count > 0)
            g_large_count--;
        if (g_large_bytes >= pages * HEAP_PAGE_SIZE)
            g_large_bytes -= pages * HEAP_PAGE_SIZE;
        h->magic = 0;
        g_ops.free_pages(g_ops.ud, h, pages);
    }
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

    if (!ptr)
        return kmalloc(size);
    if (size == 0) {
        kfree(ptr);
        return NULL;
    }

    cap = heap_object_size(ptr);
    if (cap >= size)
        return ptr;

    next = kmalloc(size);
    if (!next)
        return NULL;
    heap_copy(next, ptr, cap);
    kfree(ptr);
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

    if (!cache || !g_ready || cache->builtin)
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
    if (!g_ready || !cache || !ptr)
        return;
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
