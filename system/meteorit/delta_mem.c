/* system/meteorit/delta_mem.c — DeltaMemObject, fence/sync и cmd_queue. */

#include "delta_mem.h"

static void dmem_zero(void *dst, uint32_t n)
{
    uint8_t *p = (uint8_t *)dst;
    while (n--)
        *p++ = 0;
}

uint32_t dmem_align_pitch(uint32_t width, uint32_t bpp, uint32_t align)
{
    uint32_t bytes;
    if (bpp == 0u)
        bpp = 32u;
    bytes = width * (bpp / 8u);
    if (align == 0u)
        align = 256u;
    if (align < 4u)
        align = 4u;
    if (bytes == 0u)
        return align;
    return (bytes + align - 1u) & ~(align - 1u);
}

uint32_t dmem_size_for(uint32_t width, uint32_t height, uint32_t pitch)
{
    uint32_t minpitch = width * 4u;
    if (pitch < minpitch)
        pitch = minpitch;
    return pitch * height;
}

void dmem_manager_init(delta_mem_manager_t *m)
{
    if (!m)
        return;
    dmem_zero(m, (uint32_t)sizeof(*m));
    m->generation = 1u;
    m->next_mem_id = 1u;
    m->next_fence_id = 1u;
    m->next_sync_id = 1u;
    cmdq_init(&m->queue);
}

uint32_t dmem_generation(const delta_mem_manager_t *m)
{
    return m ? m->generation : 0u;
}

uint32_t dmem_owner_bytes(const delta_mem_manager_t *m, int32_t pid)
{
    uint32_t i, total = 0u;
    if (!m || pid <= 0)
        return 0u;
    for (i = 0; i < DMEM_MAX_OBJECTS; i++) {
        const delta_mem_t *o = &m->objects[i];
        if (o->used && o->owner_pid == pid) {
            if (o->size > 0xFFFFFFFFu - total)
                return 0xFFFFFFFFu;
            total += o->size;
        }
    }
    return total;
}

void dmem_advance_generation(delta_mem_manager_t *m)
{
    uint32_t i;
    if (!m)
        return;
    m->generation++;
    if (m->generation == 0u)
        m->generation = 1u;
    /* Объекты/fence/sync остаются в таблицах со старой generation:
     * обращения к ним возвращают DMEM_ERR_STALE_GEN, а не NOT_FOUND. */
    (void)i;
    cmdq_init(&m->queue);
}

static delta_mem_t *dmem_find(delta_mem_manager_t *m, uint32_t id)
{
    uint32_t i;
    if (!m || id == 0u)
        return 0;
    for (i = 0; i < DMEM_MAX_OBJECTS; i++) {
        if (m->objects[i].used && m->objects[i].mem_id == id)
            return &m->objects[i];
    }
    return 0;
}

static const delta_mem_t *dmem_find_const(const delta_mem_manager_t *m,
                                          uint32_t id)
{
    uint32_t i;
    if (!m || id == 0u)
        return 0;
    for (i = 0; i < DMEM_MAX_OBJECTS; i++) {
        if (m->objects[i].used && m->objects[i].mem_id == id)
            return &m->objects[i];
    }
    return 0;
}

static int dmem_stale(const delta_mem_manager_t *m, const delta_mem_t *o)
{
    return o->generation != m->generation;
}

