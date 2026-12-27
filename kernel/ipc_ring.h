#ifndef DELTA_IPC_RING_H
#define DELTA_IPC_RING_H

#include <stdint.h>

/* kernel/ipc_ring.h — ABI общего SQ/CQ-кольца IPC в стиле io_uring (1.6.3).
 * Страницы кольца маппятся в процесс пользователя: SQE пользователь пишет
 * в разделяемую память, ядро читает их без copy_from_user; CQE ядро пишет
 * в разделяемую память, пользователь читает результат без syscall-копии.
 * Payload zero-copy-сообщений живёт в SYS_SHM_* сегменте, поэтому и данные,
 * и дескрипторы не проходят через 512-байтные буферы kernel/ipc.c. */

#define IPC_RING_MAGIC         0x49504352u /* 'IPCR' */
#define IPC_RING_VERSION       1u
#define IPC_RING_MAX           8u
#define IPC_RING_MAX_ENTRIES   64u
#define IPC_RING_MIN_ENTRIES   2u
#define IPC_RING_HDR_BYTES     64u

#define IPC_RING_OP_SEND_ZC    1u
#define IPC_RING_OP_RECV_ZC    2u

typedef struct ipc_ring_hdr {
    uint32_t magic;
    uint32_t version;
    uint32_t entries;       /* SQ entries (power of two) */
    uint32_t cq_entries;    /* CQ entries (2 * entries) */
    uint32_t sq_head;       /* kernel consumer */
    uint32_t sq_tail;       /* user producer */
    uint32_t cq_head;       /* user consumer */
    uint32_t cq_tail;       /* kernel producer */
    uint32_t flags;
    uint32_t reserved[7];
} ipc_ring_hdr_t;           /* 64 bytes */

typedef struct ipc_ring_sqe {
    uint32_t op;            /* IPC_RING_OP_* */
    uint32_t flags;
    int32_t dst_pid;
    uint32_t type;
    uint32_t shm_id;
    uint32_t offset;
    uint32_t length;
    uint32_t reserved;
    uint64_t user_data;
    uint32_t reserved2[6];
} ipc_ring_sqe_t;           /* 64 bytes */

typedef struct ipc_ring_cqe {
    uint64_t user_data;
    int32_t result;         /* >= 0: длина payload; < 0: ошибка */
    uint32_t flags;         /* IPC_MSG_F_ZC и др. */
    uint32_t type;
    int32_t sender_pid;
    uint32_t length;
    uint32_t shm_id;
    uint32_t offset;
    uint32_t virt;          /* база замапленного в получателя сегмента */
    uint32_t pages;         /* число страниц маппинга (для detach) */
    uint32_t reserved[5];
} ipc_ring_cqe_t;           /* 64 bytes */

static inline ipc_ring_sqe_t *ipc_ring_sq(ipc_ring_hdr_t *h)
{
    return (ipc_ring_sqe_t *)((uint8_t *)h + IPC_RING_HDR_BYTES);
}

static inline ipc_ring_cqe_t *ipc_ring_cq(ipc_ring_hdr_t *h)
{
    return (ipc_ring_cqe_t *)((uint8_t *)h + IPC_RING_HDR_BYTES +
                              (uint64_t)h->entries * sizeof(ipc_ring_sqe_t));
}

static inline uint32_t ipc_ring_bytes(uint32_t entries)
{
    return (uint32_t)(IPC_RING_HDR_BYTES +
                      (uint64_t)entries * sizeof(ipc_ring_sqe_t) +
                      (uint64_t)entries * 2u * sizeof(ipc_ring_cqe_t));
}

static inline uint32_t ipc_ring_load32(const uint32_t *p)
{
    return *(const volatile uint32_t *)p;
}

static inline void ipc_ring_store32(uint32_t *p, uint32_t v)
{
    *(volatile uint32_t *)p = v;
}

static inline void ipc_ring_barrier(void)
{
#if defined(__x86_64__) || defined(__i386__)
    __asm__ __volatile__("mfence" ::: "memory");
#else
    __sync_synchronize();
#endif
}

#endif /* DELTA_IPC_RING_H */
