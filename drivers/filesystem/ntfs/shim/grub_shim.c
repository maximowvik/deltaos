/* Runtime shim for GRUB's NTFS driver (ntfs.c + fshelp.c) in deltaos.
 *
 * Kernel build: grub_malloc/grub_free use a small K&R-style allocator over
 * a static pool (the kernel has no heap). Host tests (-DDELTA_NTFS_HOST)
 * map the same symbols onto libc so the driver can run against image files.
 * grub_disk_read translates GRUB's partition-relative sector numbers onto
 * deltaos block devices (drivers/filesystem/block.h). */
#ifdef DELTA_NTFS_HOST
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#endif
#include <grub/types.h>
#include <grub/err.h>
#include <grub/mm.h>
#include <grub/misc.h>
#include <grub/disk.h>
#include <grub/dl.h>
#include <grub/file.h>
#include <grub/charset.h>
#include <grub/lockdown.h>
#include <stdarg.h>
#include "drivers/filesystem/block.h"
#ifdef DELTA_NTFS_DRIVER
#include "libdelta.h"
#else
#ifndef DELTA_NTFS_HOST
#include "kernel/heap.h"
#endif
#endif

#ifdef DELTA_NTFS_KERNEL_DEBUG
#define grub_debug_print kernel_debug_print
#define grub_debug_uint kernel_debug_uint
#else
#define grub_debug_print(x) ((void)(x))
#define grub_debug_uint(x) ((void)(x))
#endif

grub_err_t grub_errno;
grub_disk_read_hook_t grub_file_progress_hook;

#ifdef DELTA_NTFS_KERNEL_DEBUG
static void kernel_debug_putc(char c)
{
    unsigned short port = 0x3F8;
    unsigned char status;
    do {
        __asm__ volatile("inb %1, %0" : "=a"(status) : "d"((unsigned short)(port + 5)));
    } while (!(status & 0x20));
    __asm__ volatile("outb %0, %1" : : "a"((unsigned char)c), "d"(port));
}
static void kernel_debug_print(const char *s)
{
    while (*s) kernel_debug_putc(*s++);
}
static void kernel_debug_uint(unsigned long long value)
{
    char tmp[24];
    unsigned n = 0;
    if (!value) tmp[n++] = '0';
    while (value) { tmp[n++] = (char)('0' + value % 10); value /= 10; }
    while (n) kernel_debug_putc(tmp[--n]);
}
#endif

grub_err_t grub_error(grub_err_t err, const char *fmt, ...)
{
#if defined(DELTA_NTFS_KERNEL_DEBUG) && !defined(DELTA_NTFS_HOST)
    (void)err;
    kernel_debug_print("\ngrub_error: ");
    kernel_debug_print(fmt ? fmt : "(null)");
    kernel_debug_print("\n");
    grub_errno = err;
    return err;
#elif defined(DELTA_NTFS_DEBUG_ERRORS)
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, "grub_error(%d): ", err);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
#else
    (void)fmt;
#endif
    grub_errno = err;
    return err;
}

int grub_is_lockdown(void)
{
    return 0;
}

void grub_dl_ref(grub_dl_t mod) { (void)mod; }
void grub_dl_unref(grub_dl_t mod) { (void)mod; }
void grub_fs_register(grub_fs_t fs) { (void)fs; }
void grub_fs_unregister(grub_fs_t fs) { (void)fs; }

/* ------------------------------------------------------------------ */
/* Memory                                                              */
/* ------------------------------------------------------------------ */
#ifdef DELTA_NTFS_DRIVER
void *grub_malloc(grub_size_t size) { return delta_alloc((unsigned)(size ? size : 1)); }
void *grub_zalloc(grub_size_t size) { void *p = grub_malloc(size); if (p) grub_memset(p, 0, size); return p; }
void *grub_calloc(grub_size_t count, grub_size_t size) { return grub_zalloc(count * size); }
void grub_free(void *ptr) { if (ptr) delta_free(ptr); }
char *grub_strdup(const char *s) { grub_size_t n = grub_strlen(s) + 1; char *p = grub_malloc(n); if (p) grub_memcpy(p, s, n); return p; }
#elif defined(DELTA_NTFS_HOST)
#include <stdlib.h>
#include <string.h>

