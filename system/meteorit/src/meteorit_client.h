#ifndef METEORIT_CLIENT_H
#define METEORIT_CLIENT_H

#include <stdint.h>
#include "../include/meteorit/abi.h"
#include "../include/meteorit/wire.h"

/* Внутренний компактный транспорт клиента meteoritd (этап 5).
 * Формат совместим с system/meteoritd/meteoritd_ipc.h: 44/48-байтные
 * сообщения через per-process mailbox DeltaIPC. */

#define MCL_IPC_MAGIC       0x4D444950u /* "MDIP" */
#define MCL_IPC_VERSION     3u
#define MCL_IPC_WIRE_SIZE   56u
#define MCL_IPC_MAX_DAMAGE  4u
#define MCL_IPC_DAMAGE_WIRE 8u
#define MCL_IPC_MAX_WIRE    (MCL_IPC_WIRE_SIZE + MCL_IPC_MAX_DAMAGE * MCL_IPC_DAMAGE_WIRE)
#define MCL_IPC_REQ_TYPE    0x4D440001u
#define MCL_IPC_RESP_TYPE   0x4D440002u
#define MCL_IPC_EVENT_TYPE  0x4D440003u

#define MCL_KIND_REQ    1u
#define MCL_KIND_RESP   2u
#define MCL_KIND_EVENT  3u

/* 9.6.3: клиент не ждёт RESP на горячие COMMIT (swapchain present). */
#define MCL_FLAG_NO_REPLY 0x80000000u

#define MCL_OP_PING            1u
#define MCL_OP_GET_INFO        2u
#define MCL_OP_CREATE_SURFACE  3u
#define MCL_OP_DESTROY_SURFACE 4u
#define MCL_OP_ATTACH_MEM      5u
#define MCL_OP_COMMIT          6u
#define MCL_OP_FRAME_DONE      7u
#define MCL_OP_FOCUS           8u
#define MCL_OP_MOVE            9u
#define MCL_OP_RESIZE          10u
#define MCL_OP_MINIMIZE        11u
#define MCL_OP_RAISE           12u
#define MCL_OP_LOWER           13u
#define MCL_OP_SET_RESOLUTION  14u
#define MCL_OP_ACQUIRE_DISPLAY 15u
#define MCL_OP_FENCE_WAIT      16u
#define MCL_OP_SET_TITLE       17u
#define MCL_OP_REQUEST_FRAME   18u
#define MCL_OP_FENCE_SIGNAL    19u
#define MCL_OP_GET_STATS       20u
#define MCL_OP_SET_ICON        21u
#define MCL_OP_SET_BUTTONS     22u
#define MCL_OP_GET_STATS_EXT   23u
#define MCL_OP_SET_CURSOR      24u

#define MCL_INPUT_KEY   1u
#define MCL_INPUT_REL   2u
#define MCL_INPUT_ABS   3u
#define MCL_INPUT_WHEEL 4u
#define MCL_INPUT_BUTTON 5u
#define MCL_INPUT_TEXT  6u
#define MCL_EVENT_SURFACE_LOST 0x0101u
#define MCL_EVENT_FRAME_DONE   0x0102u
#define MCL_EVENT_CLOSE        0x0103u
#define MCL_EVENT_CONFIGURE    0x0104u
#define MCL_EVENT_FOCUS_IN     0x0105u
#define MCL_EVENT_FOCUS_OUT    0x0106u
#define MCL_EVENT_POINTER_ENTER 0x0107u
#define MCL_EVENT_POINTER_LEAVE 0x0108u
#define MCL_EVENT_PROPERTY_NOTIFY 0x0109u

/* Внутренние коды — алиасы единого meteorit_status_t (10.1.1). */
#define MCL_OK              METEORIT_STATUS_OK
#define MCL_ERR_BUS         METEORIT_STATUS_BUS
#define MCL_ERR_STALE_GEN   METEORIT_STATUS_STALE_GEN
#define MCL_ERR_SERVER      METEORIT_STATUS_SERVER
#define MCL_ERR_BUSY        METEORIT_STATUS_BUSY
#define MCL_ERR_TIMEOUT     METEORIT_STATUS_TIMEOUT
#define MCL_ERR_DENIED      METEORIT_STATUS_DENIED
#define MCL_ERR_STALE_HANDLE METEORIT_STATUS_STALE_HANDLE
#define MCL_ERR_VERSION_MISMATCH METEORIT_STATUS_VERSION_MISMATCH
#define MCL_WIRE_VERSION    METEORIT_WIRE_VERSION
#define MCL_OP_ABI_INFO     METEORIT_WIRE_OP_ABI_INFO
#define MCL_OP_STATS_V2     METEORIT_WIRE_OP_STATS

typedef struct mcl_msg {
    uint32_t magic;
    uint16_t kind;
    uint16_t op;
    int32_t pid;
    uint32_t seq;
    int32_t status;
    uint32_t generation;
    uint32_t flags;
    uint32_t damage_count;
    uint32_t v[6];
    int32_t damage[MCL_IPC_MAX_DAMAGE][4];
} mcl_msg_t;

typedef struct mcl_event {
    uint32_t target_surface;
    uint32_t type;
    uint32_t code;
    int32_t value;
    int32_t local_x;
    int32_t local_y;
    uint32_t buttons;
    uint32_t fence;
    uint64_t present_ts_ns;
    uint32_t refresh_period_ns;
    uint64_t ts_ns;
} mcl_event_t;

unsigned mcl_encode(const mcl_msg_t *m, void *buf, unsigned cap);
int mcl_decode(const void *buf, unsigned len, mcl_msg_t *out);
int mcl_make_request(mcl_msg_t *m, uint16_t op, int32_t pid,
                     uint32_t seq, const uint32_t args[6]);
int mcl_make_request_gen(mcl_msg_t *m, uint16_t op, int32_t pid,
                         uint32_t seq, uint32_t generation,
                         const uint32_t args[6]);
int mcl_is_response(const mcl_msg_t *m, uint32_t seq);
int mcl_map_status(int32_t status);
int mcl_decode_event(const mcl_msg_t *m, mcl_event_t *out);

/* Wire v2: явная схема с атрибутами (10.1.1). */
int mcl_v2_make_request(meteorit_wire_msg_t *m, uint16_t op, int32_t pid,
                        uint32_t seq, uint32_t generation);
unsigned mcl_v2_encode(const meteorit_wire_msg_t *m, void *buf, unsigned cap);
int mcl_v2_decode(const void *buf, unsigned len, meteorit_wire_msg_t *out);

typedef int (*mcl_fence_poll_fn)(void *ctx);
typedef void (*mcl_sleep_fn)(void *ctx, unsigned ms);
/* Ожидание fence: poll возвращает MCL_OK / MCL_ERR_BUSY / ошибку. */
int mcl_wait_fence(unsigned timeout_ms, unsigned poll_ms,
                   mcl_fence_poll_fn poll, mcl_sleep_fn sleep, void *ctx);

#endif /* METEORIT_CLIENT_H */
