/* tests/test_syscall_safe_copy.c — host-тесты SYS-001/SYS-004
 * (make test-syscall).
 *
 * Проверяют границу syscall для пользовательских буферов:
 *   - копирование через границу страниц;
 *   - unmapped page в середине диапазона (без частичной записи);
 *   - read-only destination и COW-страницу;
 *   - некорректные и переполняющиеся длины;
 *   - лимит SYS_USER_COPY_MAX и семантику частичного копирования;
 *   - pipe read/write через kernel buffer и частичное копирование чанков;
 *   - файловое read/write (POSIX fd-слой) с буферами на границе страниц
 *     и некорректными user pointers (TEST-003 FS regression);
 *   - copy_user_string для путей файловых syscall: граница страниц,
 *     unmapped/слишком длинная строка, копирование в kernel buffer
 *     (TEST-004: VFS не получает user pointer).
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>

#include "kernel/syscall_internal.h"

#define UPAGE 4096u
#define MAX_PAGES 8u

typedef struct {
    uintptr_t va;
    uint8_t *mem;
    uint32_t flags;
    int used;
} fake_page_t;

static fake_page_t g_pages[MAX_PAGES];
/* Единая арена: соседние виртуальные страницы лежат подряд, поэтому
 * буфер через границу страницы реально пересекает две страницы. */
static uint8_t g_mem[MAX_PAGES * UPAGE];
static vm_space_t g_space;
static process_t g_proc;
static int g_cow_calls;
static int g_copy_page_calls;
static int g_copy_page_fail_after; /* -1: без инъекции; N: разрешить N вызовов */

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
        return 1; \
    } \
} while (0)

static void reset_user(void)
{
    memset(g_pages, 0, sizeof(g_pages));
    memset(g_mem, 0, sizeof(g_mem));
    memset(&g_space, 0, sizeof(g_space));
    memset(&g_proc, 0, sizeof(g_proc));
    g_proc.pid = 1;
    g_proc.is_user = 1;
    g_proc.vm = &g_space;
    g_cow_calls = 0;
    g_copy_page_calls = 0;
    g_copy_page_fail_after = -1;
}

static uint8_t *map_page(uintptr_t va, uint32_t flags)
{
    uintptr_t slot;

    if (va < 0x400000u || (va & (UPAGE - 1u)) != 0)
        return NULL;
    slot = (va - 0x400000u) / UPAGE;
    if (slot >= MAX_PAGES)
        return NULL;
    g_pages[slot].va = va;
    g_pages[slot].mem = &g_mem[slot * UPAGE];
    g_pages[slot].flags = flags;
    g_pages[slot].used = 1;
    return g_pages[slot].mem;
}

static uint8_t *user_ptr(uintptr_t va)
{
    unsigned i;

    for (i = 0; i < MAX_PAGES; i++) {
        if (g_pages[i].used && va >= g_pages[i].va &&
            va < g_pages[i].va + UPAGE)
            return g_pages[i].mem + (va - g_pages[i].va);
    }
    return NULL;
}

int proc_current_pid(void)
{
    return 1;
}

const process_t *proc_find(int pid)
{
    return pid == 1 ? &g_proc : NULL;
}

bool vm_translate(const vm_space_t *space, uintptr_t virt,
                  uint64_t *phys_out, uint32_t *flags_out)
{
    unsigned i;

    (void)space;
    for (i = 0; i < MAX_PAGES; i++) {
        fake_page_t *p = &g_pages[i];
        if (!p->used || !(p->flags & VM_PAGE_PRESENT))
            continue;
        if (virt >= p->va && virt < p->va + UPAGE) {
            if (phys_out)
                *phys_out = (uint64_t)(uintptr_t)(p->mem + (virt - p->va));
            if (flags_out) {
                *flags_out = p->flags;
                if (p->flags & VM_PAGE_COW)
                    *flags_out |= VM_PAGE_COW;
            }
            return true;
        }
    }
    return false;
}

int vm_cow_resolve(vm_space_t *space, uintptr_t virt)
{
    unsigned i;

    (void)space;
    g_cow_calls++;
    for (i = 0; i < MAX_PAGES; i++) {
        fake_page_t *p = &g_pages[i];
        if (p->used && virt >= p->va && virt < p->va + UPAGE) {
            p->flags |= VM_PAGE_WRITABLE;
            p->flags &= ~VM_PAGE_COW;
            return VM_OK;
        }
    }
    return VM_OK;
}