int dmem_create(delta_mem_manager_t *m, int32_t owner_pid,
                uint32_t width, uint32_t height, uint32_t format,
                uint32_t domain_mask, void *pixels, delta_mem_t **out)
{
    uint32_t i;
    delta_mem_t *o = 0;
    if (!m || owner_pid <= 0 || width == 0u || height == 0u ||
        width > 8192u || height > 4320u || format > DMEM_FMT_ARGB)
        return DMEM_ERR_INVALID;
    if (domain_mask == 0u || (domain_mask & ~DMEM_DOMAIN_ALL) != 0u)
        return DMEM_ERR_INVALID;
    for (i = 0; i < DMEM_MAX_OBJECTS; i++) {
        if (!m->objects[i].used) {
            o = &m->objects[i];
            break;
        }
    }
    if (!o)
        return DMEM_ERR_NO_RES;
    {
        uint32_t pitch = dmem_align_pitch(width, 32u, 256u);
        uint32_t size = dmem_size_for(width, height, pitch);
        uint32_t used = dmem_owner_bytes(m, owner_pid);
        if (size > DMEM_MAX_BYTES_PER_PROC ||
            used > DMEM_MAX_BYTES_PER_PROC - size)
            return DMEM_ERR_NO_RES;
    }
    dmem_zero(o, (uint32_t)sizeof(*o));
    o->used = 1;
    o->mem_id = m->next_mem_id++;
    if (o->mem_id == 0u)
        o->mem_id = m->next_mem_id++;
    o->owner_pid = owner_pid;
    o->width = width;
    o->height = height;
    o->format = format;
    o->pitch = dmem_align_pitch(width, 32u, 256u);
    o->size = dmem_size_for(width, height, o->pitch);
    o->domain_mask = domain_mask;
    o->generation = m->generation;
    o->flags = DMEM_F_SHARED | DMEM_F_DISPLAY | DMEM_F_COMPUTE;
    o->pixels = pixels;
    o->map_count = 0;
    o->fence_id = 0u;
    o->pending_ops = 0u;
    if (out)
        *out = o;
    return DMEM_OK;
}

int dmem_destroy(delta_mem_manager_t *m, uint32_t mem_id, int32_t caller_pid)
{
    delta_mem_t *o = dmem_find(m, mem_id);
    uint32_t i;
    if (!o)
        return DMEM_ERR_NOT_FOUND;
    if (caller_pid > 0 && o->owner_pid != caller_pid)
        return DMEM_ERR_DENIED;
    if (o->pending_ops > 0u)
        return DMEM_ERR_BUSY;
    for (i = 0; i < DMEM_MAX_SYNC; i++) {
        if (m->syncs[i].used && m->syncs[i].mem_id == mem_id)
            m->syncs[i].used = 0;
    }
    dmem_zero(o, (uint32_t)sizeof(*o));
    return DMEM_OK;
}

int dmem_attach(delta_mem_manager_t *m, uint32_t mem_id, int32_t caller_pid,
                uint32_t domain_mask)
{
    delta_mem_t *o = dmem_find(m, mem_id);
    uint32_t i;
    if (!o)
        return DMEM_ERR_NOT_FOUND;
    if (dmem_stale(m, o))
        return DMEM_ERR_STALE_GEN;
    if (caller_pid <= 0 || domain_mask == 0u ||
        (domain_mask & ~o->domain_mask) != 0u)
        return DMEM_ERR_INVALID;
    if (o->owner_pid == caller_pid) {
        o->map_count++;
        return DMEM_OK;
    }
    if (!(o->flags & DMEM_F_SHARED))
        return DMEM_ERR_DENIED;
    for (i = 0; i < o->import_count; i++) {
        if (o->imports[i].used && o->imports[i].pid == caller_pid) {
            o->imports[i].domain_mask |= domain_mask;
            o->imports[i].rights = DMEM_RIGHT_ALL;
            o->map_count++;
            return DMEM_OK;
        }
    }
    if (o->import_count >= DMEM_MAX_IMPORTS)
        return DMEM_ERR_NO_RES;
    o->imports[o->import_count].used = 1;
    o->imports[o->import_count].pid = caller_pid;
    o->imports[o->import_count].rights = DMEM_RIGHT_ALL;
    o->imports[o->import_count].domain_mask = domain_mask;
    o->import_count++;
    o->map_count++;
    return DMEM_OK;
}

int dmem_detach(delta_mem_manager_t *m, uint32_t mem_id, int32_t caller_pid)
{
    delta_mem_t *o = dmem_find(m, mem_id);
    uint32_t i;
    if (!o)
        return DMEM_ERR_NOT_FOUND;
    if (caller_pid <= 0)
        return DMEM_ERR_INVALID;
    if (o->owner_pid == caller_pid) {
        if (o->map_count > 0u)
            o->map_count--;
        return DMEM_OK;
    }
    for (i = 0; i < o->import_count; i++) {
        if (o->imports[i].used && o->imports[i].pid == caller_pid) {
            o->imports[i].used = 0;
            o->imports[i].pid = 0;
            o->imports[i].domain_mask = 0;
            if (o->map_count > 0u)
                o->map_count--;
            return DMEM_OK;
        }
    }
    return DMEM_ERR_DENIED;
}

