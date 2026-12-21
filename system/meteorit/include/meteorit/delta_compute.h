#ifndef DELTA_COMPUTE_H
#define DELTA_COMPUTE_H

#include <stdint.h>

#include "delta_mem.h"

/* DeltaCompute — общий compute-слой поверх DeltaMemObject (этап 7, 7.1.3).
 * Очередь команд и fence используют delta_mem_manager_t; каркасы Vulkan и
 * OpenCL (meteorit/vulkan.h, meteorit/opencl.h) являются тонкими обёртками. */

#define MET_COMPUTE_OP_DISPATCH 1u
#define MET_COMPUTE_OP_COPY     2u
#define MET_COMPUTE_OP_FILL     3u

#define MET_COMPUTE_OK           0
#define MET_COMPUTE_ERR_INVALID  -1
#define MET_COMPUTE_ERR_NO_RES   -2
#define MET_COMPUTE_ERR_BUSY     -3
#define MET_COMPUTE_ERR_STALE    -4
#define MET_COMPUTE_ERR_DENIED   -5

typedef struct met_compute_device {
    delta_mem_manager_t *mem;
    int32_t owner_pid;
    uint32_t generation;
    uint32_t submits;
    uint32_t completed;
    uint32_t last_seq;
    uint32_t last_mem_id;
    uint32_t last_fence_id;
} met_compute_device_t;

typedef struct met_compute_buffer {
    uint32_t mem_id;
    uint32_t width;
    uint32_t height;
    uint32_t pitch;
    uint32_t size;
    uint32_t format;
    uint32_t domain_mask;
} met_compute_buffer_t;

typedef struct met_compute_queue {
    met_compute_device_t *device;
    cmd_queue_t *queue;
} met_compute_queue_t;

int met_compute_device_init(met_compute_device_t *dev,
                            delta_mem_manager_t *mem, int32_t owner_pid);
int met_compute_buffer_create(met_compute_device_t *dev,
                              uint32_t width, uint32_t height,
                              uint32_t format, uint32_t domain_mask,
                              void *pixels, met_compute_buffer_t *out);
int met_compute_buffer_destroy(met_compute_device_t *dev,
                               met_compute_buffer_t *buf);
int met_compute_queue_init(met_compute_queue_t *q, met_compute_device_t *dev);
int met_compute_queue_submit(met_compute_queue_t *q, uint32_t op,
                             uint32_t mem_id, uint32_t fence_id,
                             uint32_t arg0, uint32_t arg1, uint32_t arg2,
                             uint32_t *seq_out);
int met_compute_queue_drain(met_compute_queue_t *q);
uint32_t met_compute_fence_create(met_compute_device_t *dev);
int met_compute_fence_wait(met_compute_device_t *dev, uint32_t fence_id,
                           uint32_t *signaled_out);

#endif /* DELTA_COMPUTE_H */
