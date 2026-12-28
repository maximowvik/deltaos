#ifndef METEORIT_VULKAN_H
#define METEORIT_VULKAN_H

#include <stdint.h>

#include "meteorit/delta_compute.h"
#include "meteorit_venus.h"

/* libmeteorit-vulkan — клиентский Vulkan-задел Meteorit (пункт 5.6).
 *
 * Каркас met_vk_*: device/queue/buffer/submit/fence отображаются на
 * DeltaMemObject, cmd_queue и delta_fence_slot. Бэкенды:
 *   MET_VK_BACKEND_SOFTWARE — программный CPU-бэкенд (№1);
 *   MET_VK_BACKEND_VENUS    — venus-контекст virtio-gpu (L2.2), если хост
 *                             предлагает capset VENUS; иначе fallback
 *                             на software.
 * Реализованы кодек Venus-потока, blob/syncobj, минимальный ICD и WSI
 * surface/swapchain через callback; SPIR-V-интерпретатор, полный Vulkan-loader
 * и прямая интеграция WSI с meteoritd — следующие шаги. */

#define MET_VK_API_VERSION 1u

#define MET_VK_BACKEND_SOFTWARE 1u
#define MET_VK_BACKEND_VENUS    2u

#define MET_VK_SUCCESS                        0
#define MET_VK_ERROR_INITIALIZATION_FAILED   -1
#define MET_VK_ERROR_INVALID_DEVICE          -2
#define MET_VK_ERROR_INVALID_ARGUMENT        -3
#define MET_VK_ERROR_OUT_OF_DEVICE_MEMORY    -4
#define MET_VK_ERROR_BUSY                    -5
#define MET_VK_ERROR_STALE_GENERATION        -6

#define MET_VK_MAX_SYNCOBJS 8u
#define MET_VK_MAX_TRACKED_BUFFERS 16u

typedef struct met_vk_syncobj {
    int used;
    uint32_t id;
    uint32_t value;
} met_vk_syncobj_t;

/* L2.5: соответствие клиентского DeltaMemObject id -> fb/resource id
 * драйвера virtio-gpu (для трансляции аргументов VKR1-потока). */
typedef struct met_vk_buffer_ref {
    uint32_t mem_id;
    uint32_t rpc_id;
    uint32_t venus_res_id;
} met_vk_buffer_ref_t;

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
    uint32_t venus_features;
    uint32_t venus_blob;
    uint8_t *venus_stream;
    uint32_t venus_stream_len;
    uint32_t venus_submits;
    uint32_t venus_dropped;
    uint32_t venus_last_fence;
    uint32_t venus_presents;
    met_vk_buffer_ref_t bufrefs[MET_VK_MAX_TRACKED_BUFFERS];
    met_vk_syncobj_t syncobjs[MET_VK_MAX_SYNCOBJS];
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
    /* L2.2 Venus: id ресурса virtio-gpu (для потока команд) и RPC-дескриптор
     * драйвера (для WRITE/DESTROY/MAP). 0 на software-бэкенде. */
    uint32_t venus_res_id;
    uint32_t rpc_id;
} met_vk_buffer_t;

typedef int (*met_vk_present_fn)(void *user, const void *pixels,
                                 uint32_t width, uint32_t height,
                                 uint32_t pitch, uint32_t frame);

typedef struct met_vk_surface {
    void *native;
    met_vk_present_fn present_fn;
    void *present_user;
    uint32_t width;
    uint32_t height;
    int initialized;
} met_vk_surface_t;

#define MET_VK_MAX_SWAPCHAIN_IMAGES 3u

typedef struct met_vk_swapchain {
    met_vk_surface_t *surface;
    met_vk_device_t *device;
    uint32_t width;
    uint32_t height;
    uint32_t format;
    uint32_t image_count;
    uint32_t image_index;
    uint32_t frame;
    met_vk_buffer_t images[MET_VK_MAX_SWAPCHAIN_IMAGES];
    void *image_pixels[MET_VK_MAX_SWAPCHAIN_IMAGES];
    int initialized;
} met_vk_swapchain_t;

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

/* --- L2.2: закодированный Venus-поток (vkr) ------------------------------- */
int met_vk_venus_reset(met_vk_device_t *vk);
int met_vk_venus_emit(met_vk_device_t *vk, uint32_t opcode, uint32_t flags,
                      const uint32_t *args, uint32_t argc);
int met_vk_venus_emit_fill(met_vk_device_t *vk, uint32_t mem_id,
                           uint32_t offset, uint32_t bytes, uint32_t color);
int met_vk_venus_emit_copy(met_vk_device_t *vk, uint32_t dst_mem,
                           uint32_t dst_off, uint32_t src_mem,
                           uint32_t src_off, uint32_t bytes);
int met_vk_venus_emit_dispatch(met_vk_device_t *vk, uint32_t mem_id,
                               uint32_t gx, uint32_t gy, uint32_t gz);
/* L2.5: показать буфер (scanout через драйвер virtio-gpu). */
int met_vk_venus_emit_present(met_vk_device_t *vk, uint32_t mem_id,
                              uint32_t width, uint32_t height);
int met_vk_venus_exec(met_vk_device_t *vk, uint32_t flags, uint32_t fence_id,
                      uint32_t *fence_out);

/* --- L2.2: syncobj (timeline) -------------------------------------------- */
int met_vk_syncobj_create(met_vk_device_t *vk, uint32_t *id_out);
int met_vk_syncobj_destroy(met_vk_device_t *vk, uint32_t id);
int met_vk_syncobj_signal(met_vk_device_t *vk, uint32_t id, uint32_t value);
int met_vk_syncobj_wait(met_vk_device_t *vk, uint32_t id, uint32_t value,
                        uint32_t timeout_ms);

/* --- L2.2: WSI surface/swapchain ----------------------------------------- */
int met_vk_surface_create(met_vk_surface_t *surface, uint32_t width,
                          uint32_t height, met_vk_present_fn present_fn,
                          void *user);
void met_vk_surface_destroy(met_vk_surface_t *surface);
int met_vk_swapchain_create(met_vk_device_t *vk, met_vk_swapchain_t *sc,
                            met_vk_surface_t *surface, uint32_t images,
                            uint32_t format);
void met_vk_swapchain_destroy(met_vk_device_t *vk, met_vk_swapchain_t *sc);
int met_vk_swapchain_acquire_next_image(met_vk_swapchain_t *sc,
                                        uint32_t *index_out);
int met_vk_swapchain_present(met_vk_device_t *vk, met_vk_swapchain_t *sc,
                             uint32_t index);

/* --- L2.2: минимальный Vulkan ICD/loader слой ---------------------------- */
#define MET_VK_ICD_SUCCESS 0
#define MET_VK_ICD_ERROR_INIT -1
#define MET_VK_ICD_ERROR_ARG -2
int met_vk_icd_create_instance(uint32_t api_version, uint32_t *instance_out);
int met_vk_icd_destroy_instance(uint32_t instance);
int met_vk_icd_enumerate_physical_devices(uint32_t instance, uint32_t *count,
                                          uint32_t *ids);
int met_vk_icd_create_device(uint32_t physical_device, uint32_t backend,
                             int32_t owner_pid, met_vk_device_t **out);
void met_vk_icd_destroy_device(met_vk_device_t *dev);
void *met_vk_icd_get_proc_addr(uint32_t instance, const char *name);

#endif /* METEORIT_VULKAN_H */
