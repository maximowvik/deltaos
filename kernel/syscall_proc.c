#include "syscall_internal.h"

int syscall_proc_dispatch(uint32_t nr, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, int cur_pid, int drv_id, struct syscall_regs *regs, uint64_t *ret_io)
{
    uint64_t ret = *ret_io;
    (void)a1; (void)a2; (void)a3; (void)a4; (void)a5;
    (void)cur_pid; (void)drv_id; (void)regs;
    switch (nr) {
    case SYS_EXIT: {
        thread_mark_current_exit((int)a1);
        proc_exit_current((int)a1);
        sched_exit_current(); /* switch away; never returns */
        ret = 0;
        break;
    }
    case SYS_GET_ARGS: {
        const char *s = elf_get_prog_args();
        unsigned cap = (uint32_t)a2, i = 0;
        if (a2 > 0xFFFFFFFFu) {
            ret = (uint32_t)-1;
            break;
        }
        if (cap && (!a1 || !is_user_ptr_writable((void *)(uintptr_t)a1, cap))) {
            ret = (uint32_t)-1;
            break;
        }
        if (a1 && cap) {
            while (s[i] && i + 1 < cap) ++i;
            if (copy_to_user((uintptr_t)a1, s, i + 1u) != 0) {
                ret = (uint32_t)-1;
                break;
            }
            ret = i;
        } else {
            ret = 0;
        }
        break;
    }
    case SYS_GETPID:
        ret = (uint32_t)proc_current_pid();
        break;
    case SYS_SHELL_INTERRUPT: {
        int caller = proc_current_pid();
        int pid = (int)a1;
        int children = a2 ? 1 : 0;
        if (pid <= 0)
            pid = caller;
        if (pid != caller && proc_getppid(pid) != caller)
            ret = (uint32_t)-1;
        else
            ret = (uint32_t)shell_interrupt(pid, children);
        break;
    }
    case SYS_SET_PROC_NAME: {
        char name[PROC_NAME_MAX];
        if (copy_user_string(name, sizeof(name), (uintptr_t)a1) < 0 ||
            !name[0])
            ret = (uint32_t)-1;
        else
            ret = proc_set_current_name(name) == 0 ? 0u : (uint32_t)-1;
        break;
    }
    case SYS_FIND_PROCESS: {
        char name[PROC_NAME_MAX * 2];
        if (copy_user_string(name, sizeof(name), (uintptr_t)a1) < 0) {
            ret = 0;
            break;
        }
        ret = (uint32_t)proc_find_by_name(name);
        break;
    }
    case SYS_SLEEP:
        sys_sleep_idle_ms((uint32_t)a1);
        ret = 0;
        break;
    case SYS_SLEEP_IDLE:
        sys_sleep_idle_ms((uint32_t)a1);
        ret = 0;
        break;
    case SYS_YIELD:
        sched_yield();
        ret = 0;
        break;
    case SYS_GETPPID:
        ret = (uint32_t)proc_getppid(proc_current_pid());
        break;
    case SYS_SETPGID: {
        int caller = proc_current_pid();
        int pid = a1 ? (int)a1 : caller;
        int pgid = (int)a2;
        ret = proc_setpgid(caller, pid, pgid) == 0 ? 0u : (uint32_t)-1;
        break;
    }
    case SYS_GETPGID: {
        int pid = a1 ? (int)a1 : proc_current_pid();
        int pgid = proc_getpgid(pid);
        ret = pgid >= 0 ? (uint32_t)pgid : (uint32_t)-1;
        break;
    }
    case SYS_FORK:
        ret = (uint32_t)proc_user_fork_current(regs);
        break;
    case SYS_EXEC: {
        uint64_t cr3 = 0, frame = 0;
        const process_t *p;
        char path[FS_PATH_CAP];
        if (copy_user_string(path, sizeof(path), (uintptr_t)a1) < 0 ||
            proc_user_exec_current(path, fs_get_cur_drive(), &cr3, &frame) != 0) {
            ret = (uint32_t)-1;
            break;
        }
        p = proc_find(proc_current_pid());
        syscall_redirect_cr3 = cr3;
        syscall_redirect_esp = frame;
        syscall_redirect_space = p ? p->vm : 0;
        ret = 0;
        break;
    }
    case SYS_WAIT: {
        int pid = proc_current_pid();
        int target = (int)a1;
        int status_out = 0;
        int r;
        if (a2 && !is_user_ptr_writable((void *)(uintptr_t)a2, sizeof(int))) {
            ret = (uint32_t)-1;
            break;
        }
        for (;;) {
            r = proc_wait(pid, target, &status_out);
            if (r > 0) {
                if (a2 &&
                    copy_to_user((uintptr_t)a2, &status_out,
                                 sizeof(status_out)) != 0) {
                    ret = (uint32_t)-1;
                    break;
                }
                ret = (uint32_t)r;
                break;
            }
            if (r < 0) {
                ret = (uint32_t)-1;
                break;
            }
            if (!sched_block_wait(SCHED_WAIT_PROC, pid, (uint32_t)target,
                                  0u))
                sched_yield();
        }
        break;
    }
    case SYS_WAIT_NOHANG: {
        int pid = proc_current_pid();
        int target = (int)a1;
        int status_out = 0;
        int r;
        if (a2 && !is_user_ptr_writable((void *)(uintptr_t)a2, sizeof(int))) {
            ret = (uint32_t)-1;
            break;
        }
        r = proc_wait_nohang(pid, target, &status_out);
        if (r > 0) {
            if (a2 &&
                copy_to_user((uintptr_t)a2, &status_out,
                             sizeof(status_out)) != 0) {
                ret = (uint32_t)-1;
                break;
            }
            ret = (uint32_t)r;
        } else {
            ret = r == 0 ? 0u : (uint32_t)-1;
        }
        break;
    }
    case SYS_DELTA_SPAWN: {
        char path[FS_PATH_CAP];
        if (copy_user_string(path, sizeof(path), (uintptr_t)a1) < 0) {
            ret = (uint32_t)-1;
            break;
        }
        ret = (uint32_t)proc_spawn_elf_from(proc_current_pid(), path, a2);
        break;
    }
    case SYS_SET_PROG_ARGS: {
        char args[128];
        if (copy_user_string(args, sizeof(args), (uintptr_t)a1) < 0) {
            ret = (uint32_t)-1;
            break;
        }
        elf_set_prog_args(args);
        ret = 0;
        break;
    }
    default:
        return 0;
    }
    *ret_io = ret;
    return 1;
}