void *grub_malloc(grub_size_t size) { return malloc(size ? size : 1); }
void *grub_zalloc(grub_size_t size) { return calloc(1, size ? size : 1); }
void *grub_calloc(grub_size_t count, grub_size_t size) { return calloc(count ? count : 1, size ? size : 1); }
void grub_free(void *ptr) { free(ptr); }
char *grub_strdup(const char *s) { return strdup(s); }

#else
/* Heap-backed pool allocator: keeps .bss small enough for the kernel
 * stack limit while preserving the GRUB driver's allocation contract. */
#define GRUB_POOL_BYTES (1024u * 1024u)
#define GRUB_POOL_ALIGN 16u

struct grub_block {
    size_t size;
    struct grub_block *next;
};
typedef struct grub_block grub_block_t;

static unsigned char *grub_pool_bytes;
static grub_block_t *grub_free_list;
static int grub_pool_failed;

static void grub_pool_init(void)
{
    if (grub_pool_bytes || grub_pool_failed)
        return;
    grub_pool_bytes = (unsigned char *)kmalloc(GRUB_POOL_BYTES);
    if (!grub_pool_bytes) {
        grub_pool_failed = 1;
        grub_free_list = NULL;
        return;
    }
    grub_free_list = (grub_block_t *)(void *)grub_pool_bytes;
    grub_free_list->size = GRUB_POOL_BYTES;
    grub_free_list->next = NULL;
}

static grub_size_t grub_round_up(grub_size_t n)
{
    return (n + sizeof(grub_block_t) + GRUB_POOL_ALIGN - 1) &
           ~(grub_size_t)(GRUB_POOL_ALIGN - 1) &
           ~(grub_size_t)(sizeof(grub_block_t) - 1);
}

void *grub_malloc(grub_size_t size)
{
    grub_block_t *block, *prev = NULL;
    grub_size_t need;
    if (!grub_free_list && !grub_pool_failed) grub_pool_init();
    if (!grub_free_list) return NULL;
    need = grub_round_up(size ? size : 1);
    for (block = grub_free_list; block; prev = block, block = block->next) {
        if (block->size >= need) {
            if (block->size >= need + sizeof(grub_block_t) + GRUB_POOL_ALIGN) {
                grub_block_t *rest = (grub_block_t *)(void *)((unsigned char *)block + need);
                rest->size = block->size - need;
                rest->next = block->next;
                block->size = need;
                if (prev) prev->next = rest;
                else grub_free_list = rest;
            } else {
                if (prev) prev->next = block->next;
                else grub_free_list = block->next;
            }
            return (void *)(block + 1);
        }
    }
#if defined(DELTA_NTFS_KERNEL_DEBUG) && !defined(DELTA_NTFS_HOST)
    kernel_debug_print("\ngrub_malloc fail need=");
    kernel_debug_uint(need);
    kernel_debug_print(" size=");
    kernel_debug_uint(size);
    kernel_debug_print("\n");
#endif
    return NULL;
}

void *grub_zalloc(grub_size_t size)
{
    void *p = grub_malloc(size);
    if (p) grub_memset(p, 0, size);
    return p;
}

void *grub_calloc(grub_size_t count, grub_size_t size)
{
    grub_size_t total = count * size;
    void *p = grub_malloc(total);
    if (p) grub_memset(p, 0, total);
    return p;
}

static void grub_insert_free(grub_block_t *block)
{
    grub_block_t *prev = NULL, *cur = grub_free_list;
    while (cur && cur < block) {
        prev = cur;
        cur = cur->next;
    }
    block->next = cur;
    if (prev) prev->next = block;
    else grub_free_list = block;
    /* Coalesce with the following block. */
    if (block->next && (unsigned char *)block + block->size == (unsigned char *)block->next) {
        block->size += block->next->size;
        block->next = block->next->next;
    }
    /* Coalesce with the preceding block. */
    if (prev && (unsigned char *)prev + prev->size == (unsigned char *)block) {
        prev->size += block->size;
        prev->next = block->next;
    }
}

void grub_free(void *ptr)
{
    grub_block_t *block;
    if (!ptr) return;
    block = (grub_block_t *)ptr - 1;
    /* Only pool memory may be returned to the pool. */
    if (!grub_pool_bytes ||
        (unsigned char *)block < grub_pool_bytes ||
        (unsigned char *)block >= grub_pool_bytes + GRUB_POOL_BYTES)
        return;
    grub_insert_free(block);
}

