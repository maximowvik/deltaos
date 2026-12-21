#ifndef DELTA_OPENCL_STUB_H
#define DELTA_OPENCL_STUB_H

#include <stdint.h>

#include "meteorit/delta_compute.h"

/* Каркас OpenCL-задела Meteorit (этап 7, 7.1.3).
 * Context/queue/mem/enqueue-ndrange/fence отображаются на DeltaMemObject. */

#define MET_CL_SUCCESS        0
#define MET_CL_ERR_INVALID   -1
#define MET_CL_ERR_NO_RES    -2
#define MET_CL_ERR_BUSY      -3
#define MET_CL_ERR_STALE     -4

typedef struct met_cl_context {
    delta_mem_manager_t *mem;
    met_compute_device_t compute;
    met_compute_queue_t queue;
    int initialized;
} met_cl_context_t;

typedef struct met_cl_mem {
    uint32_t mem_id;
    uint32_t width;
    uint32_t height;
    uint32_t pitch;
    uint32_t size;
    uint32_t format;
} met_cl_mem_t;

int met_cl_create_context(met_cl_context_t *ctx, delta_mem_manager_t *mem,
                          int32_t owner_pid);
void met_cl_release_context(met_cl_context_t *ctx);
int met_cl_create_buffer(met_cl_context_t *ctx, uint32_t width,
                         uint32_t height, uint32_t format,
                         uint32_t domain_mask, void *pixels,
                         met_cl_mem_t *out);
int met_cl_release_buffer(met_cl_context_t *ctx, met_cl_mem_t *buf);
int met_cl_enqueue_ndrange(met_cl_context_t *ctx, uint32_t mem_id,
                           uint32_t fence_id, uint32_t work_x,
                           uint32_t work_y, uint32_t work_z,
                           uint32_t *seq_out);
int met_cl_finish(met_cl_context_t *ctx);
int met_cl_wait_fence(met_cl_context_t *ctx, uint32_t fence_id,
                      uint32_t *signaled_out);

#endif /* DELTA_OPENCL_STUB_H */
