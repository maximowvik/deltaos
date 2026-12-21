#ifndef KERNEL_SYS_FD_H
#define KERNEL_SYS_FD_H

/* Per-process таблица файловых дескрипторов (fd >= 3). */
void sys_fd_cleanup_pid(int pid);
void sys_fd_cleanup_current(void);
/* Скопировать дескрипторы родителя ребёнку при fork/spawn.
 * Возвращает 0 при успехе (в том числе если у родителя нет таблицы). */
int sys_fd_fork(int parent_pid, int child_pid);

#endif /* KERNEL_SYS_FD_H */
