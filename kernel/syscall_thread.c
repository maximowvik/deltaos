#include "syscall_internal.h"

int syscall_thread_dispatch(uint32_t nr, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, int cur_pid, int drv_id, struct syscall_regs *regs, uint64_t *ret_io)
{
    uint64_t ret = *ret_io;
    (void)a1; (void)a2; (void)a3; (void)a4; (void)a5;
    (void)cur_pid; (void)drv_id; (void)regs;
    switch (nr) {
    case SYS_THREAD_CREATE:
        ret = (uint32_t)proc_user_thread_create(proc_current_pid(), a1, a2, a3);
        break;
    case SYS_THREAD_EXIT:
        thread_exit_current((int)a1); /* never returns */
        ret = 0;
        break;
    case SYS_THREAD_JOIN: {
        int status_out = 0;
        if (a2 && !is_user_ptr_writable((void *)(uintptr_t)a2, sizeof(int))) {
            ret = (uint32_t)-1;
            break;
        }
        if (thread_user_join(proc_current_pid(), (int)a1, &status_out) != 0) {
            ret = (uint32_t)-1;
        } else {
            if (a2 &&
                copy_to_user((uintptr_t)a2, &status_out,
                             sizeof(status_out)) != 0) {
                ret = (uint32_t)-1;
            } else {
                ret = 0;
            }
        }
        break;
    }
    case SYS_THREAD_SELF:
        ret = (uint32_t)thread_current_tid();
        break;
    case SYS_THREAD_DETACH:
        ret = thread_user_detach(proc_current_pid(), (int)a1) == 0
                  ? 0u : (uint32_t)-1;
        break;
    case SYS_TLS_GET: {
        uint32_t value = 0;
        ret = thread_tls_get_current((int)a1, &value) == 0
                  ? value : (uint32_t)-1;
        break;
    }
    case SYS_TLS_SET:
        ret = thread_tls_set_current((int)a1, a2) == 0
                  ? 0u : (uint32_t)-1;
        break;
    case SYS_MUTEX_CREATE:
        ret = (uint32_t)thread_mutex_create();
        break;
    case SYS_MUTEX_LOCK:
        ret = thread_mutex_lock_handle((int)a1) == 0 ? 0u : (uint32_t)-1;
        break;
    case SYS_MUTEX_TRYLOCK:
        ret = thread_mutex_trylock_handle((int)a1) == 0 ? 0u : (uint32_t)-1;
        break;
    case SYS_MUTEX_UNLOCK:
        ret = thread_mutex_unlock_handle((int)a1) == 0 ? 0u : (uint32_t)-1;
        break;
    case SYS_MUTEX_DESTROY:
        ret = thread_mutex_destroy_handle((int)a1) == 0 ? 0u : (uint32_t)-1;
        break;
    case SYS_SEM_CREATE:
        ret = (uint32_t)thread_sem_create((int)a1);
        break;
    case SYS_SEM_WAIT:
        ret = thread_sem_wait_handle((int)a1) == 0 ? 0u : (uint32_t)-1;
        break;
    case SYS_SEM_TRYWAIT:
        ret = thread_sem_trywait_handle((int)a1) == 0 ? 0u : (uint32_t)-1;
        break;
    case SYS_SEM_POST:
        ret = thread_sem_post_handle((int)a1) == 0 ? 0u : (uint32_t)-1;
        break;
    case SYS_SEM_DESTROY:
        ret = thread_sem_destroy_handle((int)a1) == 0 ? 0u : (uint32_t)-1;
        break;
    default:
        return 0;
    }
    *ret_io = ret;
    return 1;
}