char *grub_strdup(const char *s)
{
    grub_size_t n = 0;
    char *copy;
    if (!s) return NULL;
    while (s[n]) ++n;
    copy = grub_malloc(n + 1);
    if (!copy) return NULL;
    grub_memcpy(copy, s, n + 1);
    return copy;
}
#endif

/* ------------------------------------------------------------------ */
/* String and memory helpers                                           */
/* ------------------------------------------------------------------ */
void *grub_memcpy(void *dst, const void *src, grub_size_t n)
{
    return __builtin_memcpy(dst, src, n);
}
void *grub_memmove(void *dst, const void *src, grub_size_t n)
{
    return __builtin_memmove(dst, src, n);
}
void *grub_memset(void *dst, int c, grub_size_t n)
{
    return __builtin_memset(dst, c, n);
}
int grub_memcmp(const void *a, const void *b, grub_size_t n)
{
    const unsigned char *x = a, *y = b;
    grub_size_t i;
    for (i = 0; i < n; ++i) {
        if (x[i] != y[i]) return (int)x[i] - (int)y[i];
    }
    return 0;
}
int grub_strcmp(const char *a, const char *b)
{
    while (*a && *a == *b) { ++a; ++b; }
    return (int)(unsigned char)*a - (int)(unsigned char)*b;
}
int grub_strcasecmp(const char *a, const char *b)
{
    for (;;) {
        int ca = grub_toupper((unsigned char)*a);
        int cb = grub_toupper((unsigned char)*b);
        if (ca != cb) return ca - cb;
        if (!*a) return 0;
        ++a; ++b;
    }
}
grub_size_t grub_strlen(const char *s)
{
    grub_size_t n = 0;
    while (s[n]) ++n;
    return n;
}
int grub_toupper(int c)
{
    return (c >= 'a' && c <= 'z') ? c - 'a' + 'A' : c;
}
int grub_isalpha(int c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}
grub_uint64_t grub_divmod64(grub_uint64_t n, grub_uint32_t d, grub_uint32_t *rem)
{
    if (rem) *rem = (grub_uint32_t)(n % d);
    return n / d;
}

/* Minimal formatter for the single GRUB caller (grub_xasprintf("%016llx")). */
char *grub_xasprintf(const char *fmt, ...)
{
    char stack_buf[128];
    unsigned out = 0;
    va_list ap;
    int overflow = 0;
    const char *p;

    va_start(ap, fmt);
    for (p = fmt; *p && !overflow; ++p) {
        char tmp[32];
        unsigned tlen = 0;
        unsigned width = 0;
        unsigned value_len;
        int is_ll = 0;
        char conv;
        unsigned long long value = 0;
        const char *str = NULL;

        if (*p != '%') {
            if (out + 1 < sizeof(stack_buf)) stack_buf[out++] = *p;
            else overflow = 1;
            continue;
        }
        ++p;
        if (*p == '%') {
            if (out + 1 < sizeof(stack_buf)) stack_buf[out++] = '%';
            continue;
        }
        if (*p == '0') { ++p; }
        while (*p >= '0' && *p <= '9') { width = width * 10 + (unsigned)(*p++ - '0'); }
        if (p[0] == 'l' && p[1] == 'l') { is_ll = 1; p += 2; }
        else if (*p == 'l') { ++p; is_ll = 1; }
        conv = *p;
        if (conv == 'x' || conv == 'u' || conv == 'd') {
            int neg = 0;
            unsigned base = (conv == 'x') ? 16u : 10u;
            if (conv == 'd') {
                long long sv = is_ll ? va_arg(ap, long long) : va_arg(ap, int);
                if (sv < 0) { neg = 1; value = (unsigned long long)(-sv); }
                else value = (unsigned long long)sv;
            } else {
                value = is_ll ? va_arg(ap, unsigned long long)
                              : va_arg(ap, unsigned int);
            }
            if (!value) tmp[tlen++] = '0';
            while (value) {
                unsigned digit = (unsigned)(value % base);
                tmp[tlen++] = (char)(digit < 10 ? '0' + digit : 'a' + digit - 10);
                value /= base;
            }
            value_len = tlen + (neg ? 1u : 0u);
            while (value_len < width && out + 1 < sizeof(stack_buf)) {
                stack_buf[out++] = '0';
                ++value_len;
            }
            if (neg && out + 1 < sizeof(stack_buf)) stack_buf[out++] = '-';
            while (tlen && out + 1 < sizeof(stack_buf))
                stack_buf[out++] = tmp[--tlen];
            if (tlen) overflow = 1;
        } else if (conv == 's') {
            str = va_arg(ap, const char *);
            if (!str) str = "(null)";
            while (*str && out + 1 < sizeof(stack_buf)) stack_buf[out++] = *str++;
            if (*str) overflow = 1;
            (void)width;
        } else {
            if (out + 1 < sizeof(stack_buf)) stack_buf[out++] = conv;
        }
    }
    va_end(ap);
    if (overflow) return NULL;
    stack_buf[out] = '\0';
    {
        char *copy = grub_malloc(out + 1);
        if (!copy) return NULL;
        grub_memcpy(copy, stack_buf, out + 1);
        return copy;
    }
}

