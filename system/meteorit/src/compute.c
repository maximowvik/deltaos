/* system/meteorit/src/compute.c — DeltaCompute и каркас OpenCL.
 * Vulkan-задел вынесен в libmeteorit-vulkan (пункт 5.6). */

#include "meteorit/delta_compute.h"
#include "meteorit/opencl.h"

static int met_compute_map(int st)
{
    switch (st) {
    case DMEM_OK:
        return MET_COMPUTE_OK;
    case DMEM_ERR_STALE_GEN:
        return MET_COMPUTE_ERR_STALE;
    case DMEM_ERR_DENIED:
        return MET_COMPUTE_ERR_DENIED;
    case DMEM_ERR_NO_RES:
        return MET_COMPUTE_ERR_NO_RES;
    case DMEM_ERR_BUSY:
        return MET_COMPUTE_ERR_BUSY;
    default:
        return MET_COMPUTE_ERR_INVALID;
    }
}

static int met_compute_op_valid(uint32_t op)
{
    return op == MET_COMPUTE_OP_DISPATCH || op == MET_COMPUTE_OP_COPY ||
           op == MET_COMPUTE_OP_FILL;
}

int met_compute_device_init(met_compute_device_t *dev,
                            delta_mem_manager_t *mem, int32_t owner_pid)
{
    if (!dev || !mem || owner_pid <= 0 || !mem->generation)
        return MET_COMPUTE_ERR_INVALID;
    dev->mem = mem;
    dev->owner_pid = owner_pid;
    dev->generation = dmem_generation(mem);
    dev->submits = 0u;
    dev->completed = 0u;
    dev->last_seq = 0u;
    dev->last_mem_id = 0u;
    dev->last_fence_id = 0u;
    return MET_COMPUTE_OK;
}

int met_compute_buffer_create(met_compute_device_t *dev,
                              uint32_t width, uint32_t height,
                              uint32_t format, uint32_t domain_mask,
                              void *pixels, met_compute_buffer_t *out)
{
    delta_mem_t *obj = 0;
    int st;

    if (!dev || !dev->mem || !out)
        return MET_COMPUTE_ERR_INVALID;
    st = dmem_create(dev->mem, dev->owner_pid, width, height, format,
                     domain_mask, pixels, &obj);
    if (st != DMEM_OK)
        return met_compute_map(st);
    out->mem_id = obj->mem_id;
    out->width = obj->width;
    out->height = obj->height;
    out->pitch = obj->pitch;
    out->size = obj->size;
    out->format = obj->format;
    out->domain_mask = obj->domain_mask;
    return MET_COMPUTE_OK;
}

int met_compute_buffer_destroy(met_compute_device_t *dev,
                               met_compute_buffer_t *buf)
{
    int st;

    if (!dev || !dev->mem || !buf || !buf->mem_id)
        return MET_COMPUTE_ERR_INVALID;
    st = dmem_destroy(dev->mem, buf->mem_id, dev->owner_pid);
    if (st != DMEM_OK)
        return met_compute_map(st);
    buf->mem_id = 0u;
    return MET_COMPUTE_OK;
}

int met_compute_queue_init(met_compute_queue_t *q, met_compute_device_t *dev)
{
    if (!q || !dev || !dev->mem)
        return MET_COMPUTE_ERR_INVALID;
    q->device = dev;
    q->queue = &dev->mem->queue;
    return MET_COMPUTE_OK;
}

static int met_compute_validate_fence(met_compute_device_t *dev,
                                      uint32_t fence_id)
{
    uint32_t gen = 0, signaled = 0;
    int32_t owner = 0;
    int st;

    if (fence_id == 0u)
        return MET_COMPUTE_ERR_INVALID;
    st = dmem_fence_info(dev->mem, fence_id, &signaled, &gen, &owner);
    if (st == DMEM_ERR_STALE_GEN)
        return MET_COMPUTE_ERR_STALE;
    if (st != DMEM_OK || owner != dev->owner_pid)
        return MET_COMPUTE_ERR_INVALID;
    return MET_COMPUTE_OK;
}

