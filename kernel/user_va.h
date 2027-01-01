#ifndef KERNEL_USER_VA_H
#define KERNEL_USER_VA_H

/* kernel/user_va.h — SYS-005: единственное описание user VA layout и
 * валидаторов диапазонов. ELF_* в kernel/elf.h — совместимые алиасы. */
#include <stdint.h>

#include "vmem.h"

#define USER_VA_PAGE_SIZE       VM_PAGE_SIZE
#define USER_VA_PROG_BASE       0x400000u
#define USER_VA_LOAD_LIMIT      0x1F00000u
#define USER_VA_STACK_TOP       USER_VA_LOAD_LIMIT
#define USER_VA_STACK_PAGES     32u
#define USER_VA_STACK_GUARD     ((uint64_t)USER_VA_STACK_TOP - \
                                 (uint64_t)USER_VA_STACK_PAGES * \
                                 (uint64_t)USER_VA_PAGE_SIZE)
#define USER_VA_CTX_PAGE        0x1F10000u
/* Окно user-указателей для syscall (regular-область + context page):
 * MMIO/VRAM-отображения [USER_VA_MMIO_BASE, USER_VA_MMIO_LIMIT) в него не
 * входят, туда можно обращаться только прямой памятью процесса. */
#define USER_VA_SYSCALL_END     ((uint64_t)USER_VA_CTX_PAGE + \
                                 (uint64_t)USER_VA_PAGE_SIZE)
#define USER_VA_SCRATCH_BASE    0x1000000u
#define USER_VA_SCRATCH_SIZE    0x200000u
#define USER_VA_MMIO_BASE       0x2000000u
#define USER_VA_MMIO_LIMIT      0x4000000u
#define USER_VA_END             0x4000000u
#define USER_VA_MMIO_MAP_MAX    0x2000000u

/* Compile-time инварианты layout. */
typedef char user_va_layout_order_check[
    (USER_VA_PROG_BASE < USER_VA_LOAD_LIMIT &&
     USER_VA_LOAD_LIMIT <= USER_VA_CTX_PAGE &&
     USER_VA_SYSCALL_END <= USER_VA_MMIO_BASE &&
     USER_VA_MMIO_BASE < USER_VA_MMIO_LIMIT &&
     USER_VA_MMIO_LIMIT == USER_VA_END &&
     USER_VA_SCRATCH_BASE >= USER_VA_PROG_BASE &&
     USER_VA_SCRATCH_BASE + USER_VA_SCRATCH_SIZE <= USER_VA_LOAD_LIMIT &&
     USER_VA_STACK_GUARD >= USER_VA_PROG_BASE &&
     USER_VA_STACK_GUARD < USER_VA_STACK_TOP) ? 1 : -1];
typedef char user_va_page_size_check[
    (USER_VA_PAGE_SIZE == VM_PAGE_SIZE) ? 1 : -1];

/* Проверка [addr, addr+size) в полуинтервале [lo, hi) без переполнения.
 * size == 0 валиден для addr внутри интервала. */
static inline int user_va_range_valid(uintptr_t addr, uint64_t size,
                                      uint64_t lo, uint64_t hi)
{
    uint64_t a = (uint64_t)addr;

    if (a < lo || a >= hi)
        return 0;
    return size <= hi - a;
}

static inline int user_va_syscall_range_valid(uintptr_t addr, uint64_t size)
{
    return user_va_range_valid(addr, size, USER_VA_PROG_BASE,
                               USER_VA_SYSCALL_END);
}

static inline int user_va_regular_range_valid(uintptr_t addr, uint64_t size)
{
    return user_va_range_valid(addr, size, USER_VA_PROG_BASE,
                               USER_VA_LOAD_LIMIT);
}

static inline int user_va_regular_size_valid(uint64_t size)
{
    return user_va_range_valid((uintptr_t)USER_VA_PROG_BASE, size,
                               USER_VA_PROG_BASE, USER_VA_LOAD_LIMIT);
}

static inline int user_va_mmio_range_valid(uintptr_t addr, uint64_t size)
{
    return user_va_range_valid(addr, size, USER_VA_MMIO_BASE,
                               USER_VA_MMIO_LIMIT);
}

static inline int user_va_mmio_size_valid(uint64_t size)
{
    return user_va_range_valid((uintptr_t)USER_VA_MMIO_BASE, size,
                               USER_VA_MMIO_BASE, USER_VA_MMIO_LIMIT);
}

static inline int user_va_full_range_valid(uintptr_t addr, uint64_t size)
{
    return user_va_range_valid(addr, size, USER_VA_PROG_BASE, USER_VA_END);
}

static inline int user_va_in_syscall_window(uintptr_t addr)
{
    return user_va_syscall_range_valid(addr, 0u);
}

static inline int user_va_in_full_window(uintptr_t addr)
{
    return user_va_full_range_valid(addr, 0u);
}

#endif /* KERNEL_USER_VA_H */
