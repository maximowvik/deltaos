/* tests/test_heap.c — host-тест кучи ядра (пункт 1.2.3 TODO).
 *
 * Собирает kernel/heap.c на хосте (make test-heap) поверх фейковой RAM:
 * страницы выдаются из статического выровненного массива, поэтому
 * маска страницы в kfree() работает так же, как в ядре с identity-картой.
 * Проверяются size classes, повторное использование объектов, крупные
 * аллокации, krealloc/kzalloc, memory pools и статистика. */

#define _POSIX_C_SOURCE 200809L
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "kernel/heap.h"

#define FAKE_PAGES 96u
#define FAKE_RAM_SIZE (FAKE_PAGES * HEAP_PAGE_SIZE)

static uint8_t fake_ram[FAKE_RAM_SIZE] __attribute__((aligned(4096)));
static uint8_t page_used[FAKE_PAGES];
static uint32_t pages_granted;

static int checks;
static int failures;

static void check(int cond, const char *what)
{
    checks++;
    if (!cond) {
        failures++;
        printf("FAIL: %s\n", what);
    }
}

static void reset_fake(void)
{
    memset(page_used, 0, sizeof(page_used));
    memset(fake_ram, 0xA5, sizeof(fake_ram));
    pages_granted = 0;
}

static void *fake_alloc_pages(void *ud, uint32_t count)
{
    uint32_t i, j;

    (void)ud;
    if (count == 0 || count > FAKE_PAGES)
        return NULL;
    for (i = 0; i + count <= FAKE_PAGES; i++) {
        for (j = 0; j < count; j++)
            if (page_used[i + j])
                break;
        if (j != count)
            continue;
        for (j = 0; j < count; j++)
            page_used[i + j] = 1;
        pages_granted += count;
        memset(fake_ram + i * HEAP_PAGE_SIZE, 0, count * HEAP_PAGE_SIZE);
        return fake_ram + i * HEAP_PAGE_SIZE;
    }
    return NULL;
}

static void fake_free_pages(void *ud, void *page, uint32_t count)
{
    uint8_t *p = (uint8_t *)page;
    uint32_t i, idx;

    (void)ud;
    if (!p || p < fake_ram || p >= fake_ram + FAKE_RAM_SIZE)
        return;
    if (((uintptr_t)p & (HEAP_PAGE_SIZE - 1u)) != 0)
        return;
    idx = (uint32_t)(p - fake_ram) / HEAP_PAGE_SIZE;
    if (idx + count > FAKE_PAGES)
        return;
    for (i = 0; i < count; i++)
        page_used[idx + i] = 0;
    if (pages_granted >= count)
        pages_granted -= count;
}

static bool heap_up(void)
{
    heap_ops_t ops;

    reset_fake();
    ops.ud = NULL;
    ops.alloc_pages = fake_alloc_pages;
    ops.free_pages = fake_free_pages;
    return heap_init(&ops);
}

static uint32_t live_pages(void)
{
    uint32_t i, n = 0;
    for (i = 0; i < FAKE_PAGES; i++)
        n += page_used[i] ? 1u : 0u;
    return n;
}

static void test_init(void)
{
    heap_ops_t ops;

    check(!heap_init(NULL), "heap_init(NULL) rejected");
    ops.ud = NULL;
    ops.alloc_pages = fake_alloc_pages;
    ops.free_pages = NULL;
    check(!heap_init(&ops), "heap_init without free_pages rejected");
    check(!heap_ready(), "heap not ready after failed init");
    check(kmalloc(16) == NULL, "kmalloc on uninitialised heap is NULL");

    check(heap_up(), "heap init over fake pages");
    check(heap_ready(), "heap ready after init");
    check(kmalloc(0) == NULL, "kmalloc(0) is NULL");
    check(heap_object_size(NULL) == 0, "object size of NULL is 0");
    kfree(NULL);
    check(1, "kfree(NULL) is a no-op");
}

static void test_classes(void)
{
    static const uint32_t sizes[] = {1, 8, 16, 17, 40, 100, 300, 700, 1024};
    uint32_t i;

    check(heap_up(), "heap init for size classes");
    for (i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
        void *p = kmalloc(sizes[i]);
        uint32_t cap;

        check(p != NULL, "kmalloc returns memory");
        check(((uintptr_t)p & (HEAP_ALIGN - 1u)) == 0,
              "allocation is 16-byte aligned");
        cap = heap_object_size(p);
        check(cap >= sizes[i], "capacity covers the request");
        check(cap <= HEAP_MAX_SLAB_OBJECT,
              "slab class is not larger than the biggest class");
        memset(p, 0x5A, sizes[i]);
        check(((uint8_t *)p)[sizes[i] - 1] == 0x5A, "object is writable");
        kfree(p);
    }
    check(1, "size classes handled");
}

static void test_reuse(void)
{
    void *a;
    void *b;
    void *c;

    check(heap_up(), "heap init for reuse");
    a = kmalloc(32);
    b = kmalloc(32);
    check(a && b && a != b, "two allocations are distinct");

    kfree(a);
    c = kmalloc(32);
    check(c == a, "freed object is reused (LIFO free list)");
    kfree(b);
    kfree(c);

    check(live_pages() == 1, "one slab page backs 32-byte objects");
}