int vm_user_copy_page(vm_space_t *space, uintptr_t virt, int write,
                      vm_user_copy_page_fn fn, void *ctx)
{
    unsigned i;

    (void)space;
    g_copy_page_calls++;
    if (g_copy_page_fail_after >= 0 &&
        g_copy_page_calls > g_copy_page_fail_after)
        return -1;
    for (i = 0; i < MAX_PAGES; i++) {
        fake_page_t *p = &g_pages[i];
        uint32_t page_off;
        if (!p->used || !(p->flags & VM_PAGE_PRESENT))
            continue;
        if (virt < p->va || virt >= p->va + UPAGE)
            continue;
        if (!(p->flags & VM_PAGE_USER))
            return -1;
        if (write && !(p->flags & VM_PAGE_WRITABLE)) {
            if (!(p->flags & VM_PAGE_COW))
                return -1;
            if (vm_cow_resolve(&g_space, virt) != VM_OK)
                return -1;
        }
        page_off = (uint32_t)(virt & (UPAGE - 1u));
        return fn(ctx, p->mem, page_off, (uint32_t)(UPAGE - page_off));
    }
    return -1;
}

void *kmalloc(uint32_t size)
{
    return malloc(size ? size : 1u);
}

void *krealloc(void *ptr, uint32_t size)
{
    return realloc(ptr, size ? size : 1u);
}

void kfree(void *ptr)
{
    free(ptr);
}

/* TEST-003: fake-файл для проверки файлового read/write через границу
 * страниц на уровне POSIX fd syscall-слоя (sys_fd_read/sys_fd_write). */
static uint8_t g_fs_read_data[2048];
static uint32_t g_fs_read_size;
static uint8_t g_fs_write_data[8192];
static uint32_t g_fs_write_len;
static int g_fs_write_calls;

int fs_stat_path(const char *path, uint32_t *size, int *is_dir)
{
    if (path && strcmp(path, "/TEST.TXT") == 0) {
        if (size)
            *size = g_fs_read_size;
        if (is_dir)
            *is_dir = 0;
        return 1;
    }
    if (size)
        *size = 0;
    if (is_dir)
        *is_dir = 0;
    return 0;
}

int fs_read_file_full(const char *path, void *buffer, unsigned capacity,
                      unsigned *out_len)
{
    unsigned n;

    if (!path || strcmp(path, "/TEST.TXT") != 0 || !buffer)
        return 0;
    n = g_fs_read_size < capacity ? g_fs_read_size : capacity;
    memcpy(buffer, g_fs_read_data, n);
    if (out_len)
        *out_len = n;
    return 1;
}

int fs_write_file_full(const char *path, const void *buffer, unsigned length)
{
    (void)path;
    g_fs_write_calls++;
    if (length == 0) {
        g_fs_write_len = 0;
        return 1;
    }
    if (length > sizeof(g_fs_write_data))
        return 0;
    if (buffer)
        memcpy(g_fs_write_data, buffer, length);
    g_fs_write_len = length;
    return 1;
}

static int test_copy_boundary(void)
{
    uint8_t dst[16];
    uint8_t src[16];
    uint8_t *p;
    unsigned i;

    reset_user();
    CHECK(map_page(0x400000u, VM_PAGE_PRESENT | VM_PAGE_USER |
                               VM_PAGE_WRITABLE) != NULL, "map page 0");
    CHECK(map_page(0x401000u, VM_PAGE_PRESENT | VM_PAGE_USER |
                               VM_PAGE_WRITABLE) != NULL, "map page 1");

    p = user_ptr(0x400000u + UPAGE - 8u);
    CHECK(p != NULL, "user pointer near boundary");
    for (i = 0; i < 16u; i++)
        p[i] = (uint8_t)(0xA0u + i);
    memset(dst, 0, sizeof(dst));
    CHECK(copy_from_user(dst, 0x400000u + UPAGE - 8u, 16u) == 0,
          "copy_from_user across page boundary");
    for (i = 0; i < 16u; i++)
        CHECK(dst[i] == (uint8_t)(0xA0u + i), "boundary read data");

    for (i = 0; i < 16u; i++)
        src[i] = (uint8_t)(0x30u + i);
    CHECK(copy_to_user(0x400000u + UPAGE - 8u, src, 16u) == 0,
          "copy_to_user across page boundary");
    p = user_ptr(0x400000u + UPAGE - 8u);
    CHECK(p != NULL, "user pointer after boundary write");
    for (i = 0; i < 16u; i++)
        CHECK(p[i] == src[i], "boundary write data");
    return 0;
}

