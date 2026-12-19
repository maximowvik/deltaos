#ifndef DELTA_DRM_RPC_H
#define DELTA_DRM_RPC_H

#include <stdint.h>

/* kernel/drm_rpc.h — протокол RPC между ядром и внешним драйвером
 * drm-kms (пакет /system/drivers/drm-kms/). Сообщения передаются через
 * почтовые ящики IPC: ядро кладёт запрос в ящик процесса драйвера, драйвер
 * отвечает одним или несколькими чанками в ящик вызывающего процесса. */

#define DRM_RPC_REQ_TYPE       0x44520001u
#define DRM_RPC_RESP_TYPE      0x44520002u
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
