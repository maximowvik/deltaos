/* system/meteorit-vulkan/src/meteorit_vulkan.c — libmeteorit-vulkan (5.6/L2.2). */
#include "../include/meteorit_vulkan.h"
#include "delta_mem.h"
#include <string.h>

#ifdef DELTA_MEM_HOST_TEST
#include <stdlib.h>
#define METVK_ALLOC(n) malloc(n)
#define METVK_FREE(p) free(p)
#else
#define METVK_ALLOC(n) delta_alloc(n)
#define METVK_FREE(p) delta_free(p)
#endif

/* L2.5: трансляция mem_id клиента в id ресурса драйвера (fb id) для
 * VKR1-потока, исполняемого драйвером. На software-бэкенде возвращает
 * mem_id как есть. */
static uint32_t met_vk_venus_mem(met_vk_device_t *vk, uint32_t mem_id)
{
    uint32_t i;
    if (!vk || vk->backend_active != MET_VK_BACKEND_VENUS)
        return mem_id;
    for (i = 0u; i < MET_VK_MAX_TRACKED_BUFFERS; i++) {
        if (vk->bufrefs[i].mem_id == mem_id && vk->bufrefs[i].rpc_id)
            return vk->bufrefs[i].rpc_id;
    }
    return mem_id;
}

#ifndef DELTA_MEM_HOST_TEST
static void met_vk_venus_track(met_vk_device_t *vk,
                               const met_vk_buffer_t *b)
{
    uint32_t i;
    if (!vk || !b || !b->mem_id)
        return;
    for (i = 0u; i < MET_VK_MAX_TRACKED_BUFFERS; i++) {
        if (vk->bufrefs[i].mem_id == b->mem_id) {
            vk->bufrefs[i].rpc_id = b->rpc_id;
            vk->bufrefs[i].venus_res_id = b->venus_res_id;
            return;
        }
    }
    for (i = 0u; i < MET_VK_MAX_TRACKED_BUFFERS; i++) {
        if (!vk->bufrefs[i].mem_id) {
            vk->bufrefs[i].mem_id = b->mem_id;
            vk->bufrefs[i].rpc_id = b->rpc_id;
            vk->bufrefs[i].venus_res_id = b->venus_res_id;
            return;
        }
    }
}
#endif

static void met_vk_venus_untrack(met_vk_device_t *vk, uint32_t mem_id)
{
    uint32_t i;
    if (!vk || !mem_id)
        return;
    for (i = 0u; i < MET_VK_MAX_TRACKED_BUFFERS; i++) {
        if (vk->bufrefs[i].mem_id == mem_id) {
            memset(&vk->bufrefs[i], 0, sizeof(vk->bufrefs[i]));
            return;
        }
    }
}

#ifndef DELTA_MEM_HOST_TEST
#include "libdelta.h"
#include "kernel/gpu3d_rpc.h"

static int met_vk_find_driver(void);
static int met_vk_rpc(int pid, uint32_t op, const uint32_t args[6],
                      const void *payload, uint32_t plen,
                      gpu3d_rpc_response_t *resp);

static int met_vk_venus_create_blob(uint32_t size, uint32_t shm_id,
                                    uint32_t *rpc_id_out,
                                    uint32_t *res_id_out)
{
    /* args[4] = shm_id: zero-copy backing из shm DeltaMemObject; 0 —
     * драйвер выделит DMA-буфер сам. */
    uint32_t args[6] = { size, GPU3D_BLOB_MEM_GUEST,
                         GPU3D_BLOB_FLAG_USE_MAPPABLE, 0u, shm_id, 0u };
    gpu3d_rpc_response_t resp;
    int pid = met_vk_find_driver();
    if (pid <= 0 ||
        met_vk_rpc(pid, GPU3D_RPC_OP_CREATE_BLOB, args, 0, 0u, &resp) != 0)
        return -1;
    *rpc_id_out = resp.value;
    *res_id_out = resp.len >= 4u ? met_vk_venus_get32(resp.data, 0u) : 0u;
    return 0;
}

static void met_vk_venus_sync_range(met_vk_device_t *vk,
                                    const met_vk_buffer_t *buf,
                                    uint32_t offset, uint32_t bytes)
{
    delta_mem_t obj;
    uint8_t *p;
    uint32_t done = 0u;
    int pid;
    if (!vk || vk->backend_active != MET_VK_BACKEND_VENUS || !buf ||
        !buf->rpc_id || !buf->mem_id || !vk->mem)
        return;
    if (dmem_get(vk->mem, buf->mem_id, &obj) != DMEM_OK || !obj.pixels)
        return;
    /* shm-backed blob: страницы уже общие с драйвером — синхронизация
     * сведена к нулю (zero-copy). */
    if (obj.shm_id)
        return;
    pid = met_vk_find_driver();
    if (pid <= 0)
        return;
    p = (uint8_t *)obj.pixels + offset;
    while (done < bytes) {
        uint32_t chunk = bytes - done;
        uint32_t args[6] = { buf->rpc_id, offset + done, 0u, 0u, 0u, 0u };
        if (chunk > GPU3D_RPC_DATA_MAX)
            chunk = GPU3D_RPC_DATA_MAX;
        if (met_vk_rpc(pid, GPU3D_RPC_OP_WRITE, args, p + done, chunk, 0) != 0)
            break;
        done += chunk;
    }
}

