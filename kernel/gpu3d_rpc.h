#ifndef DELTA_GPU3D_RPC_H
#define DELTA_GPU3D_RPC_H

#include <stdint.h>

/* kernel/gpu3d_rpc.h — RPC между клиентской libGL (DGL/meteoritGL) и
 * драйвером virtio-gpu: создание 3D-ресурса под scanout, передача пикселей,
 * отправка virgl command stream и привязка ресурса к scanout.
 *
 * Запрос/ответ передаются через почтовые ящики IPC (kernel/ipc). Один
 * запрос целиком помещается в IPC_MSG_MAX=512 байт (заголовок 40 + данные
 * до 472 байт), ответ — 80 байт. */

#define GPU3D_RPC_REQ_TYPE    0x47330001u
#define GPU3D_RPC_RESP_TYPE   0x47330002u
#define GPU3D_RPC_DRIVER_NAME "virtio-gpu.drv"
#define GPU3D_RPC_DRIVER_ALT  "virtio-gpu"

#define GPU3D_RPC_MSG_MAX        512u
#define GPU3D_RPC_DATA_MAX       (GPU3D_RPC_MSG_MAX - 40u)
#define GPU3D_RPC_RESP_DATA_MAX  64u

#define GPU3D_RPC_OP_INFO        1u /* () -> gpu3d_info_t */
#define GPU3D_RPC_OP_CREATE      2u /* (w, h, format, bind) -> resource id */
#define GPU3D_RPC_OP_DESTROY     3u /* (res) -> 0 */
#define GPU3D_RPC_OP_WRITE       4u /* (res, offset) + data */
#define GPU3D_RPC_OP_TRANSFER    5u /* (res, dir) -> 0; 1=to_host, 0=from_host */
#define GPU3D_RPC_OP_SUBMIT      6u /* (ctx) + stream; ctx 0=virgl, 1=venus */
#define GPU3D_RPC_OP_FLUSH       7u /* (res) -> 0; transfer+flush scanout */
#define GPU3D_RPC_OP_SCANOUT     8u /* (res, w, h) -> 0; SET_SCANOUT */

/* L2.2 Venus: blob-ресурсы с UUID, привязка к контексту, чанкованный
 * execbuffer и syncobj. */
#define GPU3D_RPC_OP_CREATE_BLOB 9u  /* (size, blob_mem, blob_flags, flags[, shm_id])
                                      * -> value=fb id, data: res_id + uuid */
#define GPU3D_RPC_OP_ASSIGN_UUID 10u /* (res) -> data uuid[16] */
#define GPU3D_RPC_OP_MAP_BLOB    11u /* (res, offset, size) -> value=map_off */
#define GPU3D_RPC_OP_UNMAP_BLOB  12u /* (res) -> 0 */
#define GPU3D_RPC_OP_CTX_ATTACH  13u /* (res, ctx) -> 0 */
#define GPU3D_RPC_OP_CTX_DETACH  14u /* (res, ctx) -> 0 */
#define GPU3D_RPC_OP_VENUS_SUBMIT 15u /* (offset, total, flags, fence) + chunk */
#define GPU3D_RPC_OP_SYNCOBJ     16u /* (sync, op, value, timeout) -> value */

/* L2.5: zero-copy GPU buffers через shm клиента.
 * CREATE_SHM(args: shm_id, offset, size, width, height, mode) ->
 *   value = fb id, data[0..3] = virtio resource id;
 *   mode: 0 = 2D scanout, 1 = 3D virgl render target, 2 = venus blob.
 * SUBMIT_SHM(args: shm_id, offset, len, ctx, fence) -> value = fence id.
 * FENCE_WAIT(args: fence_id, timeout_ms) -> 0/-1. */
#define GPU3D_RPC_OP_CREATE_SHM  17u
#define GPU3D_RPC_OP_SUBMIT_SHM  18u
#define GPU3D_RPC_OP_FENCE_WAIT  19u

/* L2.3: native SVGA3 backend (vboxvideo/VMSVGA) through GPU3D RPC.
 * INFO -> value=svga3_ready, data[0..3]=width,height,format,has_3d.
 * SUBMIT(args[0]=SVGA3D cmd id) + payload dwords.
 * PRESENT_SHM(args: shm_id, offset, width, height, x, y) -> 0/-1:
 *   драйвер копирует кадр из shm клиента в VRAM и отдаёт SVGA3 UPDATE. */