int met_compute_queue_submit(met_compute_queue_t *q, uint32_t op,
                             uint32_t mem_id, uint32_t fence_id,
                             uint32_t arg0, uint32_t arg1, uint32_t arg2,
                             uint32_t *seq_out)
{
    met_compute_device_t *dev;
    int st;

    if (!q || !q->device || !q->device->mem || !q->queue)
        return MET_COMPUTE_ERR_INVALID;
    dev = q->device;
    if (!met_compute_op_valid(op) || mem_id == 0u)
        return MET_COMPUTE_ERR_INVALID;
    st = dmem_get(dev->mem, mem_id, 0);
    if (st != DMEM_OK)
        return met_compute_map(st);
    if (dmem_check(dev->mem, mem_id, dev->owner_pid, DMEM_DOMAIN_GPU) !=
        DMEM_OK)
        return MET_COMPUTE_ERR_DENIED;
    st = met_compute_validate_fence(dev, fence_id);
    if (st != MET_COMPUTE_OK)
        return st;
    st = cmdq_submit(dev->mem, op, mem_id, fence_id, arg0, arg1, arg2);
    if (st != DMEM_OK)
        return met_compute_map(st);
    dev->submits++;
    dev->last_seq = dev->mem->queue.submitted;
    dev->last_mem_id = mem_id;
    dev->last_fence_id = fence_id;
    if (seq_out)
        *seq_out = dev->last_seq;
    return MET_COMPUTE_OK;
}

int met_compute_queue_drain(met_compute_queue_t *q)
{
    met_compute_device_t *dev;
    delta_cmd_t cmd;
    int done = 0;

    if (!q || !q->device || !q->device->mem || !q->queue)
        return MET_COMPUTE_ERR_INVALID;
    dev = q->device;
    while (cmdq_pop(q->queue, &cmd) == DMEM_OK) {
        if (cmd.fence_id != 0u) {
            int st = dmem_fence_signal(dev->mem, cmd.fence_id);
            if (st == DMEM_ERR_STALE_GEN)
                return MET_COMPUTE_ERR_STALE;
            if (st != DMEM_OK)
                return met_compute_map(st);
        }
        (void)cmdq_complete(q->queue);
        dev->completed++;
        done++;
    }
    return done;
}

uint32_t met_compute_fence_create(met_compute_device_t *dev)
{
    if (!dev || !dev->mem)
        return 0u;
    return dmem_fence_create(dev->mem, dev->owner_pid);
}

int met_compute_fence_wait(met_compute_device_t *dev, uint32_t fence_id,
                           uint32_t *signaled_out)
{
    uint32_t signaled = 0, gen = 0;
    int32_t owner = 0;
    int st;

    if (!dev || !dev->mem || fence_id == 0u)
        return MET_COMPUTE_ERR_INVALID;
    st = dmem_fence_info(dev->mem, fence_id, &signaled, &gen, &owner);
    if (st == DMEM_ERR_STALE_GEN)
        return MET_COMPUTE_ERR_STALE;
    if (st != DMEM_OK || owner != dev->owner_pid)
        return MET_COMPUTE_ERR_INVALID;
    if (signaled_out)
        *signaled_out = signaled;
    return signaled ? MET_COMPUTE_OK : MET_COMPUTE_ERR_BUSY;
}

/* --- OpenCL skeleton ---------------------------------------------------- */

int met_cl_create_context(met_cl_context_t *ctx, delta_mem_manager_t *mem,
                          int32_t owner_pid)
{
    int st;

    if (!ctx)
        return MET_CL_ERR_INVALID;
    ctx->mem = mem;
    ctx->initialized = 0;
    st = met_compute_device_init(&ctx->compute, mem, owner_pid);
    if (st != MET_COMPUTE_OK)
        return MET_CL_ERR_INVALID;
    if (met_compute_queue_init(&ctx->queue, &ctx->compute) != MET_COMPUTE_OK)
        return MET_CL_ERR_INVALID;
    ctx->initialized = 1;
    return MET_CL_SUCCESS;
}