static int met_vk_find_driver(void)
{
    int pid = delta_find_process(GPU3D_RPC_DRIVER_NAME);
    if (pid <= 0)
        pid = delta_find_process(GPU3D_RPC_DRIVER_ALT);
    return pid;
}

static int met_vk_rpc(int pid, uint32_t op, const uint32_t args[6],
                      const void *payload, uint32_t plen,
                      gpu3d_rpc_response_t *resp)
{
    gpu3d_rpc_request_t req;
    gpu3d_rpc_response_t local;
    uint8_t buf[GPU3D_RPC_MSG_MAX];
    uint32_t seq;
    unsigned i;
    int n;

    if (pid <= 0 || plen > GPU3D_RPC_DATA_MAX)
        return -1;
    memset(&req, 0, sizeof(req));
    seq = (uint32_t)delta_uptime_ms();
    if (seq == 0u)
        seq = 1u;
    req.seq = seq;
    req.op = op;
    for (i = 0u; i < 6u; i++)
        req.args[i] = args ? args[i] : 0u;
    req.len = plen;
    if (plen && payload)
        memcpy(req.data, payload, plen);
    if (delta_ipc_send(pid, GPU3D_RPC_REQ_TYPE, &req, sizeof(req)) != 0)
        return -1;
    if (delta_ipc_wait(GPU3D_RPC_RESP_TYPE, 2000) <= 0)
        return -1;
    n = delta_ipc_recv(GPU3D_RPC_RESP_TYPE, buf, sizeof(buf));
    if (n < (int)sizeof(gpu3d_rpc_response_t))
        return -1;
    memcpy(&local, buf, sizeof(local));
    if (local.seq != seq || local.status != 0)
        return -1;
    if (resp)
        *resp = local;
    return 0;
}

static int met_vk_query_driver(gpu3d_info_t *out)
{
    gpu3d_rpc_response_t resp;
    int pid;
    int st;

    if (!out)
        return -1;
    pid = met_vk_find_driver();
    if (pid <= 0)
        return -1;
    st = met_vk_rpc(pid, GPU3D_RPC_OP_INFO, 0, 0, 0u, &resp);
    if (st != 0 || resp.len < sizeof(gpu3d_info_t))
        return -1;
    memcpy(out, resp.data, sizeof(*out));
    return 0;
}
#endif /* !DELTA_MEM_HOST_TEST */

int met_vk_backend_available(uint32_t backend)
{
    if (backend == MET_VK_BACKEND_SOFTWARE)
        return 1;
#ifndef DELTA_MEM_HOST_TEST
    if (backend == MET_VK_BACKEND_VENUS) {
        gpu3d_info_t info;
        if (met_vk_query_driver(&info) == 0)
            return (info.present && info.venus) ? 1 : 0;
    }
#endif
    /* venus/HW недоступен (нет драйвера, capset VENUS или контекста). */
    return 0;
}

int met_vk_create_device_ex(met_vk_device_t *vk, delta_mem_manager_t *mem,
                            int32_t owner_pid, uint32_t backend)
{
    int st;

    if (!vk || (backend != MET_VK_BACKEND_SOFTWARE &&
                backend != MET_VK_BACKEND_VENUS))
        return MET_VK_ERROR_INVALID_ARGUMENT;
    vk->mem = mem;
    vk->api_version = MET_VK_API_VERSION;
    vk->initialized = 0;
    vk->backend_requested = backend;
    vk->backend_active = MET_VK_BACKEND_SOFTWARE;
    vk->venus_capset_id = 0u;
    vk->venus_ctx_id = 0u;
    vk->venus_features = 0u;
    vk->venus_blob = 0u;
    vk->venus_stream = 0;
    vk->venus_stream_len = 0u;
    vk->venus_submits = 0u;
    vk->venus_dropped = 0u;
    vk->venus_last_fence = 0u;
    vk->venus_presents = 0u;
    memset(vk->bufrefs, 0, sizeof(vk->bufrefs));
    memset(vk->syncobjs, 0, sizeof(vk->syncobjs));
    st = met_compute_device_init(&vk->compute, mem, owner_pid);
    if (st != MET_COMPUTE_OK)
        return MET_VK_ERROR_INITIALIZATION_FAILED;
    if (met_compute_queue_init(&vk->queue, &vk->compute) != MET_COMPUTE_OK)
        return MET_VK_ERROR_INITIALIZATION_FAILED;
    vk->venus_stream = (uint8_t *)METVK_ALLOC(MET_VK_VENUS_STREAM_MAX);
    if (!vk->venus_stream)
        return MET_VK_ERROR_INITIALIZATION_FAILED;
#ifndef DELTA_MEM_HOST_TEST
    if (backend == MET_VK_BACKEND_VENUS) {
        gpu3d_info_t info;
        if (met_vk_query_driver(&info) == 0 && info.present && info.venus) {
            vk->backend_active = MET_VK_BACKEND_VENUS;
            vk->venus_capset_id = info.venus_capset_id;
            vk->venus_ctx_id = info.venus_ctx_id;
            vk->venus_features = info.venus_features;
            vk->venus_blob = info.venus_blob;
        }
    }
#endif
    vk->initialized = 1;
    return MET_VK_SUCCESS;
}

int met_vk_create_device(met_vk_device_t *vk, delta_mem_manager_t *mem,
                         int32_t owner_pid)
{
    return met_vk_create_device_ex(vk, mem, owner_pid,
                                   MET_VK_BACKEND_SOFTWARE);
}

int met_vk_device_backend(const met_vk_device_t *vk)
{
    return vk && vk->initialized ? (int)vk->backend_active : 0;
}