int dmem_check(const delta_mem_manager_t *m, uint32_t mem_id, int32_t caller_pid,
               uint32_t domain)
{
    const delta_mem_t *o = dmem_find_const(m, mem_id);
    uint32_t i;
    if (!o)
        return DMEM_ERR_NOT_FOUND;
    if (dmem_stale(m, o))
        return DMEM_ERR_STALE_GEN;
    if (caller_pid <= 0 || (domain != 0u && (domain & o->domain_mask) != domain))
        return DMEM_ERR_DENIED;
    if (o->owner_pid == caller_pid)
        return DMEM_OK;
    for (i = 0; i < o->import_count; i++) {
        if (o->imports[i].used && o->imports[i].pid == caller_pid &&
            (domain == 0u || (o->imports[i].domain_mask & domain) == domain))
            return DMEM_OK;
    }
    return DMEM_ERR_DENIED;
}

int dmem_get(const delta_mem_manager_t *m, uint32_t mem_id, delta_mem_t *out)
{
    const delta_mem_t *o = dmem_find_const(m, mem_id);
    if (!o)
        return DMEM_ERR_NOT_FOUND;
    if (dmem_stale(m, o))
        return DMEM_ERR_STALE_GEN;
    if (out)
        *out = *o;
    return DMEM_OK;
}

int dmem_set_format(delta_mem_manager_t *m, uint32_t mem_id, uint32_t format,
                    uint32_t pitch)
{
    delta_mem_t *o = dmem_find(m, mem_id);
    if (!o)
        return DMEM_ERR_NOT_FOUND;
    if (dmem_stale(m, o))
        return DMEM_ERR_STALE_GEN;
    if (format > DMEM_FMT_ARGB)
        return DMEM_ERR_INVALID;
    if (pitch == 0u)
        pitch = dmem_align_pitch(o->width, 32u, 256u);
    if (pitch < o->width * 4u || (pitch & 255u) != 0u)
        return DMEM_ERR_ALIGN;
    o->format = format;
    o->pitch = pitch;
    o->size = dmem_size_for(o->width, o->height, pitch);
    return DMEM_OK;
}

int dmem_process_exit(delta_mem_manager_t *m, int32_t pid)
{
    uint32_t i, k;
    int removed = 0;
    if (!m || pid <= 0)
        return 0;
    for (i = 0; i < DMEM_MAX_OBJECTS; i++) {
        delta_mem_t *o = &m->objects[i];
        if (!o->used)
            continue;
        if (o->owner_pid == pid) {
            for (k = 0; k < DMEM_MAX_SYNC; k++)
                if (m->syncs[k].used && m->syncs[k].mem_id == o->mem_id)
                    m->syncs[k].used = 0;
            dmem_zero(o, (uint32_t)sizeof(*o));
            removed++;
            continue;
        }
        for (k = 0; k < o->import_count; k++) {
            if (o->imports[k].used && o->imports[k].pid == pid) {
                o->imports[k].used = 0;
                o->imports[k].pid = 0;
                o->imports[k].domain_mask = 0;
                if (o->map_count > 0u)
                    o->map_count--;
            }
        }
    }
    for (i = 0; i < DMEM_MAX_FENCES; i++) {
        if (m->fences[i].used && m->fences[i].owner_pid == pid)
            m->fences[i].used = 0;
    }
    for (i = 0; i < DMEM_MAX_SYNC; i++) {
        if (m->syncs[i].used && m->syncs[i].owner_pid == pid)
            m->syncs[i].used = 0;
    }
    return removed;
}

/* --- Fence ------------------------------------------------------------- */

