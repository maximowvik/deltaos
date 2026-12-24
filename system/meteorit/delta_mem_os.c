/* system/meteorit/delta_mem_os.c — DeltaMemObject поверх shm ядра DeltaOS. */

#include "delta_mem.h"
#include "libdelta.h"

int delta_mem_svc_syscall(delta_mem_call_t *call)
{
    int rc;
    if (!call)
        return DMEM_ERR_INVALID;
    if (!call->version)
        call->version = DMEM_SYSCALL_VERSION;
    if (!call->size)
        call->size = (uint32_t)sizeof(*call);
    rc = delta_dmem_call(call);
    if (call->status != 0u)
        return (int)call->status;
    if (rc < 0) {
        call->status = (uint32_t)rc;
        return rc;
    }
    return DMEM_OK;
}

uint32_t dmem_os_shm_id(const delta_mem_t *o)
{
    return o ? o->shm_id : 0u;
}

int dmem_os_create(delta_mem_manager_t *m, int32_t owner_pid,
                   uint32_t width, uint32_t height, uint32_t format,
                   uint32_t domain_mask, delta_mem_t **out)
{
    uint32_t pitch, size;
    int shm_id;
    void *pixels;
    delta_mem_t *o = 0;

    if (!m || !out || owner_pid <= 0 || width == 0u || height == 0u ||
        width > 8192u || height > 4320u)
        return DMEM_ERR_INVALID;
    if (m->service_backed) {
        delta_mem_t *obj = 0;
        uint32_t virt = 0u;
        int st = dmem_create_ex(m, owner_pid, width, height, format,
                                domain_mask, DMEM_PLACE_SYSTEM, &obj);
        if (st != DMEM_OK || !obj)
            return st != DMEM_OK ? st : DMEM_ERR_NO_RES;
        st = dmem_map(m, obj->mem_id, owner_pid, DMEM_RIGHT_ALL,
                      domain_mask, &virt);
        if (st != DMEM_OK) {
            (void)dmem_destroy(m, obj->mem_id, owner_pid);
            return st;
        }
        obj->pixels = (void *)(uintptr_t)virt;
        *out = obj;
        return DMEM_OK;
    }
    pitch = dmem_align_pitch(width, 32u, 256u);
    size = dmem_size_for(width, height, pitch);
    shm_id = delta_shm_create(0u, size);
    if (shm_id <= 0)
        return DMEM_ERR_NO_RES;
    pixels = delta_shm_attach(shm_id);
    if (!pixels) {
        (void)delta_shm_destroy(shm_id);
        return DMEM_ERR_NO_RES;
    }
    if (dmem_create(m, owner_pid, width, height, format, domain_mask,
                    pixels, &o) != DMEM_OK) {
        (void)delta_shm_detach(pixels);
        (void)delta_shm_destroy(shm_id);
        return DMEM_ERR_NO_RES;
    }
    o->shm_id = (uint32_t)shm_id;
    o->shm_pages = (size + 4095u) / 4096u;
    o->flags |= DMEM_F_SHM;
    *out = o;
    return DMEM_OK;
}

int dmem_os_import(delta_mem_manager_t *m, int32_t caller_pid,
                   uint32_t shm_id, uint32_t size, uint32_t width,
                   uint32_t height, uint32_t pitch, uint32_t format,
                   uint32_t domain_mask, delta_mem_t **out)
{
    void *pixels;
    delta_mem_t *o = 0;
    uint32_t minpitch;

    if (!m || !out || caller_pid <= 0 || shm_id == 0u || width == 0u ||
        height == 0u || format >= DMEM_FMT_COUNT)
        return DMEM_ERR_INVALID;
    if (m->service_backed) {
        delta_mem_t *obj = 0;
        uint32_t virt = 0u;
        int st;
        if (pitch == 0u)
            pitch = dmem_align_pitch(width, 32u, 256u);
        st = dmem_import(m, caller_pid, shm_id, 0u, size, width, height,
                         pitch, format, domain_mask, &obj);
        if (st != DMEM_OK || !obj)
            return st != DMEM_OK ? st : DMEM_ERR_NO_RES;
        st = dmem_map(m, obj->mem_id, caller_pid, DMEM_RIGHT_ALL,
                      domain_mask, &virt);
        if (st != DMEM_OK) {
            (void)dmem_detach(m, obj->mem_id, caller_pid);
            return st;
        }
        obj->pixels = (void *)(uintptr_t)virt;
        *out = obj;
        return DMEM_OK;
    }
    minpitch = dmem_align_pitch(width, 32u, 256u);
    if (pitch == 0u)
        pitch = minpitch;
    if (pitch < width * 4u || (pitch & 255u) != 0u)
        return DMEM_ERR_ALIGN;
    if ((uint64_t)pitch * height > size)
        return DMEM_ERR_INVALID;
    pixels = delta_shm_attach((int)shm_id);
    if (!pixels)
        return DMEM_ERR_NO_RES;
    if (dmem_create(m, caller_pid, width, height, format, domain_mask,
                    pixels, &o) != DMEM_OK) {
        (void)delta_shm_detach(pixels);
        return DMEM_ERR_NO_RES;
    }
    o->pitch = pitch;
    o->size = size;
    o->shm_id = shm_id;
    o->shm_pages = (size + 4095u) / 4096u;
    o->flags |= DMEM_F_SHM;
    *out = o;
    return DMEM_OK;
}

int dmem_os_release(delta_mem_manager_t *m, uint32_t mem_id,
                    int32_t caller_pid, int destroy_shm)
{
    delta_mem_t copy;
    int st;
    if (!m)
        return DMEM_ERR_INVALID;
    st = dmem_get(m, mem_id, &copy);
    if (st != DMEM_OK)
        return st == DMEM_ERR_STALE_GEN ? st : DMEM_ERR_NOT_FOUND;
    if (m->service_backed) {
        if (copy.pixels)
            (void)dmem_unmap(m, mem_id, caller_pid,
                             (uint32_t)(uintptr_t)copy.pixels);
        if (caller_pid <= 0 || copy.owner_pid == caller_pid) {
            st = dmem_destroy(m, mem_id, caller_pid);
        } else {
            st = dmem_detach(m, mem_id, caller_pid);
        }
        if (st == DMEM_OK) {
            delta_mem_t *cache = 0;
            uint32_t i;
            for (i = 0u; i < DMEM_MAX_OBJECTS; i++) {
                if (m->objects[i].used && m->objects[i].mem_id == mem_id) {
                    cache = &m->objects[i];
                    break;
                }
            }
            if (cache)
                for (i = 0u; i < (uint32_t)sizeof(*cache); i++)
                    ((uint8_t *)cache)[i] = 0;
        }
        (void)destroy_shm;
        return st;
    }
    if (caller_pid > 0 && copy.owner_pid != caller_pid)
        return DMEM_ERR_DENIED;
    if (copy.pixels && copy.shm_id)
        (void)delta_shm_detach(copy.pixels);
    st = dmem_destroy(m, mem_id, copy.owner_pid);
    if (st != DMEM_OK)
        return st;
    if (destroy_shm && copy.shm_id)
        (void)delta_shm_destroy((int)copy.shm_id);
    return DMEM_OK;
}