static int test_unmapped_middle(void)
{
    uint8_t dst[64];
    uint8_t src[64];
    uint8_t *p0;
    unsigned i;

    reset_user();
    CHECK(map_page(0x400000u, VM_PAGE_PRESENT | VM_PAGE_USER |
                               VM_PAGE_WRITABLE) != NULL, "map page 0");
    CHECK(map_page(0x402000u, VM_PAGE_PRESENT | VM_PAGE_USER |
                               VM_PAGE_WRITABLE) != NULL, "map page 2");
    p0 = user_ptr(0x400000u + UPAGE - 16u);
    CHECK(p0 != NULL, "first page pointer");
    memset(p0, 0x5A, 16u);
    memset(dst, 0, sizeof(dst));
    memset(src, 0x77, sizeof(src));

    CHECK(!is_user_ptr_valid((const void *)(uintptr_t)(0x400000u + UPAGE - 8u),
                             32u), "valid rejects unmapped middle page");
    CHECK(!is_user_ptr_writable((const void *)(uintptr_t)(0x400000u + UPAGE - 8u),
                                32u), "writable rejects unmapped middle page");
    CHECK(copy_from_user(dst, 0x400000u + UPAGE - 8u, 32u) == -1,
          "copy_from_user rejects unmapped middle page");
    CHECK(copy_to_user(0x400000u + UPAGE - 8u, src, 32u) == -1,
          "copy_to_user rejects unmapped middle page");
    for (i = 0; i < 16u; i++)
        CHECK(p0[i] == 0x5A, "no partial write before unmapped page");
    return 0;
}

static int test_readonly_and_cow(void)
{
    uint8_t dst[8];
    uint8_t *p;

    reset_user();
    p = map_page(0x400000u, VM_PAGE_PRESENT | VM_PAGE_USER);
    CHECK(p != NULL, "map read-only page");
    memcpy(p, "readonly", 8u);
    memset(dst, 0, sizeof(dst));
    CHECK(is_user_ptr_valid((const void *)(uintptr_t)0x400000u, 8u),
          "valid accepts read-only page");
    CHECK(!is_user_ptr_writable((const void *)(uintptr_t)0x400000u, 8u),
          "writable rejects read-only page");
    CHECK(copy_from_user(dst, 0x400000u, 8u) == 0 &&
          memcmp(dst, "readonly", 8u) == 0, "read from read-only page");
    CHECK(copy_to_user(0x400000u, "write", 5u) == -1,
          "write to read-only destination rejected");
    CHECK(memcmp(p, "readonly", 8u) == 0,
          "read-only destination unchanged");

    reset_user();
    CHECK(map_page(0x401000u, VM_PAGE_PRESENT | VM_PAGE_USER |
                               VM_PAGE_COW) != NULL, "map COW page");
    g_cow_calls = 0;
    CHECK(is_user_ptr_writable((const void *)(uintptr_t)0x401000u, 16u),
          "COW page accepted as writable");
    CHECK(g_cow_calls > 0, "COW resolved on writable validation");
    CHECK(copy_to_user(0x401000u, "cow", 3u) == 0, "write into COW page");
    p = user_ptr(0x401000u);
    CHECK(p != NULL && memcmp(p, "cow", 3u) == 0, "COW data written");
    return 0;
}

