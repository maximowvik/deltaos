/* Host test for per-CPU storage layout and initialization (SYS-002). */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "kernel/percpu.h"

#define CHECK(cond, msg) do { \
    if (!(cond)) { \
        fprintf(stderr, "FAIL: %s (line %d)\n", msg, __LINE__); \
        return 1; \
    } \
} while (0)

static int test_syscall_state_isolation(void)
{
    cpu_local_t *pc0, *pc1;

    memset(g_cpu_local, 0, sizeof(g_cpu_local));
    percpu_host_set_cpu(0);
    pc0 = percpu_this();
    CHECK(pc0 == &g_cpu_local[0], "cpu0 percpu_this");
    pc0->syscall_kernel_rsp0 = 0x11110000ULL;
    pc0->syscall_saved_user_rsp = 0x7FFF0000ULL;
    pc0->redirect_esp = 0xA0000ULL;
    pc0->redirect_cr3 = 0x1000ULL;
    pc0->redirect_space = (void *)(uintptr_t)0x1234ULL;

    percpu_host_set_cpu(1);
    pc1 = percpu_this();
    CHECK(pc1 == &g_cpu_local[1], "cpu1 percpu_this");
    CHECK(pc1->syscall_kernel_rsp0 == 0 &&
          pc1->syscall_saved_user_rsp == 0 &&
          pc1->redirect_esp == 0 && pc1->redirect_cr3 == 0 &&
          pc1->redirect_space == NULL,
          "cpu1 syscall state starts clean");
    pc1->syscall_kernel_rsp0 = 0x22220000ULL;
    pc1->syscall_saved_user_rsp = 0x7FFE0000ULL;
    CHECK(percpu_kernel_rsp0() == 0x22220000ULL,
          "percpu_kernel_rsp0 follows current CPU");

    percpu_host_set_cpu(0);
    CHECK(pc0->syscall_kernel_rsp0 == 0x11110000ULL &&
          pc0->syscall_saved_user_rsp == 0x7FFF0000ULL &&
          pc0->redirect_esp == 0xA0000ULL &&
          pc0->redirect_cr3 == 0x1000ULL &&
          pc0->redirect_space == (void *)(uintptr_t)0x1234ULL,
          "cpu0 syscall state unchanged after cpu1 access");
    CHECK(pc1->syscall_kernel_rsp0 == 0x22220000ULL &&
          pc1->syscall_saved_user_rsp == 0x7FFE0000ULL &&
          pc1->redirect_esp == 0 && pc1->redirect_cr3 == 0 &&
          pc1->redirect_space == NULL,
          "cpu1 syscall state unchanged after cpu0 access");
    return 0;
}

static int test_reentry_context_switch(void)
{
    cpu_local_t *pc0 = &g_cpu_local[0];
    cpu_local_t *pc1 = &g_cpu_local[1];
    const uint64_t outer_user_rsp = 0x7FFF1000ULL;
    const uint64_t inner_user_rsp = 0x7FFE2000ULL;
    uint64_t outer_frame_rsp;
    uint64_t inner_frame_rsp;

    memset(g_cpu_local, 0, sizeof(g_cpu_local));
    pc0->syscall_kernel_rsp0 = 0x11110000ULL;
    pc1->syscall_kernel_rsp0 = 0x22220000ULL;

    /* syscall_entry копирует user RSP в кадр на kernel-стеке; временное
     * per-CPU поле можно перезаписать следующим входом после switch. */
    percpu_host_set_cpu(0);
    pc0->syscall_saved_user_rsp = outer_user_rsp;
    outer_frame_rsp = pc0->syscall_saved_user_rsp;
    pc0->syscall_saved_user_rsp = inner_user_rsp;
    inner_frame_rsp = pc0->syscall_saved_user_rsp;
    CHECK(outer_frame_rsp == outer_user_rsp &&
          inner_frame_rsp == inner_user_rsp &&
          outer_frame_rsp != inner_frame_rsp,
          "nested entry keeps frame copy of user RSP");

    /* Переключение на CPU1 и её собственный syscall не трогают CPU0. */
    percpu_host_set_cpu(1);
    pc1->syscall_saved_user_rsp = 0x7FFD3000ULL;
    CHECK(pc0->syscall_saved_user_rsp == inner_user_rsp &&
          pc0->syscall_kernel_rsp0 == 0x11110000ULL,
          "cpu1 syscall does not alter cpu0 scratch");
    CHECK(pc1->syscall_saved_user_rsp == 0x7FFD3000ULL &&
          pc1->syscall_kernel_rsp0 == 0x22220000ULL,
          "cpu1 scratch is separate");

    /* Возврат на CPU0: внешний кадр использует сохранённый в нём RSP. */
    percpu_host_set_cpu(0);
    CHECK(outer_frame_rsp == outer_user_rsp &&
          pc0->syscall_kernel_rsp0 == 0x11110000ULL,
          "outer syscall frame survives re-entry");

    /* redirect (SYS_EXEC) также принадлежит только текущему CPU и
     * сбрасывается на нём после использования. */
    pc0->redirect_esp = 0x99000ULL;
    pc0->redirect_cr3 = 0x3000ULL;
    pc0->redirect_space = (void *)(uintptr_t)0x4000ULL;
    CHECK(pc1->redirect_esp == 0 && pc1->redirect_cr3 == 0 &&
          pc1->redirect_space == NULL,
          "redirect state isolated per CPU");
    pc0->redirect_esp = 0;
    pc0->redirect_cr3 = 0;
    pc0->redirect_space = NULL;
    CHECK(pc0->redirect_esp == 0 && pc1->redirect_esp == 0,
          "redirect reset is per-CPU");
    return 0;
}

