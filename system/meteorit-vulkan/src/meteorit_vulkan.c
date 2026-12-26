/* system/meteorit-vulkan/src/meteorit_vulkan.c — libmeteorit-vulkan (5.6). */
#include "../include/meteorit_vulkan.h"
#include "delta_mem.h"

int met_vk_backend_available(uint32_t backend)
{
    if (backend == MET_VK_BACKEND_SOFTWARE)
        return 1;
    /* Транспорт venus/HW ещё не реализован. */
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
    st = met_compute_device_init(&vk->compute, mem, owner_pid);
    if (st != MET_COMPUTE_OK)
        return MET_VK_ERROR_INITIALIZATION_FAILED;
    if (met_compute_queue_init(&vk->queue, &vk->compute) != MET_COMPUTE_OK)
        return MET_VK_ERROR_INITIALIZATION_FAILED;
    if (backend == MET_VK_BACKEND_VENUS && met_vk_backend_available(backend))
        vk->backend_active = MET_VK_BACKEND_VENUS;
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
        vk->backend_active != MET_VK_BACKEND_SOFTWARE)
        return MET_VK_ERROR_INVALID_DEVICE;
    st = met_vk_buf_ptr(vk, buf, offset, bytes, &obj, &p);
    if (st != MET_VK_SUCCESS)
        return st;
    for (i = 0u; i < bytes; i++)
        p[i] = (uint8_t)((color_argb >> ((i & 3u) * 8u)) & 0xFFu);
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
        vk->backend_active != MET_VK_BACKEND_SOFTWARE)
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
    return MET_VK_SUCCESS;
}