static int test_invalid_lengths(void)
{
    uint8_t dst[8];
    uint8_t src[8];

    reset_user();
    memset(dst, 0, sizeof(dst));
    memset(src, 0, sizeof(src));
    CHECK(!is_user_ptr_valid(NULL, 1u), "null pointer rejected");
    CHECK(!is_user_ptr_writable(NULL, 0u), "null pointer rejected for zero size");
    CHECK(is_user_ptr_valid((const void *)(uintptr_t)0x400000u, 0u),
          "zero size in allowed range accepted");
    CHECK(!is_user_ptr_valid((const void *)(uintptr_t)0x400000u, 0xFFFFFFFFu),
          "huge length rejected");
    CHECK(!is_user_ptr_valid((const void *)(uintptr_t)0x7FFFFFFFu, 1u),
          "address above user range rejected");
    CHECK(copy_from_user(dst, 0x400000u, 0xFFFFFFFFu) == -1,
          "copy_from_user rejects huge length");
    CHECK(copy_to_user(0x400000u, src, 0xFFFFFFFFu) == -1,
          "copy_to_user rejects huge length");
    CHECK(copy_from_user(dst, 0x400000u, 0u) == 0,
          "copy_from_user zero length");
    CHECK(copy_to_user(0x400000u, src, 0u) == 0,
          "copy_to_user zero length");
    return 0;
}

static int test_copy_limit_and_partial(void)
{
    uint8_t dst[16];
    uint8_t src[16];
    uint8_t *p;
    unsigned i;

    reset_user();
    CHECK(map_page(0x400000u, VM_PAGE_PRESENT | VM_PAGE_USER |
                               VM_PAGE_WRITABLE) != NULL, "map page");
    p = user_ptr(0x400000u);
    CHECK(p != NULL, "limit test page pointer");
    p[0] = 0x77;
    memset(dst, 0xEE, sizeof(dst));
    memset(src, 0x33, sizeof(src));
    CHECK(copy_from_user(dst, 0x400000u, SYS_USER_COPY_MAX + 1u) == -1,
          "copy_from_user rejects above SYS_USER_COPY_MAX");
    CHECK(copy_to_user(0x400000u, src, SYS_USER_COPY_MAX + 1u) == -1,
          "copy_to_user rejects above SYS_USER_COPY_MAX");
    CHECK(dst[0] == 0xEE && p[0] == 0x77,
          "max-length rejection touches no memory");

    reset_user();
    CHECK(map_page(0x400000u, VM_PAGE_PRESENT | VM_PAGE_USER |
                               VM_PAGE_WRITABLE) != NULL, "map page 0");
    CHECK(map_page(0x401000u, VM_PAGE_PRESENT | VM_PAGE_USER |
                               VM_PAGE_WRITABLE) != NULL, "map page 1");
    p = user_ptr(0x400000u + UPAGE - 8u);
    CHECK(p != NULL, "boundary source pointer");
    for (i = 0; i < 16u; i++)
        p[i] = (uint8_t)(0x50u + i);
    memset(dst, 0xAA, sizeof(dst));
    g_copy_page_calls = 0;
    g_copy_page_fail_after = 1; /* первая страница ok, вторая падает */
    CHECK(copy_from_user(dst, 0x400000u + UPAGE - 8u, 16u) == -1,
          "copy_from_user reports mid-copy failure");
    for (i = 0; i < 16u; i++)
        CHECK(dst[i] == 0, "copy_from_user clears dst on mid-copy failure");

    reset_user();
    CHECK(map_page(0x400000u, VM_PAGE_PRESENT | VM_PAGE_USER |
                               VM_PAGE_WRITABLE) != NULL, "map write page 0");
    CHECK(map_page(0x401000u, VM_PAGE_PRESENT | VM_PAGE_USER |
                               VM_PAGE_WRITABLE) != NULL, "map write page 1");
    p = user_ptr(0x400000u + UPAGE - 8u);
    CHECK(p != NULL, "boundary destination pointer");
    for (i = 0; i < 16u; i++) {
        p[i] = 0x55;
        src[i] = (uint8_t)(0x10u + i);
    }
    g_copy_page_calls = 0;
    g_copy_page_fail_after = 1;
    CHECK(copy_to_user(0x400000u + UPAGE - 8u, src, 16u) == -1,
          "copy_to_user reports mid-copy failure");
    p = user_ptr(0x400000u + UPAGE - 8u);
    CHECK(p != NULL, "boundary destination pointer after failure");
    for (i = 0; i < 8u; i++)
        CHECK(p[i] == src[i], "partial prefix written before failure");
    for (i = 8u; i < 16u; i++)
        CHECK(p[i] == 0x55, "later page untouched after failure");
    g_copy_page_fail_after = -1;
    return 0;
}

