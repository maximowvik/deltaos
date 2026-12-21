#ifndef DELTA_METEORITD_IPC_H
#define DELTA_METEORITD_IPC_H

#include <stdint.h>

/* Компактный управляющий протокол клиент <-> meteoritd поверх
 * per-process mailbox DeltaIPC (лимит одного сообщения — 64 байта).
 * Транспорт: delta_ipc_send/recv, типы сообщений MD_IPC_*_TYPE. */

#define MD_IPC_MAGIC       0x4D444950u /* "MDIP" */
#define MD_IPC_REQ_TYPE    0x4D440001u
#define MD_IPC_RESP_TYPE   0x4D440002u
#define MD_IPC_EVENT_TYPE  0x4D440003u

#define MD_IPC_KIND_REQ    1u
#define MD_IPC_KIND_RESP   2u
#define MD_IPC_KIND_EVENT  3u

#define MD_OP_PING            1u
#define MD_OP_GET_INFO        2u
#define MD_OP_CREATE_SURFACE  3u
#define MD_OP_DESTROY_SURFACE 4u
#define MD_OP_ATTACH_MEM      5u
#define MD_OP_COMMIT          6u
#define MD_OP_FRAME_DONE      7u
#define MD_OP_FOCUS           8u
#define MD_OP_MOVE            9u
#define MD_OP_RESIZE          10u
#define MD_OP_MINIMIZE        11u
#define MD_OP_RAISE           12u
#define MD_OP_LOWER           13u
#define MD_OP_SET_RESOLUTION  14u
#define MD_OP_ACQUIRE_DISPLAY 15u
#define MD_OP_FENCE_WAIT      16u

typedef struct md_ipc_msg {
    uint32_t magic;
    uint16_t kind;
    uint16_t op;
    int32_t pid;
    uint32_t seq;
    int32_t status;
    uint32_t v[6];
} md_ipc_msg_t;

int md_ipc_init(void);
unsigned md_ipc_encode(const md_ipc_msg_t *m, void *buf, unsigned cap);
int md_ipc_decode(const void *buf, unsigned len, md_ipc_msg_t *out);
int md_ipc_send_msg(int dst_pid, uint32_t type, const md_ipc_msg_t *m);
int md_ipc_recv_msg(uint32_t type, md_ipc_msg_t *m);
int md_ipc_call(int dst_pid, uint16_t op, const uint32_t args[6],
                int32_t *status_out, uint32_t reply[6], uint32_t timeout_ms);

#endif /* DELTA_METEORITD_IPC_H */
