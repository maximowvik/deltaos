/* kernel/drm_fence.c — fence page_flip (этап 1 Meteorit). */

#include "drm_fence.h"

#include <stddef.h>

#include "drm_lease.h"
#include "meteorit_perf.h"
#include "sched.h"
#include "timer.h"

typedef struct drm_fence_slot {
    int used;
    uint32_t id;
    uint32_t seq;
    uint32_t generation;
    uint32_t signaled;
    int32_t owner_pid;
    uint32_t created_ticks;
} drm_fence_slot_t;

static drm_fence_slot_t g_fences[DRM_FENCE_MAX];
static uint32_t g_fence_seq;

void drm_fence_init(void)
{
    unsigned i;

    for (i = 0; i < DRM_FENCE_MAX; i++) {
        g_fences[i].used = 0;
        g_fences[i].id = 0;
        g_fences[i].seq = 0;
        g_fences[i].generation = 0;
        g_fences[i].signaled = 0;
        g_fences[i].owner_pid = 0;
        g_fences[i].created_ticks = 0;
    }
    g_fence_seq = 1u;
}

static drm_fence_slot_t *fence_find(uint32_t id)
{
    unsigned i;

    if (id == 0u)
        return NULL;
    for (i = 0; i < DRM_FENCE_MAX; i++) {
        if (g_fences[i].used && g_fences[i].id == id)
            return &g_fences[i];
    }
    return NULL;
}

uint32_t drm_fence_create(int pid, uint32_t generation)
{
    drm_fence_slot_t *slot = NULL;
    unsigned i;

    for (i = 0; i < DRM_FENCE_MAX; i++) {
        if (!g_fences[i].used) {
            slot = &g_fences[i];
            break;
        }
    }
    /* Все слоты заняты: освобождаем самый старый уже дождавшийся fence.
     * Иначе длительно работающий композитор (flip на каждый кадр)
     * исчерпывает DRM_FENCE_MAX и flip_fence начинает отказывать. */
    if (!slot) {
        for (i = 0; i < DRM_FENCE_MAX; i++) {
            drm_fence_slot_t *f = &g_fences[i];
            if (f->used && f->signaled &&
                (!slot || f->seq < slot->seq))
                slot = f;
        }
    }
    if (!slot)
        return 0u;
    slot->used = 1;
    slot->id = (uint32_t)(slot - g_fences) + 1u;
    slot->seq = g_fence_seq++;
    if (g_fence_seq == 0u)
        g_fence_seq = 1u;
    slot->generation = generation;
    slot->signaled = 0;
    slot->owner_pid = pid;
    slot->created_ticks = timer_get_ticks();
    return slot->id;
}

int drm_fence_signal(uint32_t id, uint32_t generation)
{
    drm_fence_slot_t *f = fence_find(id);

    if (!f || f->generation != generation)
        return -1;
    f->signaled = 1u;
    sched_wake_fence(f->id);
    return 0;
}

int drm_fence_is_signaled(uint32_t id, uint32_t generation)
{
    drm_fence_slot_t *f = fence_find(id);
    return f && f->generation == generation && f->signaled ? 1 : 0;
}

int drm_fence_wait(uint32_t id, uint32_t generation, uint32_t timeout_ms)
{
    drm_fence_slot_t *f = fence_find(id);
    uint32_t start;

    if (!f || f->generation != generation)
        return -1;
    if (f->signaled)
        return 0;
    start = timer_get_ticks();
    while (!f->signaled) {
        uint32_t elapsed = (uint32_t)(timer_get_ticks() - start);
        uint32_t remain = timeout_ms ? timeout_ms - elapsed : 0u;
        if (timeout_ms != 0u && elapsed >= timeout_ms) {
            drm_lease_trace("fence_timeout", f->owner_pid, (int)f->id);
            return -1;
        }
        if (!sched_block_wait(SCHED_WAIT_FENCE, (int)f->id, generation,
                              remain))
            sched_yield();
        if (f->generation != generation)
            return -1;
    }
    return 0;
}

int drm_fence_info(uint32_t id, struct sys_drm_fence_info *out)
{
    drm_fence_slot_t *f = fence_find(id);

    if (!f || !out)
        return 0;
    out->id = f->id;
    out->signaled = f->signaled;
    out->generation = f->generation;
    out->seq = f->seq;
    out->owner_pid = f->owner_pid;
    out->reserved = 0;
    return 1;
}

void drm_fence_release_pid(int pid)
{
    unsigned i;

    if (pid <= 0)
        return;
    for (i = 0; i < DRM_FENCE_MAX; i++) {
        if (g_fences[i].used && g_fences[i].owner_pid == pid) {
            g_fences[i].used = 0;
            g_fences[i].id = 0;
            g_fences[i].signaled = 0;
        }
    }
}