static int test_pipe_boundary_and_chunks(void)
{
    int fds[2];
    uint8_t *p;
    unsigned i;

    reset_user();
    CHECK(map_page(0x400000u, VM_PAGE_PRESENT | VM_PAGE_USER |
                               VM_PAGE_WRITABLE) != NULL, "map write page");
    CHECK(map_page(0x401000u, VM_PAGE_PRESENT | VM_PAGE_USER |
                               VM_PAGE_WRITABLE) != NULL, "map write page 1");
    CHECK(map_page(0x403000u, VM_PAGE_PRESENT | VM_PAGE_USER |
                               VM_PAGE_WRITABLE) != NULL, "map read page");
    CHECK(map_page(0x404000u, VM_PAGE_PRESENT | VM_PAGE_USER |
                               VM_PAGE_WRITABLE) != NULL, "map read page 1");
    CHECK(sys_pipe_create_fds(fds) == 0, "pipe create");

    p = user_ptr(0x400000u + UPAGE - 16u);
    CHECK(p != NULL, "pipe write source pointer");
    for (i = 0; i < 512u; i++)
        p[i] = (uint8_t)(i ^ 0x5Au);
    CHECK(sys_fd_write(fds[1], (const void *)(uintptr_t)(0x400000u + UPAGE - 16u),
                       512u) == 512, "pipe write across page boundary");

    /* Read-only destination не должен потреблять данные из pipe. */
    CHECK(map_page(0x402000u, VM_PAGE_PRESENT | VM_PAGE_USER) != NULL,
          "map read-only destination");
    CHECK(sys_fd_read(fds[0], (void *)(uintptr_t)0x402000u, 512u) == -1,
          "pipe read rejects read-only destination");

    p = user_ptr(0x403000u + UPAGE - 16u);
    CHECK(p != NULL, "pipe read destination pointer");
    CHECK(sys_fd_read(fds[0], (void *)(uintptr_t)(0x403000u + UPAGE - 16u),
                      512u) == 512, "pipe read across page boundary");
    for (i = 0; i < 512u; i++)
        CHECK(p[i] == (uint8_t)(i ^ 0x5Au), "pipe data preserved across boundary");
    CHECK(sys_fd_close(fds[0]) == 0, "close pipe read end");
    CHECK(sys_fd_close(fds[1]) == 0, "close pipe write end");

    /* Частичное копирование: первый чанк (512 байт) читается, второй
     * (unmapped page) отклоняется; в pipe попадает ровно первый чанк. */
    reset_user();
    CHECK(map_page(0x401000u, VM_PAGE_PRESENT | VM_PAGE_USER |
                               VM_PAGE_WRITABLE) != NULL, "map chunk page");
    CHECK(map_page(0x405000u, VM_PAGE_PRESENT | VM_PAGE_USER |
                               VM_PAGE_WRITABLE) != NULL, "map drain page");
    p = user_ptr(0x401000u + UPAGE - 512u);
    CHECK(p != NULL, "chunk source pointer");
    for (i = 0; i < 512u; i++)
        p[i] = (uint8_t)(i + 1u);
    CHECK(sys_pipe_create_fds(fds) == 0, "pipe create for partial copy");
    CHECK(sys_fd_write(fds[1], (const void *)(uintptr_t)(0x401000u + UPAGE - 512u),
                       1024u) == 512, "partial chunk write returns 512");
    p = user_ptr(0x405000u);
    CHECK(p != NULL, "drain pointer");
    memset(p, 0, 512u);
    CHECK(sys_fd_read(fds[0], (void *)(uintptr_t)0x405000u, 512u) == 512,
          "drain first chunk");
    for (i = 0; i < 512u; i++)
        CHECK(p[i] == (uint8_t)(i + 1u), "first chunk data");
    CHECK(sys_fd_close(fds[0]) == 0, "close partial pipe read");
    CHECK(sys_fd_close(fds[1]) == 0, "close partial pipe write");

    /* Некорректный source не попадает в pipe. */
    reset_user();
    CHECK(map_page(0x406000u, VM_PAGE_PRESENT | VM_PAGE_USER |
                               VM_PAGE_WRITABLE) != NULL, "map invalid source");
    CHECK(sys_pipe_create_fds(fds) == 0, "pipe create for invalid source");
    CHECK(sys_fd_write(fds[1],
                       (const void *)(uintptr_t)(0x406000u + UPAGE - 16u),
                       512u) == -1, "pipe write rejects unmapped source");
    p = user_ptr(0x406000u);
    CHECK(p != NULL, "destination for EOF check");
    CHECK(sys_fd_close(fds[1]) == 0, "close invalid pipe write");
    CHECK(sys_fd_read(fds[0], (void *)(uintptr_t)0x406000u, 16u) == 0,
          "rejected pipe write leaves pipe empty");
    CHECK(sys_fd_close(fds[0]) == 0, "close invalid pipe read");
    return 0;
}

