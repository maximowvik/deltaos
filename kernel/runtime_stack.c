/* kernel/runtime_stack.c — аллокация runtime-стека boot/idle-нити.
 *
 * Аллокация аналогична kstack.c: alloc_pages() для физических страниц и
 * map_memory() для их маппинга в отдельное VA-окно в верхней половине
 * адресного пространства. Guard-страница ниже стека остаётся unmapped.
 * Когда всё готово, main() переключает ESP на этот стек через asm-trampoline
 * (mov rsp, top; jmp run_main) и продолжает загрузку на нём. */

#include "runtime_stack.h"
#include "physmem.h"
#include "vmem.h"
#include "printk.h"

#include <stddef.h>

static uint64_t g_rt_top;
static uint64_t g_rt_size;
static int g_rt_ready;

static void rt_stack_zero(void *ptr, uint32_t size)
{
    uint8_t *p = (uint8_t *)ptr;
    uint32_t i;

    for (i = 0; i < size; i++)
        p[i] = 0;
}

int rt_stack_init(void)
{
    uint64_t phys;
    uintptr_t base;
    unsigned i;
    vm_space_t *ks;

    if (g_rt_ready)
        return 0;

    if (!vmem_paging_enabled() || !vmem_kernel_space())
        return -1;
    ks = vmem_kernel_space();

    phys = alloc_pages(RT_STACK_PAGES);
    if (!phys)
        return -1;

    /* guard-страница ниже стека: окно VA остаётся unmapped на нижней
     * странице, стек маппится с RT_STACK_VA_BASE + GUARD * 4096. */
    base = (uintptr_t)(RT_STACK_VA_BASE +
                       (uintptr_t)RT_STACK_GUARD_PAGES * 4096u);
    for (i = 0; i < RT_STACK_PAGES; i++) {
        if (map_memory(ks, base + (uintptr_t)i * 4096u,
                       phys + (uint64_t)i * 4096u,
                       VM_PAGE_WRITABLE | VM_PAGE_NO_REF) != VM_OK)
            break;
    }
    if (i != RT_STACK_PAGES) {
        unsigned j;

        for (j = 0; j < i; j++)
            (void)unmap_memory(ks, base + (uintptr_t)j * 4096u);
        free_pages(phys, RT_STACK_PAGES);
        return -1;
    }

    rt_stack_zero((void *)base, RT_STACK_SIZE);

    g_rt_top = (uint64_t)base + (uintptr_t)RT_STACK_SIZE;
    g_rt_size = RT_STACK_SIZE;
    g_rt_ready = 1;

    klog_print(KLOG_INFO,
               "[runtime] mapped stack: %u KiB at 0x%llx (phys 0x%llx)\n",
               (unsigned int)(RT_STACK_SIZE >> 10),
               (unsigned long long)base,
               (unsigned long long)phys);
    return 0;
}

bool rt_stack_ready(void)
{
    return g_rt_ready != 0;
}

uint64_t rt_stack_top(void)
{
    return g_rt_top;
}

uint64_t rt_stack_size(void)
{
    return g_rt_size;
}