uint32_t dmem_fence_create(delta_mem_manager_t *m, int32_t owner_pid)
{
    uint32_t i;
    if (!m || owner_pid <= 0)
        return 0u;
    for (i = 0; i < DMEM_MAX_FENCES; i++) {
        if (!m->fences[i].used) {
            delta_fence_slot_t *f = &m->fences[i];
            uint32_t id = m->next_fence_id++;
            if (id == 0u)
                id = m->next_fence_id++;
            dmem_zero(f, (uint32_t)sizeof(*f));
            f->used = 1;
            f->id = id;
            f->owner_pid = owner_pid;
            f->generation = m->generation;
            f->signaled = 0u;
            f->seq = id;
            return id;
        }
    }
    return 0u;
}

static delta_fence_slot_t *dmem_fence_find(delta_mem_manager_t *m, uint32_t id)
{
    uint32_t i;
    if (!m || id == 0u)
        return 0;
    for (i = 0; i < DMEM_MAX_FENCES; i++)
        if (m->fences[i].used && m->fences[i].id == id)
            return &m->fences[i];
    return 0;
}

int dmem_fence_signal(delta_mem_manager_t *m, uint32_t fence_id)
{
    delta_fence_slot_t *f = dmem_fence_find(m, fence_id);
    if (!f)
        return DMEM_ERR_NOT_FOUND;
    if (f->generation != m->generation)
        return DMEM_ERR_STALE_GEN;
    f->signaled = 1u;
    return DMEM_OK;
}

int dmem_fence_info(const delta_mem_manager_t *m, uint32_t fence_id,
                    uint32_t *signaled, uint32_t *generation, int32_t *owner)
{
    const delta_fence_slot_t *f = 0;
    uint32_t i;
    if (!m || fence_id == 0u)
        return DMEM_ERR_INVALID;
    for (i = 0; i < DMEM_MAX_FENCES; i++) {
        if (m->fences[i].used && m->fences[i].id == fence_id) {
            f = &m->fences[i];
            break;
        }
    }
    if (!f)
        return DMEM_ERR_NOT_FOUND;
    if (f->generation != m->generation)
        return DMEM_ERR_STALE_GEN;
    if (signaled) *signaled = f->signaled;
    if (generation) *generation = f->generation;
    if (owner) *owner = f->owner_pid;
    return DMEM_OK;
}

int dmem_fence_check(const delta_mem_manager_t *m, uint32_t fence_id)
{
    uint32_t signaled = 0;
    int st = dmem_fence_info(m, fence_id, &signaled, 0, 0);
    if (st != DMEM_OK)
        return st;
    return signaled ? 1 : 0;
}

/* --- delta_sync -------------------------------------------------------- */

static delta_sync_t *dsync_find(delta_mem_manager_t *m, uint32_t id)
{
    uint32_t i;
    if (!m || id == 0u)
        return 0;
    for (i = 0; i < DMEM_MAX_SYNC; i++)
        if (m->syncs[i].used && m->syncs[i].id == id)
            return &m->syncs[i];
    return 0;
}

int dsync_create(delta_mem_manager_t *m, uint32_t mem_id, int32_t owner_pid,
                 delta_sync_t **out)
{
    uint32_t i;
    delta_sync_t *s = 0;
    delta_mem_t *o = dmem_find(m, mem_id);
    if (!m || owner_pid <= 0 || !o || dmem_stale(m, o))
        return DMEM_ERR_INVALID;
    for (i = 0; i < DMEM_MAX_SYNC; i++) {
        if (!m->syncs[i].used) {
            s = &m->syncs[i];
            break;
        }
    }
    if (!s)
        return DMEM_ERR_NO_RES;
    dmem_zero(s, (uint32_t)sizeof(*s));
    s->used = 1;
    s->id = m->next_sync_id++;
    if (s->id == 0u)
        s->id = m->next_sync_id++;
    s->mem_id = mem_id;
    s->owner_pid = owner_pid;
    s->generation = m->generation;
    s->fence_id = dmem_fence_create(m, owner_pid);
    s->state = 0u;
    s->seq = s->id;
    if (s->fence_id == 0u) {
        s->used = 0;
        return DMEM_ERR_NO_RES;
    }
    if (out)
        *out = s;
    return DMEM_OK;
}