/* TEST-003: FS read/write с буферами на границе страниц. */
static int test_fs_read_write_page_boundary(void)
{
    uint8_t *p;
    uint8_t *p1;
    unsigned i;
    int fd;

    memset(g_fs_read_data, 0, sizeof(g_fs_read_data));
    for (i = 0; i < 768u; i++)
        g_fs_read_data[i] = (uint8_t)(0x40u + (i & 0x3Fu));
    g_fs_read_size = 768u;
    g_fs_write_len = 0;
    g_fs_write_calls = 0;

    /* Чтение файла в буфер, пересекающий границу двух страниц. */
    reset_user();
    CHECK(map_page(0x400000u, VM_PAGE_PRESENT | VM_PAGE_USER |
                               VM_PAGE_WRITABLE) != NULL, "map fs page 0");
    CHECK(map_page(0x401000u, VM_PAGE_PRESENT | VM_PAGE_USER |
                               VM_PAGE_WRITABLE) != NULL, "map fs page 1");
    fd = sys_fd_open("/TEST.TXT", SYS_O_RDONLY);
    CHECK(fd >= 3, "open read-only file");
    p = user_ptr(0x400000u + UPAGE - 16u);
    CHECK(p != NULL, "fs read destination pointer");
    memset(p, 0, 64u);
    CHECK(sys_fd_read(fd, (void *)(uintptr_t)(0x400000u + UPAGE - 16u),
                      64u) == 64, "fs read across page boundary");
    p = user_ptr(0x400000u + UPAGE - 16u);
    p1 = user_ptr(0x401000u);
    CHECK(p != NULL && p1 != NULL, "fs read boundary pages");
    for (i = 0; i < 16u; i++)
        CHECK(p[i] == g_fs_read_data[i], "fs read first page data");
    for (i = 0; i < 48u; i++)
        CHECK(p1[i] == g_fs_read_data[16u + i], "fs read second page data");
    CHECK(sys_fd_close(fd) == 0, "close read file");

    /* Некорректный unmapped приёмник: ошибка и pos не сдвигается. */
    reset_user();
    CHECK(map_page(0x400000u, VM_PAGE_PRESENT | VM_PAGE_USER |
                               VM_PAGE_WRITABLE) != NULL, "map unmapped test page");
    CHECK(map_page(0x402000u, VM_PAGE_PRESENT | VM_PAGE_USER |
                               VM_PAGE_WRITABLE) != NULL, "map unmapped test page 2");
    fd = sys_fd_open("/TEST.TXT", SYS_O_RDONLY);
    CHECK(fd >= 3, "open file for unmapped destination");
    CHECK(sys_fd_read(fd, (void *)(uintptr_t)(0x400000u + UPAGE - 8u),
                      32u) == -1, "fs read rejects unmapped middle page");
    p = user_ptr(0x400000u);
    CHECK(p != NULL, "fs read valid retry pointer");
    CHECK(sys_fd_read(fd, (void *)(uintptr_t)0x400000u, 16u) == 16,
          "fs read after failed destination");
    for (i = 0; i < 16u; i++)
        CHECK(p[i] == g_fs_read_data[i], "fs read failed copy did not advance");
    CHECK(sys_fd_close(fd) == 0, "close unmapped-read file");

    /* Read-only приёмник отклоняется. */
    reset_user();
    CHECK(map_page(0x400000u, VM_PAGE_PRESENT | VM_PAGE_USER |
                               VM_PAGE_WRITABLE) != NULL, "map ro retry page");
    CHECK(map_page(0x402000u, VM_PAGE_PRESENT | VM_PAGE_USER) != NULL,
          "map read-only destination");
    fd = sys_fd_open("/TEST.TXT", SYS_O_RDONLY);
    CHECK(fd >= 3, "open file for read-only destination");
    CHECK(sys_fd_read(fd, (void *)(uintptr_t)0x402000u, 16u) == -1,
          "fs read rejects read-only destination");
    p = user_ptr(0x400000u);
    CHECK(p != NULL, "fs read valid retry pointer 2");
    CHECK(sys_fd_read(fd, (void *)(uintptr_t)0x400000u, 16u) == 16,
          "fs read after read-only destination");
    for (i = 0; i < 16u; i++)
        CHECK(p[i] == g_fs_read_data[i], "fs read ro rejection no advance");
    CHECK(sys_fd_close(fd) == 0, "close ro-read file");

    /* Запись файла из буфера, пересекающего границу страниц. */
    reset_user();
    CHECK(map_page(0x400000u, VM_PAGE_PRESENT | VM_PAGE_USER |
                               VM_PAGE_WRITABLE) != NULL, "map fs write page 0");
    CHECK(map_page(0x401000u, VM_PAGE_PRESENT | VM_PAGE_USER |
                               VM_PAGE_WRITABLE) != NULL, "map fs write page 1");
    p = user_ptr(0x400000u + UPAGE - 16u);
    CHECK(p != NULL, "fs write source pointer");
    for (i = 0; i < 64u; i++)
        p[i] = (uint8_t)(0x80u + i);
    fd = sys_fd_open("/OUT.TXT", SYS_O_WRONLY | SYS_O_CREAT | SYS_O_TRUNC);
    CHECK(fd >= 3, "open output file");
    CHECK(sys_fd_write(fd, (const void *)(uintptr_t)(0x400000u + UPAGE - 16u),
                       64u) == 64, "fs write across page boundary");
    CHECK(sys_fd_close(fd) == 0, "close output file");
    CHECK(g_fs_write_len == 64u, "fs close persisted full boundary write");
    for (i = 0; i < 64u; i++)
        CHECK(g_fs_write_data[i] == (uint8_t)(0x80u + i),
              "fs written boundary data");

    /* Некорректный unmapped источник записи отклоняется без сохранения. */
    reset_user();
    CHECK(map_page(0x400000u, VM_PAGE_PRESENT | VM_PAGE_USER |
                               VM_PAGE_WRITABLE) != NULL, "map bad-write page");
    fd = sys_fd_open("/OUT2.TXT", SYS_O_WRONLY | SYS_O_CREAT | SYS_O_TRUNC);
    CHECK(fd >= 3, "open second output file");
    {
        int calls = g_fs_write_calls;
        CHECK(sys_fd_write(fd, (const void *)(uintptr_t)(0x400000u + UPAGE - 8u),
                           32u) == -1, "fs write rejects unmapped middle page");
        CHECK(sys_fd_close(fd) == 0, "close rejected output file");
        CHECK(g_fs_write_calls == calls, "rejected write did not persist");
    }
    return 0;
}