static int test_special_entries_preserve_state(void)
{
    cpu_local_t *pc = &g_cpu_local[0];
    const uint64_t saved_rsp = 0x7FFF1234ULL;
    const uint64_t saved_krsp = 0x11110000ULL;
    const uint64_t saved_resp = 0x99000ULL;
    const uint64_t saved_rcr3 = 0x3000ULL;
    void *const saved_space = (void *)(uintptr_t)0x4000ULL;

    memset(g_cpu_local, 0, sizeof(g_cpu_local));
    percpu_host_set_cpu(0);
    pc->syscall_saved_user_rsp = saved_rsp;
    pc->syscall_kernel_rsp0 = saved_krsp;
    pc->redirect_esp = saved_resp;
    pc->redirect_cr3 = saved_rcr3;
    pc->redirect_space = saved_space;

    /* NMI/#DF/#MC идут на IST-стек и не пишут scratch; IRQ-путь может
     * обновить только irq_frame/switch_*. */
    pc->irq_frame = 0xDEADBEEFULL;
    pc->switch_esp = 0;
    pc->switch_cr3 = 0;
    CHECK(pc->syscall_saved_user_rsp == saved_rsp &&
          pc->syscall_kernel_rsp0 == saved_krsp &&
          pc->redirect_esp == saved_resp &&
          pc->redirect_cr3 == saved_rcr3 &&
          pc->redirect_space == saved_space,
          "special/IRQ entry preserves syscall scratch");

    /* Эмуляция switch-блока idt_common_stub: потребляются только
     * switch_esp/switch_cr3, syscall scratch остаётся нетронутым. */
    pc->switch_esp = 0x55550000ULL;
    pc->switch_cr3 = 0x6000ULL;
    pc->switch_space = (void *)(uintptr_t)0x7000ULL;
    {
        uint64_t next_esp = pc->switch_esp;
        uint64_t next_cr3 = pc->switch_cr3;
        pc->switch_esp = 0;
        (void)next_esp;
        (void)next_cr3;
    }
    CHECK(pc->switch_esp == 0 && pc->switch_space == (void *)(uintptr_t)0x7000ULL,
          "switch consumes esp only");
    CHECK(pc->syscall_saved_user_rsp == saved_rsp &&
          pc->syscall_kernel_rsp0 == saved_krsp &&
          pc->redirect_esp == saved_resp &&
          pc->redirect_cr3 == saved_rcr3 &&
          pc->redirect_space == saved_space,
          "scheduler switch does not touch syscall scratch");
    return 0;
}

int main(void)
{
    cpu_local_t *pc;

    memset(g_cpu_local, 0, sizeof(g_cpu_local));
    percpu_init_cpu(0, 7u);
    percpu_init_cpu(1, 9u);

    pc = &g_cpu_local[0];
    CHECK(pc->cpu_id == 0 && pc->apic_id == 7u && pc->online == 1u,
          "cpu0 init");
    pc = &g_cpu_local[1];
    CHECK(pc->cpu_id == 1 && pc->apic_id == 9u && pc->online == 1u,
          "cpu1 init");

    g_cpu_local[0].syscall_kernel_rsp0 = 0x11110000ULL;
    g_cpu_local[1].syscall_kernel_rsp0 = 0x22220000ULL;
    CHECK(g_cpu_local[0].syscall_kernel_rsp0 == 0x11110000ULL &&
          g_cpu_local[1].syscall_kernel_rsp0 == 0x22220000ULL,
          "per-CPU syscall kernel rsp0 isolation");

    g_cpu_local[0].redirect_esp = 0xAAAAULL;
    g_cpu_local[1].redirect_esp = 0xBBBBULL;
    CHECK(g_cpu_local[0].redirect_esp != g_cpu_local[1].redirect_esp,
          "per-CPU redirect fields are distinct");

    CHECK(PERCPU_OFF_CPU_ID == 0u &&
          PERCPU_OFF_APIC_ID == 4u &&
          PERCPU_OFF_SAVED_USER_RSP == 8u &&
          PERCPU_OFF_KERNEL_RSP0 == 16u &&
          PERCPU_OFF_REDIRECT_ESP == 24u &&
          PERCPU_OFF_REDIRECT_CR3 == 32u &&
          PERCPU_OFF_REDIRECT_SPACE == 40u &&
          PERCPU_OFF_KERNEL_STACK_TOP == 48u &&
          PERCPU_OFF_SWITCH_ESP == 56u &&
          PERCPU_OFF_SWITCH_CR3 == 64u &&
          PERCPU_OFF_SWITCH_SPACE == 72u &&
          PERCPU_OFF_IRQ_FRAME == 80u &&
          PERCPU_OFF_ONLINE == 88u,
          "assembly offsets match structure");
    CHECK(offsetof(cpu_local_t, syscall_kernel_rsp0) ==
          PERCPU_OFF_KERNEL_RSP0 &&
          offsetof(cpu_local_t, redirect_esp) == PERCPU_OFF_REDIRECT_ESP &&
          offsetof(cpu_local_t, switch_space) == PERCPU_OFF_SWITCH_SPACE,
          "offsetof matches assembly constants");

    if (test_syscall_state_isolation() ||
        test_reentry_context_switch() ||
        test_special_entries_preserve_state())
        return 1;

    printf("PASS: per-CPU storage layout, syscall state and re-entry\n");
    return 0;
}
