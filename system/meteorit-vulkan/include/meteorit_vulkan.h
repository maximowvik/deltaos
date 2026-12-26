#ifndef METEORIT_VULKAN_H
#define METEORIT_VULKAN_H

#include <stdint.h>

#include "meteorit/delta_compute.h"

/* libmeteorit-vulkan — клиентский Vulkan-задел Meteorit (пункт 5.6).
 *
 * Каркас met_vk_*: device/queue/buffer/submit/fence отображаются на
 * DeltaMemObject, cmd_queue и delta_fence_slot. Бэкенды:
 *   MET_VK_BACKEND_SOFTWARE — программный CPU-бэкенд (№1);
 *   MET_VK_BACKEND_VENUS    — venus-контекст virtio-gpu (L2.2), если хост
 *                             предлагает capset VENUS; иначе fallback
 *                             на software.
 * SPIR-V-интерпретатор, полный venus-протокол ресурсов и WSI поверх
 * meteoritd — следующие шаги. */

#define MET_VK_API_VERSION 1u

#define MET_VK_BACKEND_SOFTWARE 1u
#define MET_VK_BACKEND_VENUS    2u

/* Максимальный размер одного сырого venus-потока в RPC-запросе. */
#define MET_VK_VENUS_STREAM_MAX 472u

#define MET_VK_SUCCESS                        0
#define MET_VK_ERROR_INITIALIZATION_FAILED   -1
#define MET_VK_ERROR_INVALID_DEVICE          -2
#define MET_VK_ERROR_INVALID_ARGUMENT        -3
#define MET_VK_ERROR_OUT_OF_DEVICE_MEMORY    -4
#define MET_VK_ERROR_BUSY                    -5
#define MET_VK_ERROR_STALE_GENERATION        -6

typedef struct met_vk_device {
    delta_mem_manager_t *mem;
    met_compute_device_t compute;
    met_compute_queue_t queue;
    uint32_t api_version;
    int initialized;
    uint32_t backend_requested;
    uint32_t backend_active;
    uint32_t venus_capset_id;
    uint32_t venus_ctx_id;
} met_vk_device_t;

typedef struct met_vk_buffer_create_info {
    uint32_t width;
    uint32_t height;
    uint32_t format;
    uint32_t domain_mask;
    void *pixels;
} met_vk_buffer_create_info_t;

typedef struct met_vk_buffer {
    uint32_t mem_id;
    uint32_t width;
    uint32_t height;
    uint32_t pitch;
    uint32_t size;
    uint32_t format;
} met_vk_buffer_t;

typedef struct met_vk_submit_info {
    uint32_t op;
    uint32_t mem_id;
    uint32_t fence_id;
    uint32_t arg0;
    uint32_t arg1;
    uint32_t arg2;
} met_vk_submit_info_t;

static inline const char *met_vk_backend_name(uint32_t backend)
{
    switch (backend) {
    case MET_VK_BACKEND_SOFTWARE: return "software";
    case MET_VK_BACKEND_VENUS:    return "venus";
    default:                      return "unknown";
    }
}

int met_vk_backend_available(uint32_t backend);
int met_vk_create_device_ex(met_vk_device_t *vk, delta_mem_manager_t *mem,
                            int32_t owner_pid, uint32_t backend);
int met_vk_device_backend(const met_vk_device_t *vk);
int met_vk_create_device(met_vk_device_t *vk, delta_mem_manager_t *mem,
                         int32_t owner_pid);
void met_vk_destroy_device(met_vk_device_t *vk);
int met_vk_create_buffer(met_vk_device_t *vk,
                         const met_vk_buffer_create_info_t *info,
                         met_vk_buffer_t *out);
int met_vk_destroy_buffer(met_vk_device_t *vk, met_vk_buffer_t *buf);
uint32_t met_vk_create_fence(met_vk_device_t *vk);
int met_vk_queue_submit(met_vk_device_t *vk,
                        const met_vk_submit_info_t *info, uint32_t *seq_out);
int met_vk_queue_wait_idle(met_vk_device_t *vk);
int met_vk_wait_fence(met_vk_device_t *vk, uint32_t fence_id,
                      uint32_t *signaled_out);

/* Программный бэкенд: CPU-операции над пиксельным буфером (смещения/байты). */
int met_vk_buffer_fill(met_vk_device_t *vk, const met_vk_buffer_t *buf,
                       uint32_t offset, uint32_t bytes, uint32_t color_argb);
int met_vk_buffer_copy(met_vk_device_t *vk,
                       const met_vk_buffer_t *dst, uint32_t dst_offset,
                       const met_vk_buffer_t *src, uint32_t src_offset,
                       uint32_t bytes);

/* L2.2: отправить сырой venus command stream в venus-контекст virtio-gpu.
 * Доступно только при активном MET_VK_BACKEND_VENUS. */
int met_vk_venus_submit(met_vk_device_t *vk, const void *data, uint32_t len);

#endif /* METEORIT_VULKAN_H */
