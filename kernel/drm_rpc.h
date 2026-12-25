#ifndef DELTA_DRM_RPC_H
#define DELTA_DRM_RPC_H

#include <stdint.h>

#include "kernel/syscall.h"

/* kernel/drm_rpc.h — протокол RPC между ядром и внешним драйвером
 * drm-kms (пакет /system/drivers/drm-kms/). Сообщения передаются через
 * почтовые ящики IPC: ядро кладёт запрос в ящик процесса драйвера, драйвер
 * отвечает одним или несколькими чанками в ящик вызывающего процесса. */

#define DRM_RPC_REQ_TYPE       0x44520001u
#define DRM_RPC_RESP_TYPE      0x44520002u
#define DRM_RPC_RING_WAKE_TYPE 0x44520003u
#define DRM_RPC_DRIVER_NAME    "drm-kms"
#define DRM_RPC_MAX_ARGS       6u

/* Ограничение одного IPC-сообщения (IPC_MSG_MAX). */
#define DRM_RPC_MSG_MAX        64u
#define DRM_RPC_CHUNK_HDR_SIZE 16u
#define DRM_RPC_CHUNK_DATA_MAX (DRM_RPC_MSG_MAX - DRM_RPC_CHUNK_HDR_SIZE)

#define DRM_RPC_OP_INIT        1u
#define DRM_RPC_OP_INFO        2u
#define DRM_RPC_OP_MODE_GET    3u
#define DRM_RPC_OP_SET_MODE    4u
#define DRM_RPC_OP_FB_CREATE   5u
#define DRM_RPC_OP_FB_DESTROY  6u
#define DRM_RPC_OP_FB_INFO     7u
#define DRM_RPC_OP_FLIP        8u
#define DRM_RPC_OP_SYNC        9u
#define DRM_RPC_OP_SET_MODE_AUTO 10u
#define DRM_RPC_OP_FB_INFO_BATCH 11u
#define DRM_RPC_OP_FLIP_BATCH    12u
#define DRM_RPC_OP_RING_ATTACH   13u
#define DRM_RPC_OP_PLANE_SET     14u
#define DRM_RPC_OP_PLANE_GET     15u
#define DRM_RPC_OP_VBLANK_WAIT   16u
/* L0.7: асинхронный flip — запрос без ответа (драйвер применяет в очереди). */
#define DRM_RPC_OP_FLIP_ASYNC    17u

/* Приоритеты запросов (8.3.6): завершение кадра/синхронизация важнее
 * информационных и регистрационных запросов. */
#define DRM_RPC_PRIO_NORMAL    0u
#define DRM_RPC_PRIO_HIGH      1u

static inline uint32_t drm_rpc_priority_for_op(uint32_t op)
{
    switch (op) {
    case DRM_RPC_OP_FLIP:
    case DRM_RPC_OP_FLIP_BATCH:
    case DRM_RPC_OP_SYNC:
    case DRM_RPC_OP_PLANE_SET:
    case DRM_RPC_OP_VBLANK_WAIT:
        return DRM_RPC_PRIO_HIGH;
    default:
        return DRM_RPC_PRIO_NORMAL;
    }
}

#define DRM_RPC_MAX_BATCH 6u

typedef struct drm_rpc_fb_info_batch_req {
    uint32_t card;
    uint32_t count;
    uint32_t ids[DRM_RPC_MAX_BATCH];
} drm_rpc_fb_info_batch_req_t;

typedef struct drm_rpc_fb_info_batch_resp {
    int32_t status[DRM_RPC_MAX_BATCH];
    struct sys_drm_fb_info info[DRM_RPC_MAX_BATCH];
} drm_rpc_fb_info_batch_resp_t;

typedef struct drm_rpc_flip_batch_req {
    uint32_t card;
    uint32_t count;
    uint32_t ids[DRM_RPC_MAX_BATCH];
    uint32_t flags[DRM_RPC_MAX_BATCH];
} drm_rpc_flip_batch_req_t;

typedef struct drm_rpc_flip_batch_resp {
    int32_t status[DRM_RPC_MAX_BATCH];
} drm_rpc_flip_batch_resp_t;

typedef struct drm_rpc_request {
    uint32_t seq;
    uint32_t op;
    uint32_t pid;                 /* PID вызывающего процесса для ответа */
    uint32_t args[DRM_RPC_MAX_ARGS];
} drm_rpc_request_t;

typedef struct drm_rpc_chunk {
    uint32_t seq;
    int32_t status;
    uint32_t offset;
    uint32_t total;
} drm_rpc_chunk_t;

#endif /* DELTA_DRM_RPC_H */
