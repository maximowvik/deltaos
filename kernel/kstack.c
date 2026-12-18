/* kernel/kstack.c — пул фиксированных kernel-стеков с guard-страницами. */

#include "kstack.h"

#include <stddef.h>

#include "physmem.h"
#include "printk.h"
#include "vmem.h"

static unsigned g_kstack_slots;
static int g_kstack_ready;
static unsigned g_ist_stacks;
static int g_ist_ready;

static void kstack_zero(void *ptr, uint32_t size)
{
    uint8_t *p = (uint8_t *)ptr;
    uint32_t i;

    for (i = 0; i < size; i++)
        p[i] = 0;
}

int kstack_init(void)
{
    vm_space_t *ks;
    unsigned slot;
    unsigned idx;

    g_kstack_slots = 0;
    g_kstack_ready = 0;
    g_ist_stacks = 0;
    g_ist_ready = 0;
    if (!vmem_paging_enabled() || !vmem_kernel_space())
        return -1;
    ks = vmem_kernel_space();

    for (slot = 0; slot < KSTACK_MAX_SLOTS; slot++) {
        uint64_t phys = alloc_pages(KSTACK_STACK_PAGES);
        uintptr_t base;
        unsigned i;

        if (phys == 0)
            break;
        base = (uintptr_t)(KSTACK_VA_BASE + slot * KSTACK_SLOT_SIZE +
                           KSTACK_GUARD_PAGES * 4096u);
        for (i = 0; i < KSTACK_STACK_PAGES; i++) {
            if (map_memory(ks, base + (uintptr_t)i * 4096u,
                           phys + (uint64_t)i * 4096u,
                           VM_PAGE_WRITABLE | VM_PAGE_NO_REF) != VM_OK)
                break;
        }
        if (i != KSTACK_STACK_PAGES) {
            unsigned j;
            for (j = 0; j < i; j++)
                (void)unmap_memory(ks, base + (uintptr_t)j * 4096u);
            free_pages(phys, KSTACK_STACK_PAGES);
            break;
        }
        kstack_zero((void *)base, KSTACK_STACK_SIZE);
        g_kstack_slots++;
    }
    g_kstack_ready = g_kstack_slots > 0 ? 1 : 0;

    for (idx = 0; idx < KSTACK_IST_COUNT; idx++) {
        uint64_t phys = alloc_pages(KSTACK_IST_STACK_PAGES);
        uintptr_t base;
        unsigned i;

        if (phys == 0)
            break;
        base = (uintptr_t)(KSTACK_IST_BASE + idx * KSTACK_IST_SLOT_SIZE +
                           KSTACK_IST_GUARD_PAGES * 4096u);
        for (i = 0; i < KSTACK_IST_STACK_PAGES; i++) {
            if (map_memory(ks, base + (uintptr_t)i * 4096u,
                           phys + (uint64_t)i * 4096u,
                           VM_PAGE_WRITABLE | VM_PAGE_NO_REF) != VM_OK)
                break;
        }
        if (i != KSTACK_IST_STACK_PAGES) {
            unsigned j;
            for (j = 0; j < i; j++)
                (void)unmap_memory(ks, base + (uintptr_t)j * 4096u);
            free_pages(phys, KSTACK_IST_STACK_PAGES);
            break;
        }
        kstack_zero((void *)base, KSTACK_IST_STACK_SIZE);
        g_ist_stacks++;
    }
    g_ist_ready = g_ist_stacks == KSTACK_IST_COUNT ? 1 : 0;

    if (g_kstack_ready) {
        klog_print(KLOG_INFO,
                   "[kstack] %u slots x %u KiB, guard pages unmapped "
                   "at 0x%llx..0x%llx\n",
                   g_kstack_slots, KSTACK_STACK_SIZE >> 10,
                   (unsigned long long)KSTACK_VA_BASE,
                   (unsigned long long)(KSTACK_VA_BASE +
                                        g_kstack_slots * KSTACK_SLOT_SIZE));
    } else {
        klog_print(KLOG_WARNING,
                   "[kstack] no fixed kernel stacks allocated (paging=%d)\n",
                   vmem_paging_enabled() ? 1 : 0);
    }
    if (g_ist_ready) {
        klog_print(KLOG_INFO,
                   "[kstack] IST stacks: %u x %u KiB at 0x%llx (guard pages "
                   "unmapped)\n",
                   g_ist_stacks, KSTACK_IST_STACK_SIZE >> 10,
                   (unsigned long long)KSTACK_IST_BASE);
    } else {
        klog_print(KLOG_WARNING,
                   "[kstack] IST stacks unavailable (%u/%u)\n",
                   g_ist_stacks, KSTACK_IST_COUNT);
    }
    return g_kstack_ready ? 0 : -1;
}

int kstack_ist_ready(void)
{
    return g_ist_ready;
}

uint64_t kstack_ist_top(unsigned idx)
{
    if (idx >= g_ist_stacks)
        return 0;
    return KSTACK_IST_BASE + (uint64_t)(idx + 1u) * KSTACK_IST_SLOT_SIZE;
}

int kstack_ready(void)
{
    return g_kstack_ready;
}

unsigned kstack_slot_count(void)
{
    return g_kstack_slots;
}

void *kstack_stack_base(unsigned slot)
{
    if (slot >= g_kstack_slots)
        return 0;
    return (void *)(uintptr_t)(KSTACK_VA_BASE + slot * KSTACK_SLOT_SIZE +
                               KSTACK_GUARD_PAGES * 4096u);
}

uint32_t kstack_stack_size(void)
{
    return KSTACK_STACK_SIZE;
}

uint64_t kstack_slot_guard(unsigned slot)
{
    if (slot >= g_kstack_slots)
        return 0;
    return KSTACK_VA_BASE + (uint64_t)slot * KSTACK_SLOT_SIZE;
}

uint64_t kstack_slot_top(unsigned slot)
{
    if (slot >= g_kstack_slots)
        return 0;
    return KSTACK_VA_BASE + (uint64_t)(slot + 1u) * KSTACK_SLOT_SIZE;
}