int dsync_signal(delta_mem_manager_t *m, uint32_t sync_id)
{
    delta_sync_t *s = dsync_find(m, sync_id);
    if (!s)
        return DMEM_ERR_NOT_FOUND;
    if (s->generation != m->generation)
        return DMEM_ERR_STALE_GEN;
    s->state = 1u;
    if (s->fence_id)
        (void)dmem_fence_signal(m, s->fence_id);
    return DMEM_OK;
}

int dsync_wait(delta_mem_manager_t *m, uint32_t sync_id, uint32_t timeout_ms)
{
    delta_sync_t *s = dsync_find(m, sync_id);
    (void)timeout_ms;
    if (!s)
        return DMEM_ERR_NOT_FOUND;
    if (s->generation != m->generation)
        return DMEM_ERR_STALE_GEN;
    return s->state ? DMEM_OK : DMEM_ERR_BUSY;
}

int dsync_get(const delta_mem_manager_t *m, uint32_t sync_id, delta_sync_t *out)
{
    uint32_t i;
    if (!m || !out)
        return DMEM_ERR_INVALID;
    for (i = 0; i < DMEM_MAX_SYNC; i++) {
        if (m->syncs[i].used && m->syncs[i].id == sync_id) {
            if (m->syncs[i].generation != m->generation)
                return DMEM_ERR_STALE_GEN;
            *out = m->syncs[i];
            return DMEM_OK;
        }
    }
    return DMEM_ERR_NOT_FOUND;
}

int dsync_release(delta_mem_manager_t *m, uint32_t sync_id, int32_t caller_pid)
{
    delta_sync_t *s = dsync_find(m, sync_id);
    if (!s)
        return DMEM_ERR_NOT_FOUND;
    if (caller_pid > 0 && s->owner_pid != caller_pid)
        return DMEM_ERR_DENIED;
    s->used = 0;
    return DMEM_OK;
}

/* --- cmd_queue --------------------------------------------------------- */

void cmdq_init(cmd_queue_t *q)
{
    if (!q)
        return;
    dmem_zero(q, (uint32_t)sizeof(*q));
}

int cmdq_push(cmd_queue_t *q, const delta_cmd_t *cmd)
{
    if (!q || !cmd)
        return DMEM_ERR_INVALID;
    if (q->count >= DMEM_MAX_CMDS) {
        q->head = (q->head + 1u) % DMEM_MAX_CMDS;
        q->count--;
        q->dropped++;
    }
    q->cmds[q->tail] = *cmd;
    q->tail = (q->tail + 1u) % DMEM_MAX_CMDS;
    q->count++;
    q->submitted++;
    return DMEM_OK;
}

int cmdq_pop(cmd_queue_t *q, delta_cmd_t *out)
{
    if (!q || q->count == 0u)
        return DMEM_ERR_NOT_FOUND;
    if (out)
        *out = q->cmds[q->head];
    q->head = (q->head + 1u) % DMEM_MAX_CMDS;
    q->count--;
    return DMEM_OK;
}

int cmdq_peek(const cmd_queue_t *q, delta_cmd_t *out)
{
    if (!q || q->count == 0u)
        return DMEM_ERR_NOT_FOUND;
    if (out)
        *out = q->cmds[q->head];
    return DMEM_OK;
}

uint32_t cmdq_count(const cmd_queue_t *q)
{
    return q ? q->count : 0u;
}

int cmdq_complete(cmd_queue_t *q)
{
    if (!q)
        return DMEM_ERR_INVALID;
    q->completed++;
    return DMEM_OK;
}

int cmdq_submit(delta_mem_manager_t *m, uint32_t op, uint32_t mem_id,
                uint32_t fence_id, uint32_t a0, uint32_t a1, uint32_t a2)
{
    delta_cmd_t cmd;
    if (!m)
        return DMEM_ERR_INVALID;
    dmem_zero(&cmd, (uint32_t)sizeof(cmd));
    cmd.op = op;
    cmd.mem_id = mem_id;
    cmd.fence_id = fence_id;
    cmd.arg0 = a0;
    cmd.arg1 = a1;
    cmd.arg2 = a2;
    return cmdq_push(&m->queue, &cmd);
}
