/* kernel/syscall.c — диспетчер системных вызовов int 0x80.
 *
 * Здесь остаются только sandbox/ringpolicy-проверки, вызов модульных
 * диспетчеров (syscall_fs/proc/thread/ipc/mem/drv/drm.c) и постобработка
 * (доставка сигналов). Общие helper-функции и per-process fd-таблица
 * вынесены в syscall_common.c, общие объявления — в syscall_internal.h. */
#include "syscall_internal.h"

extern void syscall_entry(void);

/* Set by the SYS_EXIT case; consumed by the asm stub after popal. */
volatile int syscall_exit_requested;
/* SYS_EXEC redirect: consumed by syscall_entry before it touches the old
 * user stack again. esp points at a 13-dword scheduler frame in the new
 * address space, cr3 is its page directory and space is its vm_space_t. */
volatile uint64_t syscall_redirect_esp;
volatile uint64_t syscall_redirect_cr3;
volatile void *syscall_redirect_space;

/* Таблица IDT живёт в kernel/idt.c: idt_init() ставит все векторы,
 * включая 0x80 -> syscall_entry. Здесь приватной таблицы больше нет,
 * чтобы два lidt не перезаписывали друг друга. */

void syscall_dispatch(struct syscall_regs *regs)
{
    uint64_t a1 = regs->ebx, a2 = regs->ecx, a3 = regs->edx;
    uint64_t a4 = regs->esi, a5 = regs->edi;
    uint64_t ret = (uint64_t)-1; /* -ENOSYS for unknown numbers */
    int cur_pid = proc_current_pid();
    int drv_id;

    /* usrdrv_poll()/lcompat_poll() обслуживает фоновая задача drvwatch;
     * в горячем пути syscall их больше нет. */
    drv_id = proc_driver_id(cur_pid);
    {
        const uint64_t *raw = (const uint64_t *)(const void *)regs;
        int cpl = regs ? (int)(raw[17] & 3u) : 0;
        int caller_ring = cpl == 0
            ? RING_CLASS_KERNEL
            : (proc_current_is_user() ? proc_ring(cur_pid) : RING_CLASS_USER);
        int denied = 0;

        if (drv_id > 0 && !usrdrv_syscall_allowed((int)regs->eax)) {
            usrdrv_sandbox_deny(drv_id);
            denied = 1;
        } else if (!ringpolicy_allows_syscall(caller_ring, drv_id,
                                              (uint32_t)regs->eax)) {
            denied = 1;
        }
        if (denied) {
            if (!syscall_redirect_esp) {
                regs->eax = (uint64_t)-1;
                ipc_signal_deliver(cur_pid);
            }
            return;
        }
    }

    ret = (uint64_t)-1;
    {
        int handled = 0;
        if (!handled)
            handled = syscall_fs_dispatch((uint32_t)regs->eax, a1, a2, a3, a4, a5, cur_pid, drv_id, regs, &ret);
        if (!handled)
            handled = syscall_proc_dispatch((uint32_t)regs->eax, a1, a2, a3, a4, a5, cur_pid, drv_id, regs, &ret);
        if (!handled)
            handled = syscall_thread_dispatch((uint32_t)regs->eax, a1, a2, a3, a4, a5, cur_pid, drv_id, regs, &ret);
        if (!handled)
            handled = syscall_ipc_dispatch((uint32_t)regs->eax, a1, a2, a3, a4, a5, cur_pid, drv_id, regs, &ret);
        if (!handled)
            handled = syscall_mem_dispatch((uint32_t)regs->eax, a1, a2, a3, a4, a5, cur_pid, drv_id, regs, &ret);
        if (!handled)
            handled = syscall_drv_dispatch((uint32_t)regs->eax, a1, a2, a3, a4, a5, cur_pid, drv_id, regs, &ret);
        if (!handled)
            handled = syscall_drm_dispatch((uint32_t)regs->eax, a1, a2, a3, a4, a5, cur_pid, drv_id, regs, &ret);
        if (!handled)
            handled = syscall_dmem_dispatch((uint32_t)regs->eax, a1, a2, a3, a4, a5, cur_pid, drv_id, regs, &ret);
        (void)handled;
    }
    if (!syscall_redirect_esp) {
        regs->eax = ret;
        ipc_signal_deliver(proc_current_pid());
    }
}