grub_uint8_t *grub_utf16_to_utf8(grub_uint8_t *dest, const grub_uint16_t *src,
                                 grub_size_t size)
{
    grub_uint8_t *out = dest;
    grub_size_t i;
    for (i = 0; i < size; ++i) {
        grub_uint32_t cp = src[i];
        if (cp >= 0xd800 && cp < 0xdc00 && i + 1 < size &&
            src[i + 1] >= 0xdc00 && src[i + 1] < 0xe000) {
            cp = 0x10000 + ((cp - 0xd800) << 10) + (src[++i] - 0xdc00);
        }
        if (cp < 0x80) {
            *out++ = (grub_uint8_t)cp;
        } else if (cp < 0x800) {
            *out++ = (grub_uint8_t)(0xc0 | (cp >> 6));
            *out++ = (grub_uint8_t)(0x80 | (cp & 0x3f));
        } else if (cp < 0x10000) {
            *out++ = (grub_uint8_t)(0xe0 | (cp >> 12));
            *out++ = (grub_uint8_t)(0x80 | ((cp >> 6) & 0x3f));
            *out++ = (grub_uint8_t)(0x80 | (cp & 0x3f));
        } else {
            *out++ = (grub_uint8_t)(0xf0 | (cp >> 18));
            *out++ = (grub_uint8_t)(0x80 | ((cp >> 12) & 0x3f));
            *out++ = (grub_uint8_t)(0x80 | ((cp >> 6) & 0x3f));
            *out++ = (grub_uint8_t)(0x80 | (cp & 0x3f));
        }
    }
    return out;
}

/* ------------------------------------------------------------------ */
/* Disk access over deltaos block devices                              */
/* ------------------------------------------------------------------ */
grub_err_t grub_disk_read(grub_disk_t disk, grub_disk_addr_t sector,
                          grub_uint32_t offset, grub_uint32_t size, void *buf)
{
    static unsigned char sector_buf[BLOCK_SECTOR_SIZE];
    unsigned char *out = buf;
    grub_uint64_t absolute;
    grub_uint32_t remaining = size;
    grub_uint32_t pos = offset;

    if (!disk || (!buf && size)) {
        grub_errno = GRUB_ERR_DISK_ERROR;
        return grub_errno;
    }
    while (remaining) {
        grub_uint32_t in_sector = pos % BLOCK_SECTOR_SIZE;
        grub_uint32_t chunk = BLOCK_SECTOR_SIZE - in_sector;
        if (chunk > remaining) chunk = remaining;
        absolute = disk->partition_start + sector + pos / BLOCK_SECTOR_SIZE;
        if (absolute > 0xffffffffULL ||
#ifdef DELTA_NTFS_DRIVER
            !delta_drv_block_read(disk->drive, (uint32_t)absolute, sector_buf)) {
#else
            !block_read(disk->drive, (uint32_t)absolute, sector_buf)) {
#endif
#if defined(DELTA_NTFS_KERNEL_DEBUG) && !defined(DELTA_NTFS_HOST)
            kernel_debug_print("\ndisk_read fail drive=");
            kernel_debug_uint(disk ? disk->drive : 9999);
            kernel_debug_print(" abs=");
            kernel_debug_uint((unsigned long long)absolute);
            kernel_debug_print(" size=");
            kernel_debug_uint(size);
            kernel_debug_print("\n");
#endif
            grub_errno = GRUB_ERR_DISK_ERROR;
            return grub_errno;
        }
        grub_memcpy(out, sector_buf + in_sector, chunk);
        out += chunk;
        pos += chunk;
        remaining -= chunk;
    }
    return GRUB_ERR_NONE;
}