void met_vk_destroy_device(met_vk_device_t *vk)
{
    if (!vk)
        return;
    vk->initialized = 0;
    vk->mem = 0;
    vk->backend_requested = 0u;
    vk->backend_active = 0u;
    vk->venus_capset_id = 0u;
    vk->venus_ctx_id = 0u;
    vk->venus_features = 0u;
    vk->venus_blob = 0u;
    vk->venus_stream_len = 0u;
    vk->venus_submits = 0u;
    vk->venus_dropped = 0u;
    vk->venus_last_fence = 0u;
    vk->venus_presents = 0u;
    memset(vk->bufrefs, 0, sizeof(vk->bufrefs));
    memset(vk->syncobjs, 0, sizeof(vk->syncobjs));
    if (vk->venus_stream) {
        METVK_FREE(vk->venus_stream);
        vk->venus_stream = 0;
    }
}

int met_vk_create_buffer(met_vk_device_t *vk,
                         const met_vk_buffer_create_info_t *info,
                         met_vk_buffer_t *out)
{
    met_compute_buffer_t b;
    int st;

    if (!vk || !vk->initialized || !info || !out)
        return MET_VK_ERROR_INVALID_ARGUMENT;
    st = met_compute_buffer_create(&vk->compute, info->width, info->height,
                                   info->format, info->domain_mask,
                                   info->pixels, &b);
    if (st == MET_COMPUTE_OK) {
        out->mem_id = b.mem_id;
        out->width = b.width;
        out->height = b.height;
        out->pitch = b.pitch;
        out->size = b.size;
        out->format = b.format;
        out->venus_res_id = 0u;
        out->rpc_id = 0u;
#ifndef DELTA_MEM_HOST_TEST
        if (vk->backend_active == MET_VK_BACKEND_VENUS) {
            uint32_t shm_id = 0u;
            delta_mem_t obj;
            if (vk->mem && dmem_get(vk->mem, b.mem_id, &obj) == DMEM_OK)
                shm_id = obj.shm_id;
            if (met_vk_venus_create_blob(b.size, shm_id, &out->rpc_id,
                                         &out->venus_res_id) != 0) {
                met_compute_buffer_destroy(&vk->compute, &b);
                return MET_VK_ERROR_OUT_OF_DEVICE_MEMORY;
            }
            met_vk_venus_track(vk, out);
        }
#endif
        return MET_VK_SUCCESS;
    }
    if (st == MET_COMPUTE_ERR_STALE)
        return MET_VK_ERROR_STALE_GENERATION;
    if (st == MET_COMPUTE_ERR_NO_RES)
        return MET_VK_ERROR_OUT_OF_DEVICE_MEMORY;
    return MET_VK_ERROR_INVALID_ARGUMENT;
}

int met_vk_destroy_buffer(met_vk_device_t *vk, met_vk_buffer_t *buf)
{
    met_compute_buffer_t b;
    int st;

    if (!vk || !vk->initialized || !buf || !buf->mem_id)
        return MET_VK_ERROR_INVALID_ARGUMENT;
#ifndef DELTA_MEM_HOST_TEST
    if (vk->backend_active == MET_VK_BACKEND_VENUS && buf->rpc_id) {
        uint32_t args[6] = { buf->rpc_id, 0u, 0u, 0u, 0u, 0u };
        (void)met_vk_rpc(met_vk_find_driver(), GPU3D_RPC_OP_DESTROY,
                         args, 0, 0u, 0);
    }
#endif
    met_vk_venus_untrack(vk, buf->mem_id);
    b.mem_id = buf->mem_id;
    b.width = buf->width;
    b.height = buf->height;
    b.pitch = buf->pitch;
    b.size = buf->size;
    b.format = buf->format;
    b.domain_mask = DMEM_DOMAIN_GPU;
    st = met_compute_buffer_destroy(&vk->compute, &b);
    if (st != MET_COMPUTE_OK)
        return MET_VK_ERROR_INVALID_ARGUMENT;
    buf->mem_id = 0u;
    return MET_VK_SUCCESS;
}

uint32_t met_vk_create_fence(met_vk_device_t *vk)
{
    if (!vk || !vk->initialized)
        return 0u;
    return met_compute_fence_create(&vk->compute);
}

int met_vk_queue_submit(met_vk_device_t *vk,
                        const met_vk_submit_info_t *info, uint32_t *seq_out)
{
    int st;

    if (!vk || !vk->initialized || !info)
        return MET_VK_ERROR_INVALID_ARGUMENT;
    st = met_compute_queue_submit(&vk->queue, info->op, info->mem_id,
                                  info->fence_id, info->arg0, info->arg1,
                                  info->arg2, seq_out);
    if (st == MET_COMPUTE_ERR_STALE)
        return MET_VK_ERROR_STALE_GENERATION;
    if (st == MET_COMPUTE_ERR_BUSY)
        return MET_VK_ERROR_BUSY;
    if (st != MET_COMPUTE_OK)
        return MET_VK_ERROR_INVALID_ARGUMENT;
    return MET_VK_SUCCESS;
}

int met_vk_queue_wait_idle(met_vk_device_t *vk)
{
    int st;

    if (!vk || !vk->initialized)
        return MET_VK_ERROR_INVALID_DEVICE;
    st = met_compute_queue_drain(&vk->queue);
    if (st < 0)
        return st == MET_COMPUTE_ERR_STALE ? MET_VK_ERROR_STALE_GENERATION
                                           : MET_VK_ERROR_INVALID_DEVICE;
    return MET_VK_SUCCESS;
}