#define GPU3D_RPC_OP_SVGA3_INFO        20u
#define GPU3D_RPC_OP_SVGA3_SUBMIT      21u
#define GPU3D_RPC_OP_SVGA3_SYNC        22u
#define GPU3D_RPC_OP_SVGA3_PRESENT_SHM 23u
#define GPU3D_RPC_OP_SVGA3_CURSOR      24u /* phys_lo, phys_hi, x|y<<16, w|h<<16, hotx|hoty<<16, enable */
#define GPU3D_RPC_OP_SVGA3_PRESENT_RECT 25u /* shm_id, off, x|y<<16, w|h<<16, src_pitch, 0 */

#define GPU3D_SHM_MODE_2D        0u
#define GPU3D_SHM_MODE_3D        1u
#define GPU3D_SHM_MODE_BLOB      2u

#define GPU3D_FMT_B8G8R8A8_UNORM 1u

/* Селектор контекста для GPU3D_RPC_OP_SUBMIT / CTX_ATTACH / DETACH. */
#define GPU3D_CTX_VIRGL          0u
#define GPU3D_CTX_VENUS          1u

/* Значения blob_mem из virtio-gpu (Linux virtgpu_drm.h). */
#define GPU3D_BLOB_MEM_GUEST         1u
#define GPU3D_BLOB_MEM_HOST3D        2u
#define GPU3D_BLOB_MEM_HOST3D_GUEST  3u

/* Флаги blob-ресурса (VIRTGPU_BLOB_FLAG_USE_*). */
#define GPU3D_BLOB_FLAG_USE_MAPPABLE      1u
#define GPU3D_BLOB_FLAG_USE_CROSS_DEVICE  2u
#define GPU3D_BLOB_FLAG_USE_SHAREABLE     4u

/* Флаги GPU3D_RPC_OP_VENUS_SUBMIT (args[2]). */
#define GPU3D_VENUS_SUBMIT_FENCE 1u

/* Операции syncobj (args[1] GPU3D_RPC_OP_SYNCOBJ). */
#define GPU3D_SYNCOBJ_CREATE  0u
#define GPU3D_SYNCOBJ_DESTROY 1u
#define GPU3D_SYNCOBJ_SIGNAL  2u
#define GPU3D_SYNCOBJ_WAIT    3u
#define GPU3D_SYNCOBJ_RESET   4u

/* capset id virtio-gpu (совпадают с virtio_gpu.h). */
#define GPU3D_CAPSET_VIRGL       1u
#define GPU3D_CAPSET_VIRGL2      2u
#define GPU3D_CAPSET_VENUS       4u

/* Привязки virgl (совпадают с virglrenderer.h). */
#define GPU3D_BIND_RENDER_TARGET (1u << 1)
#define GPU3D_BIND_SCANOUT       (1u << 18)

typedef struct gpu3d_info {
    uint32_t present;      /* 1: устройство virtio-gpu инициализировано */
    uint32_t virgl;        /* 1: virgl-контекст готов, submit_3d доступен */
    uint32_t accel3d;      /* 1: GPU_DRIVER_CAP_ACCEL3D */
    uint32_t max_width;
    uint32_t max_height;
    uint32_t capset_id;    /* 1 = VIRGL, 2 = VIRGL2 */
    uint32_t capset_version;
    uint32_t shm;                 /* 1: zero-copy CREATE_SHM/SUBMIT_SHM готовы */
    uint32_t venus;               /* 1: venus-контекст готов (Vulkan-путь) */
    uint32_t venus_capset_id;     /* 4 = VENUS */
    uint32_t venus_capset_version;
    uint32_t venus_ctx_id;        /* id контекста virtio-gpu для submit */
    uint32_t venus_blob;          /* 1: negotiated RESOURCE_BLOB */
    uint32_t venus_features;      /* negotiated guest feature mask */
    uint32_t venus_capset_size;   /* размер capset VENUS */
    uint32_t max_shm_pages;       /* лимит страниц одного shm-ресурса */
} gpu3d_info_t;

typedef struct gpu3d_rpc_request {
    uint32_t seq;
    uint32_t op;
    uint32_t pid;
    uint32_t args[6];
    uint32_t len;
    uint8_t data[GPU3D_RPC_DATA_MAX];
} gpu3d_rpc_request_t;

typedef struct gpu3d_rpc_response {
    uint32_t seq;
    int32_t status;
    uint32_t value;
    uint32_t len;
    uint8_t data[GPU3D_RPC_RESP_DATA_MAX];
} gpu3d_rpc_response_t;

#endif /* DELTA_GPU3D_RPC_H */