static void test_slab_growth(void)
{
    heap_stats_t st;
    void *ptrs[300];
    uint32_t i, n = 0;

    check(heap_up(), "heap init for slab growth");
    for (i = 0; i < 300; i++) {
        ptrs[i] = kmalloc(64);
        if (!ptrs[i])
            break;
        memset(ptrs[i], (int)(i & 0xFF), 64);
        n++;
    }
    check(n == 300, "300 objects of 64 bytes fit");

    heap_get_stats(&st);
    check(st.slabs >= 5, "several slabs are allocated");
    check(st.objects_used >= 300, "stats count live objects");
    check(st.objects_total >= st.objects_used, "total objects >= used");
    check(st.bytes_used >= 300 * 64, "bytes_used covers live objects");

    for (i = 0; i < n; i++)
        kfree(ptrs[i]);
    heap_get_stats(&st);
    check(st.objects_used == 0, "stats drop to zero after frees");
    check(st.slabs >= 5, "empty slabs stay cached for reuse");
}

static void test_large(void)
{
    heap_stats_t st;
    uint8_t *p;
    uint32_t i;

    check(heap_up(), "heap init for large allocations");
    p = (uint8_t *)kmalloc(5000);
    check(p != NULL, "large allocation succeeds");
    check(heap_object_size(p) >= 5000, "large capacity covers request");
    for (i = 0; i < 5000; i += 512)
        p[i] = (uint8_t)i;
    for (i = 0; i < 5000; i += 512)
        check(p[i] == (uint8_t)i, "large allocation is writable");

    heap_get_stats(&st);
    check(st.large_count == 1, "stats count one large allocation");
    check(st.large_bytes >= 8192, "large allocation spans pages");

    kfree(p);
    heap_get_stats(&st);
    check(st.large_count == 0, "large allocation released");
    check(st.large_bytes == 0, "large bytes released");
    check(live_pages() == 0, "pages returned to the page allocator");
}

static void test_kzalloc_krealloc(void)
{
    uint8_t *p;
    uint8_t *q;
    uint32_t i;
    int all_zero = 1;

    check(heap_up(), "heap init for kzalloc/krealloc");
    p = (uint8_t *)kzalloc(700);
    check(p != NULL, "kzalloc succeeds");
    for (i = 0; i < 700; i++)
        if (p[i] != 0)
            all_zero = 0;
    check(all_zero, "kzalloc zeroes memory");
    for (i = 0; i < 700; i++)
        p[i] = (uint8_t)(i * 3u);

    q = (uint8_t *)krealloc(p, 2000);
    check(q != NULL, "krealloc grows");
    check(heap_object_size(q) >= 2000, "grown capacity covers request");
    for (i = 0; i < 700; i++)
        check(q[i] == (uint8_t)(i * 3u), "krealloc preserves contents");

    p = (uint8_t *)krealloc(q, 100);
    check(p == q, "krealloc keeps buffer when capacity is enough");
    p = (uint8_t *)krealloc(p, 0);
    check(p == NULL, "krealloc(ptr, 0) frees and returns NULL");
    check(krealloc(NULL, 24) != NULL, "krealloc(NULL, n) allocates");
}

static void test_pools(void)
{
    kmem_cache_t *pool;
    void *a;
    void *b;
    uint32_t before;

    check(heap_up(), "heap init for memory pools");
    pool = kmem_cache_create("fsnodes", 48);
    check(pool != NULL, "custom pool created");
    check(pool->obj_size == 48, "pool object size keeps alignment");
    check(pool->objs_per_slab > 0, "pool carves objects per slab");

    a = kmem_cache_alloc(pool);
    b = kmem_cache_alloc(pool);
    check(a && b && a != b, "pool returns distinct objects");
    check(((uintptr_t)a & (HEAP_ALIGN - 1u)) == 0, "pool object aligned");

    kmem_cache_free(pool, a);
    check(kmem_cache_alloc(pool) == a, "pool reuses freed object");

    check(kmem_cache_create("too-big", HEAP_PAGE_SIZE) == NULL,
          "pool larger than a slab is rejected");

    before = live_pages();
    kmem_cache_destroy(pool);
    check(live_pages() < before, "destroy returns slab pages");
    kmem_cache_destroy(NULL);
    kmem_cache_free(NULL, NULL);
    check(1, "destroy/free tolerate NULL");
}

static void test_stats(void)
{
    heap_stats_t st;
    void *p;

    check(heap_up(), "heap init for stats");
    heap_get_stats(NULL);

    heap_get_stats(&st);
    check(st.pages_total == 0 && st.objects_used == 0,
          "fresh heap has no pages");

    p = kmalloc(100);
    heap_get_stats(&st);
    check(st.pages_total == 1, "one page for the first slab");
    check(st.pages_in_use == st.pages_total, "in-use pages match total");
    check(st.bytes_total == HEAP_PAGE_SIZE, "bytes_total is page capacity");
    check(st.bytes_used >= 100, "bytes_used counts the live object");
    kfree(p);

    p = kmalloc(10000);
    heap_get_stats(&st);
    check(st.pages_total >= 3, "large allocation adds pages");
    kfree(p);
    heap_get_stats(&st);
    check(st.objects_used == 0, "all objects released");
}

int main(void)
{
    test_init();
    test_classes();
    test_reuse();
    test_slab_growth();
    test_large();
    test_kzalloc_krealloc();
    test_pools();
    test_stats();

    printf("%d checks, %d failure(s)\n", checks, failures);
    if (failures) {
        printf("HEAP TEST: FAIL\n");
        return 1;
    }
    printf("HEAP TEST: PASS\n");
    return 0;
}