int met_vk_wait_fence(met_vk_device_t *vk, uint32_t fence_id,
                      uint32_t *signaled_out)
{
    int st;

    if (!vk || !vk->initialized)
        return MET_VK_ERROR_INVALID_DEVICE;
    st = met_compute_fence_wait(&vk->compute, fence_id, signaled_out);
    if (st == MET_COMPUTE_OK)
        return MET_VK_SUCCESS;
    if (st == MET_COMPUTE_ERR_STALE)
        return MET_VK_ERROR_STALE_GENERATION;
    if (st == MET_COMPUTE_ERR_BUSY)
        return MET_VK_ERROR_BUSY;
    return MET_VK_ERROR_INVALID_ARGUMENT;
}

static int met_vk_buf_ptr(met_vk_device_t *vk, const met_vk_buffer_t *buf,
                          uint32_t offset, uint32_t bytes,
                          delta_mem_t *obj, uint8_t **ptr)
{
    int st;

    if (!vk || !vk->initialized || !vk->mem || !buf || !buf->mem_id ||
        !obj || !ptr)
        return MET_VK_ERROR_INVALID_ARGUMENT;
    st = dmem_check(vk->mem, buf->mem_id, vk->compute.owner_pid, 0u);
    if (st == DMEM_ERR_STALE_GEN)
        return MET_VK_ERROR_STALE_GENERATION;
    if (st != DMEM_OK)
        return MET_VK_ERROR_INVALID_ARGUMENT;
    st = dmem_get(vk->mem, buf->mem_id, obj);
    if (st == DMEM_ERR_STALE_GEN)
        return MET_VK_ERROR_STALE_GENERATION;
    if (st != DMEM_OK || !obj->pixels)
        return MET_VK_ERROR_INVALID_ARGUMENT;
    if (offset > obj->size || bytes > obj->size - offset)
        return MET_VK_ERROR_INVALID_ARGUMENT;
    *ptr = (uint8_t *)obj->pixels + offset;
    return MET_VK_SUCCESS;
}

int met_vk_buffer_fill(met_vk_device_t *vk, const met_vk_buffer_t *buf,
                       uint32_t offset, uint32_t bytes, uint32_t color_argb)
{
    delta_mem_t obj;
    uint8_t *p;
    uint32_t i;
    int st;

    if (vk && vk->initialized &&
        vk->backend_active == 0u)
        return MET_VK_ERROR_INVALID_DEVICE;
    st = met_vk_buf_ptr(vk, buf, offset, bytes, &obj, &p);
    if (st != MET_VK_SUCCESS)
        return st;
    for (i = 0u; i < bytes; i++)
        p[i] = (uint8_t)((color_argb >> ((i & 3u) * 8u)) & 0xFFu);
#ifndef DELTA_MEM_HOST_TEST
    if (vk && vk->backend_active == MET_VK_BACKEND_VENUS)
        met_vk_venus_sync_range(vk, buf, offset, bytes);
#endif
    return MET_VK_SUCCESS;
}

int met_vk_buffer_copy(met_vk_device_t *vk,
                       const met_vk_buffer_t *dst, uint32_t dst_offset,
                       const met_vk_buffer_t *src, uint32_t src_offset,
                       uint32_t bytes)
{
    delta_mem_t dobj, sobj;
    uint8_t *dp, *sp;
    uint32_t i;
    int st;

    if (vk && vk->initialized &&
        vk->backend_active == 0u)
        return MET_VK_ERROR_INVALID_DEVICE;
    st = met_vk_buf_ptr(vk, dst, dst_offset, bytes, &dobj, &dp);
    if (st != MET_VK_SUCCESS)
        return st;
    st = met_vk_buf_ptr(vk, src, src_offset, bytes, &sobj, &sp);
    if (st != MET_VK_SUCCESS)
        return st;
    if (dst->mem_id == src->mem_id && dp > sp && dp < sp + bytes) {
        for (i = bytes; i > 0u; i--)
            dp[i - 1u] = sp[i - 1u];
    } else {
        for (i = 0u; i < bytes; i++)
            dp[i] = sp[i];
    }
#ifndef DELTA_MEM_HOST_TEST
    if (vk && vk->backend_active == MET_VK_BACKEND_VENUS)
        met_vk_venus_sync_range(vk, dst, dst_offset, bytes);
#endif
    return MET_VK_SUCCESS;
}

int met_vk_venus_submit(met_vk_device_t *vk, const void *data, uint32_t len)
{
    if (!vk || !vk->initialized || !data || len == 0u ||
        len > MET_VK_VENUS_STREAM_MAX)
        return MET_VK_ERROR_INVALID_ARGUMENT;
    if (vk->backend_active != MET_VK_BACKEND_VENUS)
        return MET_VK_ERROR_INVALID_DEVICE;
#ifndef DELTA_MEM_HOST_TEST
    {
        uint32_t off = 0u;
        int pid = met_vk_find_driver();
        if (pid <= 0)
            return MET_VK_ERROR_INVALID_DEVICE;
        while (off < len) {
            uint32_t chunk = len - off;
            uint32_t args[6] = { off, len, 0u, 0u, 0u, 0u };
            gpu3d_rpc_response_t resp;
            if (chunk > GPU3D_RPC_DATA_MAX)
                chunk = GPU3D_RPC_DATA_MAX;
            if (met_vk_rpc(pid, GPU3D_RPC_OP_VENUS_SUBMIT, args,
                           (const uint8_t *)data + off, chunk, &resp) != 0)
                return MET_VK_ERROR_BUSY;
            off += chunk;
        }
        vk->venus_submits++;
    }
    return MET_VK_SUCCESS;
#else
    return MET_VK_ERROR_INVALID_DEVICE;
#endif
}

