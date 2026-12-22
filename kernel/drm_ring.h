#ifndef KERNEL_DRM_RING_H
#define KERNEL_DRM_RING_H

#include <stdint.h>

#include "drm_rpc.h"

/* Общее кольцо запросов/ответов kernel <-> drm-kms в одном shm-сегменте
 * (8.3.6). Страница разделяется между ядром (identity-карта физического
 * адреса) и процессом драйвера (proc_user_map_shared). Слоты перебираются
 * драйвером по приоритету; ответ пишется в тот же слот. */

#define DRM_RING_MAGIC     0x44524E47u /* "DRNG" */
#define DRM_RING_VERSION   1u
#define DRM_RING_SLOTS     4u
#define DRM_RING_REQ_MAX   128u
#define DRM_RING_RESP_MAX  512u
#define DRM_RING_BYTES     4096u

#define DRM_RING_FREE       0u
#define DRM_RING_REQUEST    1u
#define DRM_RING_PROCESSING 2u
#define DRM_RING_DONE       3u

typedef struct drm_ring_slot {
    volatile uint32_t state;
    uint32_t seq;
    uint32_t op;
    uint32_t priority;
    uint32_t pid;
    uint32_t args[DRM_RPC_MAX_ARGS];
    uint32_t req_len;
    uint32_t resp_len;
    int32_t status;
    uint8_t req[DRM_RING_REQ_MAX];
    uint8_t resp[DRM_RING_RESP_MAX];
} drm_ring_slot_t;

typedef struct drm_ring {
    uint32_t magic;
    uint32_t version;
    uint32_t slots;
    uint32_t reserved;
    volatile uint32_t attached;
    volatile uint32_t processed_high;
    volatile uint32_t processed_normal;
    volatile uint32_t dropped;
    drm_ring_slot_t slot[DRM_RING_SLOTS];
} drm_ring_t;

/* Кольцо обязано помещаться в одну страницу (один shm-сегмент, без
 * требования физической непрерывности страниц). */
typedef char drm_ring_size_check[(sizeof(drm_ring_t) <= DRM_RING_BYTES) ? 1 : -1];

#endif /* KERNEL_DRM_RING_H */
