#include "syscall_internal.h"

/* L0.6: pid композитора, который ждёт ввода через SYS_DELTA_IPC_WAIT. */
static int g_input_watch_pid;

int syscall_ipc_dispatch(uint32_t nr, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, int cur_pid, int drv_id, struct syscall_regs *regs, uint64_t *ret_io)
{
    uint64_t ret = *ret_io;
    (void)a1; (void)a2; (void)a3; (void)a4; (void)a5;
    (void)cur_pid; (void)drv_id; (void)regs;
    switch (nr) {
    case SYS_PIPE: {
        int fds[2];
        if (!a1 ||
            !is_user_ptr_writable((void *)(uintptr_t)a1, sizeof(fds))) {
            ret = (uint32_t)-1;
            break;
        }
        if (sys_pipe_create_fds(fds) != 0) {
            ret = (uint32_t)-1;
        } else if (copy_to_user((uintptr_t)a1, fds, sizeof(fds)) != 0) {
            ret = (uint32_t)-1;
        } else {
            ret = 0;
        }
        break;
    }
    case SYS_SIGNAL:
        ret = ipc_signal_set(proc_current_pid(), (int)a1, a2) == 0
                  ? 0u : (uint32_t)-1;
        break;
    case SYS_KILL: {
        int target = a1 ? (int)a1 : proc_current_pid();
        int sig = (int)a2;
        const process_t *tp = proc_find(target);
        if (!tp)
            ret = (uint32_t)-1;
        else if (target != proc_current_pid() && proc_is_protected(target)) {
            /* Системные процессы (init, сервисы из /system, драйверы,
             * композитор/WM) убивать нельзя: их гибель ломает систему. */
            ret = (uint32_t)-1;
        } else {
            uint32_t handler = IPC_SIG_DFL;
            ret = ipc_signal_send(target, sig) == 0 ? 0u : (uint32_t)-1;
            if (ret == 0u && target != proc_current_pid() &&
                (sig == IPC_SIGTERM || sig == 9) &&
                ipc_signal_get_handler(target, sig, &handler) == 0 &&
                handler == IPC_SIG_DFL) {
                int task_id = proc_task_id(target);
                if (task_id > 0)
                    (void)sched_terminate_task(task_id);
                (void)proc_exit(target, 128 + sig);
            }
        }
        break;
    }
    case SYS_SHM_CREATE: {
        int sid = ipc_shm_create(a1, a2);
        if (sid > 0)
            (void)ipc_shm_set_owner(sid, proc_current_pid());
        ret = (uint32_t)sid;
        break;
    }
    case SYS_SHM_ATTACH: {
        int id = (int)a1;
        int pid = proc_current_pid();
        uint32_t size = 0, pages = 0, virt = 0;
        uint64_t *phys = 0;
        if (ipc_shm_get_info(id, &size, &pages, 0) != 0 ||
            pages == 0 || pages > IPC_SHM_MAX_PAGES) {
            ret = (uint32_t)-1;
            break;
        }
        phys = (uint64_t *)kmalloc(pages * (uint32_t)sizeof(uint64_t));
        if (!phys ||
            ipc_shm_get_info(id, &size, &pages, phys) != 0 ||
            pages == 0 || pages > IPC_SHM_MAX_PAGES ||
            proc_user_map_shared(pid, phys, pages, &virt) != 0) {
            if (phys)
                kfree(phys);
            ret = (uint32_t)-1;
            break;
        }
        kfree(phys);
        if (ipc_shm_add_attach(id, pid, virt) != 0) {
            (void)proc_user_unmap_shared(pid, virt, pages);
            ret = (uint32_t)-1;
        } else {
            ret = virt;
        }
        break;
    }
    case SYS_SHM_DETACH: {
        int pid = proc_current_pid();
        int id = 0;
        uint32_t pages = 0;
        if (ipc_shm_find_attach(pid, a1, &id, &pages) != 0 ||
            proc_user_unmap_shared(pid, a1, pages) != 0) {
            ret = (uint32_t)-1;
        } else {
            (void)ipc_shm_remove_attach(pid, a1, 0, 0);
            ret = 0;
        }
        break;
    }
    case SYS_SHM_DESTROY:
        ret = ipc_shm_destroy((int)a1) == 0 ? 0u : (uint32_t)-1;
        break;
    case SYS_MQ_CREATE:
        ret = (uint32_t)ipc_mq_create(a1, proc_current_pid());
        break;
    case SYS_MQ_SEND: {
        uint32_t len = (uint32_t)a4;
        if (a4 > 0xFFFFFFFFu ||
            (len && !is_user_ptr_valid((const void *)(uintptr_t)a3, len))) {
            ret = (uint32_t)-1;
            break;
        }
        ret = ipc_mq_send((int)a1, a2, (const void *)(uintptr_t)a3, len) == 0
                  ? 0u : (uint32_t)-1;
        break;
    }
    case SYS_MQ_RECV: {
        ipc_msg_t msg;
        uint32_t cap = (uint32_t)a4;
        if (a4 > 0xFFFFFFFFu) {
            ret = (uint32_t)-1;
            break;
        }
        if (ipc_mq_recv((int)a1, a2, &msg) != 1) {
            ret = (uint32_t)-1;
        } else {
            if (a3 && msg.len) {
                uint32_t n = msg.len < cap ? msg.len : cap;
                if (n && (!is_user_ptr_writable((void *)(uintptr_t)a3, n) ||
                          copy_to_user((uintptr_t)a3, msg.data, n) != 0)) {
                    ret = (uint32_t)-1;
                    break;
                }
            }
            ret = msg.len;
        }
        break;
    }
    case SYS_MQ_DESTROY:
        ret = ipc_mq_destroy((int)a1) == 0 ? 0u : (uint32_t)-1;
        break;
    case SYS_DELTA_IPC_SEND: {
        int dst = (int)a1;
        uint32_t len = (uint32_t)a4;
        if (!proc_find(dst)) {
            ret = (uint32_t)-1;
            break;
        }
        if (a4 > 0xFFFFFFFFu ||
            (len && !is_user_ptr_valid((const void *)(uintptr_t)a3, len))) {
            ret = (uint32_t)-1;
            break;
        }
        ret = ipc_mail_send(dst, a2, (const void *)(uintptr_t)a3, len) == 0
                  ? 0u : (uint32_t)-1;
        break;
    }
    case SYS_DELTA_IPC_RECV: {
        ipc_msg_t msg;
        uint32_t cap = (uint32_t)a3;
        if (a3 > 0xFFFFFFFFu) {
            ret = (uint32_t)-1;
            break;
        }
        if (ipc_mail_recv(proc_current_pid(), a1, &msg) != 1) {
            ret = (uint32_t)-1;
        } else {
            if (a2 && msg.len) {
                uint32_t n = msg.len < cap ? msg.len : cap;
                if (n && (!is_user_ptr_writable((void *)(uintptr_t)a2, n) ||
                          copy_to_user((uintptr_t)a2, msg.data, n) != 0)) {
                    ret = (uint32_t)-1;
                    break;
                }
            }
            ret = msg.len;
        }
        break;
    }
    case SYS_DELTA_IPC_RECV_FROM: {
        ipc_msg_t msg;
        int32_t sender = 0;
        uint32_t cap = (uint32_t)a3;
        if (a3 > 0xFFFFFFFFu || (a4 && !is_user_ptr_writable((void *)(uintptr_t)a4, sizeof(sender)))) {
            ret = (uint32_t)-1;
            break;
        }
        if (ipc_mail_recv_from(proc_current_pid(), a1, &msg, &sender) != 1) {
            ret = (uint32_t)-1;
        } else {
            if (a2 && msg.len) {
                uint32_t n = msg.len < cap ? msg.len : cap;
                if (n && (!is_user_ptr_writable((void *)(uintptr_t)a2, n) ||
                          copy_to_user((uintptr_t)a2, msg.data, n) != 0)) {
                    ret = (uint32_t)-1;
                    break;
                }
            }
            if (a4 && copy_to_user((uintptr_t)a4, &sender, sizeof(sender)) != 0) {
                ret = (uint32_t)-1;
                break;
            }
            ret = msg.len;
        }
        break;
    }
    case SYS_INPUT_WATCH:
        if (a1)
            g_input_watch_pid = proc_current_pid();
        else if (g_input_watch_pid == proc_current_pid())
            g_input_watch_pid = 0;
        ret = 0u;
        break;
    case SYS_DELTA_IPC_WAIT: {
        uint32_t type = (uint32_t)a1;
        uint32_t timeout = (uint32_t)a2;
        int pid = proc_current_pid();
        uint32_t start = timer_get_ticks();
        int found = 0;

        if (ipc_mail_has(pid, type) ||
            (g_input_watch_pid == pid && input_has_pending())) {
            found = 1;
        } else {
            sched_set_waiting(1);
            for (;;) {
                if (ipc_mail_has(pid, type) ||
                    (g_input_watch_pid == pid && input_has_pending())) {
                    found = 1;
                    break;
                }
                if (timeout != 0u &&
                    (uint32_t)(timer_get_ticks() - start) >= timeout)
                    break;
                /* 9.6.4: сначала кооперативно уступить CPU и повторить
                 * проверку почты — во время RPC-обмена отправитель уже
                 * готов и ответ приходит без ожидания тика. Раньше hlt
                 * стоял до sched_yield, поэтому каждая ожидающая задача
                 * впереди адресата тратила полный тик (1 мс). hlt —
                 * только когда других готовых задач нет. */
                sched_yield();
                if (ipc_mail_has(pid, type) ||
                    (g_input_watch_pid == pid && input_has_pending())) {
                    found = 1;
                    break;
                }
                if (timeout != 0u &&
                    (uint32_t)(timer_get_ticks() - start) >= timeout)
                    break;
#ifndef DELTA_HOST_TEST
                __asm__ volatile("sti\n\thlt" ::: "memory");
#endif
            }
            sched_set_waiting(0);
        }
        ret = found ? 1u : 0u;
        break;
    }
    case SYS_DELTA_IPC_WATCH_EXIT:
        ret = ipc_mail_watch_exit(a1 ? proc_current_pid() : 0) == 0
                  ? 0u : (uint32_t)-1;
        break;
    default:
        return 0;
    }
    *ret_io = ret;
    return 1;
}