int met_vk_venus_reset(met_vk_device_t *vk)
{
    if (!vk || !vk->initialized || !vk->venus_stream)
        return MET_VK_ERROR_INVALID_ARGUMENT;
    vk->venus_stream_len = 0u;
    return MET_VK_SUCCESS;
}

int met_vk_venus_emit(met_vk_device_t *vk, uint32_t opcode, uint32_t flags,
                      const uint32_t *args, uint32_t argc)
{
    if (!vk || !vk->initialized || !vk->venus_stream)
        return MET_VK_ERROR_INVALID_ARGUMENT;
    if (!met_vk_venus_stream_emit(vk->venus_stream, MET_VK_VENUS_STREAM_MAX,
                                  &vk->venus_stream_len, opcode, flags,
                                  args, argc)) {
        vk->venus_dropped++;
        return MET_VK_ERROR_OUT_OF_DEVICE_MEMORY;
    }
    return MET_VK_SUCCESS;
}

int met_vk_venus_emit_fill(met_vk_device_t *vk, uint32_t mem_id,
                           uint32_t offset, uint32_t bytes, uint32_t color)
{
    uint32_t a[4] = { met_vk_venus_mem(vk, mem_id), offset, bytes, color };
    return met_vk_venus_emit(vk, MET_VK_VENUS_CMD_FILL_BUFFER, 0u, a, 4u);
}

int met_vk_venus_emit_copy(met_vk_device_t *vk, uint32_t dst_mem,
                           uint32_t dst_off, uint32_t src_mem,
                           uint32_t src_off, uint32_t bytes)
{
    uint32_t a[5] = { met_vk_venus_mem(vk, dst_mem), dst_off,
                      met_vk_venus_mem(vk, src_mem), src_off, bytes };
    return met_vk_venus_emit(vk, MET_VK_VENUS_CMD_COPY_BUFFER, 0u, a, 5u);
}

int met_vk_venus_emit_dispatch(met_vk_device_t *vk, uint32_t mem_id,
                               uint32_t gx, uint32_t gy, uint32_t gz)
{
    uint32_t a[4] = { met_vk_venus_mem(vk, mem_id), gx, gy, gz };
    return met_vk_venus_emit(vk, MET_VK_VENUS_CMD_DISPATCH, 0u, a, 4u);
}

int met_vk_venus_emit_present(met_vk_device_t *vk, uint32_t mem_id,
                              uint32_t width, uint32_t height)
{
    uint32_t a[3] = { met_vk_venus_mem(vk, mem_id), width, height };
    return met_vk_venus_emit(vk, MET_VK_VENUS_CMD_PRESENT, 0u, a, 3u);
}