void met_cl_release_context(met_cl_context_t *ctx)
{
    if (!ctx)
        return;
    ctx->initialized = 0;
    ctx->mem = 0;
}

int met_cl_create_buffer(met_cl_context_t *ctx, uint32_t width,
                         uint32_t height, uint32_t format,
                         uint32_t domain_mask, void *pixels,
                         met_cl_mem_t *out)
{
    met_compute_buffer_t b;
    int st;

    if (!ctx || !ctx->initialized || !out)
        return MET_CL_ERR_INVALID;
    st = met_compute_buffer_create(&ctx->compute, width, height, format,
                                   domain_mask, pixels, &b);
    if (st != MET_COMPUTE_OK)
        return st == MET_COMPUTE_ERR_STALE ? MET_CL_ERR_STALE
                                           : MET_CL_ERR_INVALID;
    out->mem_id = b.mem_id;
    out->width = b.width;
    out->height = b.height;
    out->pitch = b.pitch;
    out->size = b.size;
    out->format = b.format;
    return MET_CL_SUCCESS;
}

int met_cl_release_buffer(met_cl_context_t *ctx, met_cl_mem_t *buf)
{
    met_compute_buffer_t b;
    int st;

    if (!ctx || !ctx->initialized || !buf || !buf->mem_id)
        return MET_CL_ERR_INVALID;
    b.mem_id = buf->mem_id;
    b.width = buf->width;
    b.height = buf->height;
    b.pitch = buf->pitch;
    b.size = buf->size;
    b.format = buf->format;
    b.domain_mask = DMEM_DOMAIN_GPU;
    st = met_compute_buffer_destroy(&ctx->compute, &b);
    if (st != MET_COMPUTE_OK)
        return MET_CL_ERR_INVALID;
    buf->mem_id = 0u;
    return MET_CL_SUCCESS;
}

int met_cl_enqueue_ndrange(met_cl_context_t *ctx, uint32_t mem_id,
                           uint32_t fence_id, uint32_t gx, uint32_t gy,
                           uint32_t gz, uint32_t *seq_out)
{
    int st;

    if (!ctx || !ctx->initialized || gx == 0u || gy == 0u || gz == 0u)
        return MET_CL_ERR_INVALID;
    if (gy == 0u || gz == 0u)
        return MET_CL_ERR_INVALID;
    st = met_compute_queue_submit(&ctx->queue, MET_COMPUTE_OP_DISPATCH,
                                  mem_id, fence_id, gx, gy, gz, seq_out);
    if (st == MET_COMPUTE_ERR_STALE)
        return MET_CL_ERR_STALE;
    if (st != MET_COMPUTE_OK)
        return MET_CL_ERR_INVALID;
    return MET_CL_SUCCESS;
}

int met_cl_finish(met_cl_context_t *ctx)
{
    int st;
    if (!ctx || !ctx->initialized)
        return MET_CL_ERR_INVALID;
    st = met_compute_queue_drain(&ctx->queue);
    if (st < 0)
        return st == MET_COMPUTE_ERR_STALE ? MET_CL_ERR_STALE
                                           : MET_CL_ERR_INVALID;
    return MET_CL_SUCCESS;
}

int met_cl_wait_fence(met_cl_context_t *ctx, uint32_t fence_id,
                      uint32_t *signaled_out)
{
    int st;
    if (!ctx || !ctx->initialized)
        return MET_CL_ERR_INVALID;
    st = met_compute_fence_wait(&ctx->compute, fence_id, signaled_out);
    if (st == MET_COMPUTE_OK)
        return MET_CL_SUCCESS;
    if (st == MET_COMPUTE_ERR_STALE)
        return MET_CL_ERR_STALE;
    if (st == MET_COMPUTE_ERR_BUSY)
        return MET_CL_ERR_BUSY;
    return MET_CL_ERR_INVALID;
}
