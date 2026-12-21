#include "syscall_internal.h"

int syscall_mem_dispatch(uint32_t nr, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4, uint64_t a5, int cur_pid, int drv_id, struct syscall_regs *regs, uint64_t *ret_io)
{
    uint64_t ret = *ret_io;
    (void)a1; (void)a2; (void)a3; (void)a4; (void)a5;
    (void)cur_pid; (void)drv_id; (void)regs;
    switch (nr) {
    case SYS_MEM_ALLOC: {
        uint32_t addr = 0;
        ret = proc_user_heap_alloc_current((uint32_t)a1, &addr) == 0
                  ? (uint64_t)addr : 0u;
        break;
    }
    case SYS_MEM_FREE:
        ret = proc_user_heap_free_current((uint32_t)(uintptr_t)a1) == 0
                  ? 0u : (uint32_t)-1;
        break;
    case SYS_MEM_REALLOC: {
        uint32_t addr = 0;
        ret = proc_user_heap_realloc_current((uint32_t)(uintptr_t)a1,
                                             (uint32_t)a2, &addr) == 0
                  ? (uint64_t)addr : 0u;
        break;
    }
    case SYS_MMAP: {
        struct sys_mmap_args args;
        if (!a1 ||
            !is_user_ptr_valid((const void *)(uintptr_t)a1, sizeof(args)) ||
            copy_from_user(&args, (uintptr_t)a1, sizeof(args)) != 0) {
            ret = 0;
            break;
        }
        ret = sys_mmap(&args);
        break;
    }
    case SYS_MUNMAP:
        ret = proc_user_munmap_current(a1, a2) == 0 ? 0u : (uint32_t)-1;
        break;
    case SYS_IOCTL:
        ret = (uint32_t)sys_ioctl((int)a1, (int)a2,
                                  (void *)(uintptr_t)a3);
        break;
    default:
        return 0;
    }
    *ret_io = ret;
    return 1;
}
