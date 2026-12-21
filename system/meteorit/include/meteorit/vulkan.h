#ifndef DELTA_VULKAN_STUB_H
#define DELTA_VULKAN_STUB_H

#include <stdint.h>

#include "meteorit/delta_compute.h"

/* Каркас Vulkan-задела Meteorit (этап 7, 7.1.3).
 * Не претендует на полный Vulkan API: device/queue/buffer/submit/fence
 * отображаются на DeltaMemObject, cmd_queue и delta_fence_slot. */

#define MET_VK_API_VERSION 1u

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

#endif /* DELTA_VULKAN_STUB_H */
