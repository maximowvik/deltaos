#ifndef DELTA_IPC_H
#define DELTA_IPC_H

#include <stdint.h>

#include "ipc_ring.h"

/* kernel/ipc.h — IPC (TODO 1.6.1): pipes, signals, shared memory,
 * message queues. Модуль не зависит от железа и тестируется на хосте
 * (tests/test_ipc.c, -DIPC_HOST_TEST), кроме выделения физических
 * страниц для shared memory. */

#define IPC_PIPE_MAX        16
#define IPC_PIPE_BUF        512
#define IPC_SHM_MAX         32
#define IPC_SHM_MAX_PAGES   2048
#define IPC_SHM_MAX_BYTES   (IPC_SHM_MAX_PAGES * 4096u)
#define IPC_SHM_ATTACH_MAX  56
#define IPC_MQ_MAX          16
#define IPC_MQ_SLOTS        8
/* 9.6.4: per-process mailbox несёт всплеск событий ввода (KEY+TEXT+release). */
#define IPC_MAIL_SLOTS      64
#define IPC_MSG_MAX         512
#define IPC_MAX_PROCS       32
#define IPC_NSIG            16

/* Номера сигналов (совпадают с привычными POSIX-значениями). */
#define IPC_SIGUSR1         10
#define IPC_SIGUSR2         12
#define IPC_SIGTERM         15
#define IPC_SIG_DFL         0u
#define IPC_SIG_IGN         1u

#define IPC_MSG_F_ZC        1u /* payload в shared memory (zero-copy) */

typedef struct ipc_msg {
    uint32_t type;
    uint32_t len;
    int32_t sender_pid;   /* verified sender for mailbox messages, 0 for MQ */
    uint32_t flags;       /* IPC_MSG_F_ZC */
    uint32_t shm_id;      /* ZC: сегмент shared memory */
    uint32_t offset;      /* ZC: смещение payload в сегменте */
    uint32_t reserved;
    uint8_t data[IPC_MSG_MAX];
} ipc_msg_t;

/* --- Pipes ------------------------------------------------------------- */
int ipc_pipe_create(void);                 /* pipe id >= 1 или -1 */
int ipc_pipe_read(int id, void *buf, uint32_t len);
int ipc_pipe_write(int id, const void *buf, uint32_t len);
int ipc_pipe_close_read(int id);
int ipc_pipe_close_write(int id);
/* Дублировать конец pipe при fork: 1 = reader, 2 = writer. */
int ipc_pipe_dup(int id, int pipe_dir);

/* --- Signals ----------------------------------------------------------- */
int ipc_signal_set(int pid, int sig, uint32_t handler);
int ipc_signal_send(int pid, int sig);
int ipc_signal_take(int pid, int *sig_out, uint32_t *handler_out);
int ipc_signal_get_handler(int pid, int sig, uint32_t *handler_out);
void ipc_signal_deliver(int pid);

/* --- Shared memory ----------------------------------------------------- */
int ipc_shm_create(uint32_t key, uint32_t size);
int ipc_shm_get_info(int id, uint32_t *size_out, uint32_t *pages_out,
                     uint64_t *phys_out);
int ipc_shm_get_page(int id, uint32_t index, uint64_t *phys_out);
int ipc_shm_add_attach(int id, int pid, uint32_t virt);
int ipc_shm_find_attach(int pid, uint32_t virt, int *id_out,
                        uint32_t *pages_out);
int ipc_shm_remove_attach(int pid, uint32_t virt, int *id_out,
                          uint32_t *pages_out);
int ipc_shm_destroy(int id);
int ipc_shm_set_owner(int id, int pid);
/* Удерживать сегмент до получения zero-copy сообщения (destroy отложен). */
int ipc_shm_hold(int id);
int ipc_shm_release(int id);
void ipc_shm_process_exit(int pid);

/* --- Message queues ---------------------------------------------------- */
int ipc_mq_create(uint32_t key, int owner_pid);
int ipc_mq_send(int id, uint32_t type, const void *data, uint32_t len);
int ipc_mq_recv(int id, uint32_t type, ipc_msg_t *out);
int ipc_mq_destroy(int id);
void ipc_mq_process_exit(int pid);

/* --- Per-process mailboxes (DeltaOS delta_ipc_send, TODO 1.8.2) -------- */
/* Kernel-originated lifecycle event: payload is int32_t[2] = {pid, status}. */
#define IPC_MAIL_TYPE_PROC_EXIT  0x44455058u

int ipc_mail_send(int dst_pid, uint32_t type, const void *data, uint32_t len);
int ipc_mail_send_ex(int dst_pid, uint32_t type, const void *data,
                     uint32_t len, int32_t sender_pid);
/* Zero-copy сообщение: payload лежит в shm_id[offset..offset+len), ядро
 * не копирует его; сегмент удерживается до получения получателем. */
int ipc_mail_send_zc(int dst_pid, uint32_t type, int shm_id,
                     uint32_t offset, uint32_t len, int32_t sender_pid);
int ipc_mail_recv(int pid, uint32_t type, ipc_msg_t *out);
int ipc_mail_recv_from(int pid, uint32_t type, ipc_msg_t *out,
                       int32_t *sender_pid_out);
/* 1 если в ящике pid есть подходящее сообщение, не извлекая его. */
int ipc_mail_has(int pid, uint32_t type);

/* Приём zero-copy сообщения: сегмент маппится в процесс получателя
 * (zero-copy), deскриптор возвращается в ipc_zc_delivery_t. */
typedef struct ipc_zc_delivery {
    uint32_t type;
    uint32_t length;
    int32_t sender_pid;
    uint32_t shm_id;
    uint32_t offset;
    uint32_t virt;      /* база маппинга в получателе */
    uint32_t pages;     /* число страниц для detach */
    uint32_t flags;
} ipc_zc_delivery_t;

int ipc_zc_recv_map(int pid, uint32_t type, ipc_zc_delivery_t *out);

/* Асинхронное SQ/CQ-кольцо IPC (io_uring-стиль, 1.6.3). */
int ipc_ring_setup(int pid, uint32_t entries, uint32_t *ring_id_out,
                   uint32_t *virt_out);
int ipc_ring_enter(int pid, int ring_id, uint32_t to_submit,
                   uint32_t min_complete, uint32_t timeout_ms);
int ipc_ring_destroy(int pid, int ring_id);
void ipc_ring_process_exit(int pid);
#ifdef IPC_HOST_TEST
void *ipc_shm_host_ptr(int id);
void *ipc_ring_host_base(int ring_id);
#endif
/* Single kernel watcher receives IPC_MAIL_TYPE_PROC_EXIT for every process
 * exit (except its own); watcher_pid <= 0 clears registration. */
int ipc_mail_watch_exit(int watcher_pid);
void ipc_mail_notify_process_exit(int32_t pid, int32_t status);
void ipc_mail_process_exit(int pid);

/* --- Общая очистка ресурсов процесса ----------------------------------- */
void ipc_init(void);
void ipc_process_exit(int pid);

#endif /* DELTA_IPC_H */