int met_vk_venus_exec(met_vk_device_t *vk, uint32_t flags, uint32_t fence_id,
                      uint32_t *fence_out)
{
    uint32_t len;
    (void)flags;
    if (!vk || !vk->initialized || !vk->venus_stream)
        return MET_VK_ERROR_INVALID_ARGUMENT;
    len = vk->venus_stream_len;
    if (len == 0u)
        return MET_VK_SUCCESS;
    if (vk->backend_active == MET_VK_BACKEND_SOFTWARE) {
        uint32_t off = 0u;
        met_vk_venus_view_t v;
        int rc;
        while ((rc = met_vk_venus_stream_parse(vk->venus_stream, len, &off,
                                               &v)) == 1) {
            if (v.opcode == MET_VK_VENUS_CMD_FILL_BUFFER && v.dwords >= 4u) {
                met_vk_buffer_t b;
                memset(&b, 0, sizeof(b));
                b.mem_id = met_vk_venus_get32(v.payload, 0u);
                rc = met_vk_buffer_fill(vk, &b,
                                        met_vk_venus_get32(v.payload, 4u),
                                        met_vk_venus_get32(v.payload, 8u),
                                        met_vk_venus_get32(v.payload, 12u));
                if (rc != MET_VK_SUCCESS) return rc;
            } else if (v.opcode == MET_VK_VENUS_CMD_COPY_BUFFER &&
                       v.dwords >= 5u) {
                met_vk_buffer_t d, s;
                memset(&d, 0, sizeof(d));
                memset(&s, 0, sizeof(s));
                d.mem_id = met_vk_venus_get32(v.payload, 0u);
                s.mem_id = met_vk_venus_get32(v.payload, 8u);
                rc = met_vk_buffer_copy(vk, &d,
                                        met_vk_venus_get32(v.payload, 4u),
                                        &s, met_vk_venus_get32(v.payload, 12u),
                                        met_vk_venus_get32(v.payload, 16u));
                if (rc != MET_VK_SUCCESS) return rc;
            } else if (v.opcode == MET_VK_VENUS_CMD_DISPATCH &&
                       v.dwords >= 4u) {
                delta_mem_t obj;
                if (dmem_get(vk->mem, met_vk_venus_get32(v.payload, 0u),
                             &obj) != DMEM_OK)
                    return MET_VK_ERROR_INVALID_ARGUMENT;
            } else if (v.opcode == MET_VK_VENUS_CMD_SUBMIT &&
                       v.dwords >= 1u) {
                uint32_t f = met_vk_venus_get32(v.payload, 0u);
                if (f && vk->mem)
                    (void)dmem_fence_signal(vk->mem, f);
            } else if (v.opcode == MET_VK_VENUS_CMD_PRESENT) {
                vk->venus_presents++;
            } else if (v.opcode == MET_VK_VENUS_CMD_NOP ||
                       v.opcode == MET_VK_VENUS_CMD_CREATE_BLOB ||
                       v.opcode == MET_VK_VENUS_CMD_SET_DEVICE_MEMORY) {
                /* no-op для программного исполнения */
            } else {
                return MET_VK_ERROR_INVALID_ARGUMENT;
            }
        }
        if (rc < 0)
            return MET_VK_ERROR_INVALID_ARGUMENT;
        if (fence_id && vk->mem)
            (void)dmem_fence_signal(vk->mem, fence_id);
        if (fence_id && fence_id > vk->venus_last_fence)
            vk->venus_last_fence = fence_id;
        vk->venus_submits++;
        if (fence_out) *fence_out = fence_id;
        vk->venus_stream_len = 0u;
        return MET_VK_SUCCESS;
    }
    if (vk->backend_active == MET_VK_BACKEND_VENUS) {
#ifndef DELTA_MEM_HOST_TEST
        uint32_t off = 0u;
        int pid = met_vk_find_driver();
        if (pid <= 0) {
            vk->venus_dropped++;
            vk->venus_stream_len = 0u;
            return MET_VK_ERROR_INVALID_DEVICE;
        }
        while (off < len) {
            uint32_t chunk = len - off;
            uint32_t args[6] = { off, len,
                                 fence_id ? GPU3D_VENUS_SUBMIT_FENCE : 0u,
                                 fence_id, 0u, 0u };
            gpu3d_rpc_response_t resp;
            if (chunk > GPU3D_RPC_DATA_MAX)
                chunk = GPU3D_RPC_DATA_MAX;
            if (met_vk_rpc(pid, GPU3D_RPC_OP_VENUS_SUBMIT, args,
                           vk->venus_stream + off, chunk, &resp) != 0) {
                vk->venus_dropped++;
                vk->venus_stream_len = 0u;
                return MET_VK_ERROR_BUSY;
            }
            off += chunk;
            if (off >= len) {
                uint32_t got = resp.value ? resp.value : fence_id;
                if (got > vk->venus_last_fence)
                    vk->venus_last_fence = got;
                if (fence_out)
                    *fence_out = got;
            }
        }
        /* Подсчитать PRESENT для диагностики/статистики. */
        {
            uint32_t poff = 0u;
            met_vk_venus_view_t pv;
            while (met_vk_venus_stream_parse(vk->venus_stream, len, &poff,
                                             &pv) == 1) {
                if (pv.opcode == MET_VK_VENUS_CMD_PRESENT)
                    vk->venus_presents++;
            }
        }
        vk->venus_submits++;
        vk->venus_stream_len = 0u;
        return MET_VK_SUCCESS;
#else
        vk->venus_stream_len = 0u;
        return MET_VK_ERROR_INVALID_DEVICE;
#endif
    }
    vk->venus_stream_len = 0u;
    return MET_VK_ERROR_INVALID_DEVICE;
}

static met_vk_syncobj_t *vk_syncobj_find(met_vk_device_t *vk, uint32_t id)
{
    uint32_t i;
    if (!vk || !id) return 0;
    for (i = 0u; i < MET_VK_MAX_SYNCOBJS; i++)
        if (vk->syncobjs[i].used && vk->syncobjs[i].id == id)
            return &vk->syncobjs[i];
    return 0;
}

int met_vk_syncobj_create(met_vk_device_t *vk, uint32_t *id_out)
{
    uint32_t i;
    if (!vk || !vk->initialized || !id_out)
        return MET_VK_ERROR_INVALID_ARGUMENT;
    for (i = 0u; i < MET_VK_MAX_SYNCOBJS; i++) {
        if (!vk->syncobjs[i].used) {
            memset(&vk->syncobjs[i], 0, sizeof(vk->syncobjs[i]));
            vk->syncobjs[i].used = 1;
            vk->syncobjs[i].id = i + 1u;
            *id_out = vk->syncobjs[i].id;
#ifndef DELTA_MEM_HOST_TEST
            if (vk->backend_active == MET_VK_BACKEND_VENUS) {
                uint32_t args[6] = { *id_out, GPU3D_SYNCOBJ_CREATE, 0u, 0u,
                                     0u, 0u };
                gpu3d_rpc_response_t resp;
                (void)met_vk_rpc(met_vk_find_driver(),
                                 GPU3D_RPC_OP_SYNCOBJ, args, 0, 0u, &resp);
            }
#endif
            return MET_VK_SUCCESS;
        }
    }
    return MET_VK_ERROR_OUT_OF_DEVICE_MEMORY;
}

int met_vk_syncobj_destroy(met_vk_device_t *vk, uint32_t id)
{
    met_vk_syncobj_t *s = vk_syncobj_find(vk, id);
    if (!s) return MET_VK_ERROR_INVALID_ARGUMENT;
#ifndef DELTA_MEM_HOST_TEST
    if (vk->backend_active == MET_VK_BACKEND_VENUS) {
        uint32_t args[6] = { id, GPU3D_SYNCOBJ_DESTROY, 0u, 0u, 0u, 0u };
        gpu3d_rpc_response_t resp;
        (void)met_vk_rpc(met_vk_find_driver(), GPU3D_RPC_OP_SYNCOBJ,
                         args, 0, 0u, &resp);
    }
#endif
    s->used = 0;
    return MET_VK_SUCCESS;
}

