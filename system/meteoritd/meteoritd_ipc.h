#ifndef DELTA_METEORITD_IPC_H
#define DELTA_METEORITD_IPC_H

#include <stdint.h>
#include "../meteorit/include/meteorit/wire.h"

/* Компактный управляющий протокол клиент <-> meteoritd поверх
 * per-process mailbox DeltaIPC (лимит одного сообщения — 64 байта).
 * Транспорт: delta_ipc_send/recv, типы сообщений MD_IPC_*_TYPE. */

#define MD_IPC_MAGIC       0x4D444950u /* "MDIP" */
#define MD_IPC_VERSION     3u
#define MD_IPC_WIRE_SIZE   56u
#define MD_IPC_MAX_DAMAGE  4u
#define MD_IPC_DAMAGE_WIRE 8u /* int16 x,y + uint16 w,h */
#define MD_IPC_MAX_WIRE    (MD_IPC_WIRE_SIZE + MD_IPC_MAX_DAMAGE * MD_IPC_DAMAGE_WIRE)
#define MD_IPC_REQ_TYPE    0x4D440001u
#define MD_IPC_RESP_TYPE   0x4D440002u
#define MD_IPC_EVENT_TYPE  0x4D440003u
#define MD_IPC_PROC_EXIT_TYPE 0x44455058u /* IPC_MAIL_TYPE_PROC_EXIT */

#define MD_IPC_KIND_REQ    1u
#define MD_IPC_KIND_RESP   2u
#define MD_IPC_KIND_EVENT  3u

/* 9.6.3: one-way запросы (COMMIT) обрабатываются без отправки RESP. */
#define MD_FLAG_NO_REPLY 0x80000000u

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
#define MD_OP_SET_TITLE       17u
#define MD_OP_REQUEST_FRAME   18u
#define MD_OP_FENCE_SIGNAL    19u
#define MD_OP_GET_STATS       20u
#define MD_OP_SET_ICON       21u
#define MD_OP_SET_BUTTONS    22u
#define MD_OP_GET_STATS_EXT  23u /* v[0]=page -> 6 полей расширенной статистики */

/* 5.2: протокол клиента политики meteorit-wm <-> сервер meteoritd.
 * ATTACH/COUNT/SURFACE — чтение состояния (SURFACE: v[0]=index,
 * v[1]=0 -> id,owner,x,y,w,h; v[1]=1 -> flags,visible,minimized,focus,
 * buttons,z). FOCUS/MOVE/RAISE/DECOR — мутации, разрешены только
 * привязанному WM-клиенту. */
#define MD_OP_WM_ATTACH      30u /* () -> generation,w,h,count,focus,0 */
#define MD_OP_WM_COUNT       31u /* () -> count,focus,generation,order_count,0,0 */
#define MD_OP_WM_SURFACE     32u /* (index, page) -> 6 полей */
#define MD_OP_WM_FOCUS       33u /* (surface_id) -> 0 */
#define MD_OP_WM_MOVE        34u /* (surface_id, x, y) -> 0 */
#define MD_OP_WM_RAISE       35u /* (surface_id) -> 0 */
#define MD_OP_WM_DECOR       36u /* (surface_id, enabled) -> 0 */
/* 10.1.1: wire v2 ops (атрибуты вместо v[6]). */
#define MD_OP_ABI_INFO        METEORIT_WIRE_OP_ABI_INFO
#define MD_OP_STATS_V2        METEORIT_WIRE_OP_STATS
#define MD_EVENT_SURFACE_LOST 0x0101u
#define MD_EVENT_FRAME_DONE   0x0102u

typedef struct md_ipc_msg {
    uint32_t magic;
    uint16_t kind;
    uint16_t op;
    int32_t pid;          /* client: claimed pid; server: verified sender */
    uint32_t seq;
    int32_t status;
    uint32_t generation;  /* session generation; 0 only for initial discovery */
    uint32_t flags;
    uint32_t damage_count;
    uint32_t v[6];
    int32_t damage[MD_IPC_MAX_DAMAGE][4]; /* x, y, w, h (local coords) */
    uint32_t wire_version; /* 3 = legacy v[6], 2 = wire v2 attrs; не кодируется в legacy */
} md_ipc_msg_t;

int md_ipc_init(void);
unsigned md_ipc_encode(const md_ipc_msg_t *m, void *buf, unsigned cap);
int md_ipc_decode(const void *buf, unsigned len, md_ipc_msg_t *out);
/* 10.1.1: wire v2 и приёмник с legacy-shim. */
unsigned md_ipc_encode_v2(const md_ipc_msg_t *m, void *buf, unsigned cap);
int md_ipc_decode_v2(const void *buf, unsigned len, md_ipc_msg_t *out);
int md_ipc_decode_any(const void *buf, unsigned len, md_ipc_msg_t *out);
int md_ipc_send_msg(int dst_pid, uint32_t type, const md_ipc_msg_t *m);
int md_ipc_recv_msg(uint32_t type, md_ipc_msg_t *m);
int md_ipc_recv_msg_from(uint32_t type, md_ipc_msg_t *m, int32_t *sender_out);
int md_ipc_recv_exit(int32_t *pid_out, int32_t *status_out);
int md_ipc_call(int dst_pid, uint16_t op, const uint32_t args[6],
                int32_t *status_out, uint32_t reply[6], uint32_t timeout_ms);

#endif /* DELTA_METEORITD_IPC_H */