/* TEST-004: файловые syscall копируют путь из user memory в kernel buffer
 * через copy_user_string() и передают в VFS уже kernel-owned строку. */
static int test_copy_user_string_file_path(void)
{
    char dst[16];
    char path[16];
    uint8_t *p;
    uint8_t *p1;

    /* Строка пересекает границу двух страниц: "ABCD\0" (2 байта в конце
     * первой страницы, остальное во второй). */
    reset_user();
    CHECK(map_page(0x400000u, VM_PAGE_PRESENT | VM_PAGE_USER |
                               VM_PAGE_WRITABLE) != NULL, "map path page 0");
    CHECK(map_page(0x401000u, VM_PAGE_PRESENT | VM_PAGE_USER |
                               VM_PAGE_WRITABLE) != NULL, "map path page 1");
    p = user_ptr(0x400000u + UPAGE - 2u);
    p1 = user_ptr(0x401000u);
    CHECK(p != NULL && p1 != NULL, "path boundary pointers");
    p[0] = 'A';
    p[1] = 'B';
    p1[0] = 'C';
    p1[1] = 'D';
    p1[2] = '\0';
    memset(dst, 0x5A, sizeof(dst));
    CHECK(copy_user_string(dst, sizeof(dst), 0x400000u + UPAGE - 2u) == 4,
          "copy_user_string across page boundary");
    CHECK(memcmp(dst, "ABCD", 5u) == 0, "copy_user_string boundary content");
    CHECK(dst[5] == 0x5A, "copy_user_string writes only through NUL");

    /* Копия независима от последующих изменений user memory (kernel buffer). */
    p = user_ptr(0x400000u);
    CHECK(p != NULL, "kernel copy source pointer");
    memcpy(p, "/README\0", 8u);
    CHECK(copy_user_string(path, sizeof(path), 0x400000u) == 7,
          "copy_user_string normal path");
    CHECK(strcmp(path, "/README") == 0, "copy_user_string normal content");
    memset(p, 'X', 8u);
    CHECK(strcmp(path, "/README") == 0,
          "kernel path copy independent of user view");

    /* Unmapped page в середине строки: контролируемая ошибка, без OOB. */
    reset_user();
    CHECK(map_page(0x400000u, VM_PAGE_PRESENT | VM_PAGE_USER |
                               VM_PAGE_WRITABLE) != NULL, "map unmapped string page");
    p = user_ptr(0x400000u + UPAGE - 3u);
    CHECK(p != NULL, "unmapped string pointer");
    p[0] = 'X';
    p[1] = 'Y';
    p[2] = 'Z';
    memset(dst, 0x33, sizeof(dst));
    CHECK(copy_user_string(dst, sizeof(dst), 0x400000u + UPAGE - 3u) == -1,
          "copy_user_string rejects unmapped continuation");
    CHECK(dst[0] == 'X' && dst[1] == 'Y' && dst[2] == 'Z' && dst[3] == 0x33,
          "copy_user_string failure keeps prefix in kernel dst");

    /* Слишком длинная строка без NUL в пределах cap. */
    reset_user();
    CHECK(map_page(0x400000u, VM_PAGE_PRESENT | VM_PAGE_USER |
                               VM_PAGE_WRITABLE) != NULL, "map long string page");
    p = user_ptr(0x400000u);
    memset(p, 'Q', 16u);
    memset(dst, 0x44, sizeof(dst));
    CHECK(copy_user_string(dst, 8u, 0x400000u) == -1,
          "copy_user_string rejects unterminated capped string");
    CHECK(dst[7] == '\0' && dst[0] == 'Q',
          "copy_user_string terminates dst[cap-1] on overflow");

    /* NULL/unmapped src и нулевые аргументы отклоняются. */
    reset_user();
    CHECK(copy_user_string(dst, sizeof(dst), 0u) == -1,
          "copy_user_string rejects NULL src");
    CHECK(copy_user_string(dst, sizeof(dst), 0x500000u) == -1,
          "copy_user_string rejects unmapped src");
    CHECK(copy_user_string(NULL, sizeof(dst), 0x400000u) == -1,
          "copy_user_string rejects NULL dst");
    CHECK(copy_user_string(dst, 0u, 0x400000u) == -1,
          "copy_user_string rejects zero capacity");
    return 0;
}

int main(void)
{
    int failed = 0;

    failed |= test_copy_boundary();
    failed |= test_unmapped_middle();
    failed |= test_readonly_and_cow();
    failed |= test_invalid_lengths();
    failed |= test_copy_limit_and_partial();
    failed |= test_pipe_boundary_and_chunks();
    failed |= test_fs_read_write_page_boundary();
    failed |= test_copy_user_string_file_path();

    if (failed) {
        fprintf(stderr, "SYS-001/SYS-004/test-003 safe copy tests: FAILED\n");
        return 1;
    }
    printf("SYS-001/SYS-004 + FS page-boundary tests: OK\n");
    return 0;
}