int met_vk_syncobj_signal(met_vk_device_t *vk, uint32_t id, uint32_t value)
{
    met_vk_syncobj_t *s = vk_syncobj_find(vk, id);
    if (!s) return MET_VK_ERROR_INVALID_ARGUMENT;
    if (value > s->value) s->value = value;
#ifndef DELTA_MEM_HOST_TEST
    if (vk->backend_active == MET_VK_BACKEND_VENUS) {
        uint32_t args[6] = { id, GPU3D_SYNCOBJ_SIGNAL, value, 0u, 0u, 0u };
        gpu3d_rpc_response_t resp;
        (void)met_vk_rpc(met_vk_find_driver(), GPU3D_RPC_OP_SYNCOBJ,
                         args, 0, 0u, &resp);
    }
#endif
    return MET_VK_SUCCESS;
}

int met_vk_syncobj_wait(met_vk_device_t *vk, uint32_t id, uint32_t value,
                        uint32_t timeout_ms)
{
    met_vk_syncobj_t *s = vk_syncobj_find(vk, id);
    if (!s) return MET_VK_ERROR_INVALID_ARGUMENT;
#ifndef DELTA_MEM_HOST_TEST
    if (vk->backend_active == MET_VK_BACKEND_VENUS) {
        uint32_t args[6] = { id, GPU3D_SYNCOBJ_WAIT, value, timeout_ms, 0u, 0u };
        gpu3d_rpc_response_t resp;
        if (met_vk_rpc(met_vk_find_driver(), GPU3D_RPC_OP_SYNCOBJ,
                       args, 0, 0u, &resp) != 0)
            return MET_VK_ERROR_BUSY;
        if (resp.value > s->value) s->value = resp.value;
        return MET_VK_SUCCESS;
    }
#endif
    if (s->value >= value)
        return MET_VK_SUCCESS;
    (void)timeout_ms;
    return MET_VK_ERROR_BUSY;
}

int met_vk_surface_create(met_vk_surface_t *surface, uint32_t width,
                          uint32_t height, met_vk_present_fn present_fn,
                          void *user)
{
    if (!surface || !width || !height)
        return MET_VK_ERROR_INVALID_ARGUMENT;
    memset(surface, 0, sizeof(*surface));
    surface->width = width;
    surface->height = height;
    surface->present_fn = present_fn;
    surface->present_user = user;
    surface->initialized = 1;
    return MET_VK_SUCCESS;
}

void met_vk_surface_destroy(met_vk_surface_t *surface)
{
    if (!surface) return;
    memset(surface, 0, sizeof(*surface));
}

static void vk_swapchain_cleanup(met_vk_device_t *vk, met_vk_swapchain_t *sc)
{
    uint32_t i;
    if (!sc) return;
    for (i = 0u; i < sc->image_count && i < MET_VK_MAX_SWAPCHAIN_IMAGES; i++) {
        if (sc->images[i].mem_id && vk)
            (void)met_vk_destroy_buffer(vk, &sc->images[i]);
        if (sc->image_pixels[i]) {
            METVK_FREE(sc->image_pixels[i]);
            sc->image_pixels[i] = 0;
        }
    }
}

int met_vk_swapchain_create(met_vk_device_t *vk, met_vk_swapchain_t *sc,
                            met_vk_surface_t *surface, uint32_t images,
                            uint32_t format)
{
    uint32_t i;
    if (!vk || !vk->initialized || !sc || !surface ||
        !surface->initialized || images == 0u ||
        images > MET_VK_MAX_SWAPCHAIN_IMAGES)
        return MET_VK_ERROR_INVALID_ARGUMENT;
    memset(sc, 0, sizeof(*sc));
    sc->surface = surface;
    sc->device = vk;
    sc->width = surface->width;
    sc->height = surface->height;
    sc->format = format ? format : DMEM_FMT_RGB;
    sc->image_count = images;
    for (i = 0u; i < images; i++) {
        met_vk_buffer_create_info_t info;
        uint32_t bytes = sc->width * sc->height * 4u;
        void *pix = METVK_ALLOC(bytes);
        if (!pix) {
            vk_swapchain_cleanup(vk, sc);
            return MET_VK_ERROR_OUT_OF_DEVICE_MEMORY;
        }
        memset(pix, 0, bytes);
        memset(&info, 0, sizeof(info));
        info.width = sc->width;
        info.height = sc->height;
        info.format = sc->format;
        info.domain_mask = DMEM_DOMAIN_CPU | DMEM_DOMAIN_GPU;
        info.pixels = pix;
        if (met_vk_create_buffer(vk, &info, &sc->images[i]) !=
            MET_VK_SUCCESS) {
            METVK_FREE(pix);
            vk_swapchain_cleanup(vk, sc);
            return MET_VK_ERROR_OUT_OF_DEVICE_MEMORY;
        }
        sc->image_pixels[i] = pix;
    }
    sc->initialized = 1;
    return MET_VK_SUCCESS;
}

void met_vk_swapchain_destroy(met_vk_device_t *vk, met_vk_swapchain_t *sc)
{
    if (!sc) return;
    vk_swapchain_cleanup(vk, sc);
    memset(sc, 0, sizeof(*sc));
}

int met_vk_swapchain_acquire_next_image(met_vk_swapchain_t *sc,
                                        uint32_t *index_out)
{
    if (!sc || !sc->initialized || !index_out)
        return MET_VK_ERROR_INVALID_ARGUMENT;
    *index_out = sc->image_index;
    return MET_VK_SUCCESS;
}

int met_vk_swapchain_present(met_vk_device_t *vk, met_vk_swapchain_t *sc,
                             uint32_t index)
{
    void *pix = 0;
    uint32_t pitch = 0u;
    met_vk_buffer_t *b;
    if (!vk || !vk->initialized || !sc || !sc->initialized ||
        index >= sc->image_count)
        return MET_VK_ERROR_INVALID_ARGUMENT;
    b = &sc->images[index];
    pitch = b->pitch;
#ifndef DELTA_MEM_HOST_TEST
    if (vk->mem) {
        delta_mem_t obj;
        if (dmem_get(vk->mem, b->mem_id, &obj) == DMEM_OK &&
            obj.pixels) {
            pix = obj.pixels;
            pitch = obj.pitch;
        }
    }
#endif
    if (!pix)
        pix = sc->image_pixels[index];
    if (sc->surface->present_fn) {
        int rc = sc->surface->present_fn(sc->surface->present_user, pix,
                                         sc->width, sc->height, pitch,
                                         sc->frame);
        if (rc != 0)
            return MET_VK_ERROR_BUSY;
    }
#ifndef DELTA_MEM_HOST_TEST
    if (vk->backend_active == MET_VK_BACKEND_VENUS && b->rpc_id) {
        (void)met_vk_venus_reset(vk);
        if (met_vk_venus_emit_present(vk, b->mem_id, sc->width,
                                      sc->height) == MET_VK_SUCCESS)
            (void)met_vk_venus_exec(vk, 0u, 0u, 0);
    }
#endif
    sc->frame++;
    sc->image_index = (index + 1u) % sc->image_count;
    return MET_VK_SUCCESS;
}

int met_vk_icd_create_instance(uint32_t api_version, uint32_t *instance_out)
{
    static uint32_t next_instance = 1u;
    if (!instance_out || api_version == 0u)
        return MET_VK_ICD_ERROR_ARG;
    *instance_out = next_instance++;
    return MET_VK_ICD_SUCCESS;
}

int met_vk_icd_destroy_instance(uint32_t instance)
{
    return instance ? MET_VK_ICD_SUCCESS : MET_VK_ICD_ERROR_ARG;
}

int met_vk_icd_enumerate_physical_devices(uint32_t instance, uint32_t *count,
                                          uint32_t *ids)
{
    if (!instance || !count)
        return MET_VK_ICD_ERROR_ARG;
    if (*count == 0u) {
        *count = 1u;
        return MET_VK_ICD_SUCCESS;
    }
    if (!ids || *count < 1u)
        return MET_VK_ICD_ERROR_ARG;
    ids[0] = 0u;
    *count = 1u;
    return MET_VK_ICD_SUCCESS;
}

int met_vk_icd_create_device(uint32_t physical_device, uint32_t backend,
                             int32_t owner_pid, met_vk_device_t **out)
{
    static delta_mem_manager_t icd_mem;
    static int icd_mem_ready;
    met_vk_device_t *dev;
    int st;
    if (physical_device != 0u || !out ||
        (backend != MET_VK_BACKEND_SOFTWARE &&
         backend != MET_VK_BACKEND_VENUS))
        return MET_VK_ICD_ERROR_ARG;
    if (!icd_mem_ready) {
        dmem_manager_init(&icd_mem);
        icd_mem_ready = 1;
    }
    dev = (met_vk_device_t *)METVK_ALLOC(sizeof(*dev));
    if (!dev)
        return MET_VK_ICD_ERROR_INIT;
    memset(dev, 0, sizeof(*dev));
    st = met_vk_create_device_ex(dev, &icd_mem, owner_pid, backend);
    if (st != MET_VK_SUCCESS) {
        METVK_FREE(dev);
        return MET_VK_ICD_ERROR_INIT;
    }
    *out = dev;
    return MET_VK_ICD_SUCCESS;
}

void met_vk_icd_destroy_device(met_vk_device_t *dev)
{
    if (!dev) return;
    met_vk_destroy_device(dev);
    METVK_FREE(dev);
}

static int vk_name_eq(const char *a, const char *b)
{
    if (!a || !b) return 0;
    while (*a && *b && *a == *b) { a++; b++; }
    return *a == '\0' && *b == '\0';
}

void *met_vk_icd_get_proc_addr(uint32_t instance, const char *name)
{
    (void)instance;
    if (vk_name_eq(name, "met_vk_icd_create_instance"))
        return (void *)(uintptr_t)&met_vk_icd_create_instance;
    if (vk_name_eq(name, "met_vk_icd_destroy_instance"))
        return (void *)(uintptr_t)&met_vk_icd_destroy_instance;
    if (vk_name_eq(name, "met_vk_icd_enumerate_physical_devices"))
        return (void *)(uintptr_t)&met_vk_icd_enumerate_physical_devices;
    if (vk_name_eq(name, "met_vk_icd_create_device"))
        return (void *)(uintptr_t)&met_vk_icd_create_device;
    if (vk_name_eq(name, "met_vk_icd_destroy_device"))
        return (void *)(uintptr_t)&met_vk_icd_destroy_device;
    return 0;
}
