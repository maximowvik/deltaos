/* kernel/delta_mem.c — системный реестр DeltaMemObject (TODO 10.1.2).
 * Таблица живёт в куче ядра, а не в BSS; backend-операции вынесены в
 * callback'и (ipc_shm / KMS FB / lease), поэтому модуль тестируется
 * на хосте с mock-backend'ом (DELTA_MEM_HOST_TEST). */
#include "delta_mem.h"

#ifdef DELTA_MEM_HOST_TEST
#include <stdlib.h>
#include <string.h>
static void *dmem_zalloc(uint32_t n) { return calloc(1u, n); }
static void dmem_free_ptr(void *p) { free(p); }
#else
#include "heap.h"
static void *dmem_zalloc(uint32_t n) { return kzalloc(n); }
static void dmem_free_ptr(void *p) { kfree(p); }
#endif

typedef struct dmem_import_entry {
    int used;
    int32_t pid;
    uint32_t rights;
    uint32_t domain_mask;
} dmem_import_entry_t;

/* GFX-011: handle действителен только для процесса-держателя. */
typedef struct dmem_handle_entry {
    int used;
    int32_t pid;
    uint64_t handle;
    uint32_t mem_id;
    uint32_t generation;
    uint32_t rights;
    uint32_t domain_mask;
    uint32_t owner;
} dmem_handle_entry_t;

typedef struct dmem_obj {
    int used;
    uint32_t mem_id;
    uint32_t generation;
    int32_t owner_pid;
    uint32_t width;
    uint32_t height;
    uint32_t pitch;
    uint32_t size;
    uint32_t format;
    uint32_t domain_mask;
    uint32_t placement;
    uint32_t flags;
    uint32_t share_rights;
    uint32_t shm_id;
    uint32_t shm_pages;
    uint32_t fb_id;
    uint32_t fence_id;
    uint32_t pending_ops;
    uint32_t import_count;
    uint32_t map_count;
    uint32_t handle_count;
    uint32_t closing;
    dmem_import_entry_t imports[DELTA_MEM_REG_MAX_IMPORTS];
} dmem_obj_t;

typedef struct dmem_map_entry {
    int used;
    int32_t pid;
    uint32_t mem_id;
    uint32_t generation;
    uint32_t virt;
    uint32_t pages;
    uint32_t rights;
    uint32_t domain_mask;
    uint32_t placement;
    uint32_t shm_id;
    uint32_t fb_id;
} dmem_map_entry_t;

typedef struct dmem_table {
    uint32_t generation;
    uint32_t next_mem_id;
    uint32_t object_count;
    uint32_t map_count;
    dmem_obj_t objects[DELTA_MEM_REG_MAX_OBJECTS];
    dmem_map_entry_t maps[DELTA_MEM_REG_MAX_MAPS];
    dmem_handle_entry_t handles[DELTA_MEM_REG_MAX_HANDLES];
} dmem_table_t;

static dmem_table_t *g_table;
static delta_mem_backend_t g_backend;
static int g_backend_ready;

static void dmem_zero(void *dst, uint32_t n)
{
    uint8_t *p = (uint8_t *)dst;
    while (n--)
        *p++ = 0;
}

static uint32_t dmem_align_pitch(uint32_t width)
{
    uint32_t bytes = width * 4u;
    if (bytes == 0u)
        return 256u;
    return (bytes + 255u) & ~255u;
}

static uint32_t dmem_refcount(const dmem_obj_t *o)
{
    if (!o)
        return 0u;
    return o->handle_count + o->map_count;
}

static uint32_t dmem_used_handles(int32_t pid)
{
    uint32_t i, n = 0u;
    if (!g_table)
        return 0u;
    for (i = 0u; i < DELTA_MEM_REG_MAX_HANDLES; i++) {
        const dmem_handle_entry_t *h = &g_table->handles[i];
        if (!h->used)
            continue;
        if (pid <= 0 || h->pid == pid)
            n++;
    }
    return n;
}

static uint32_t dmem_used_maps_pid(int32_t pid)
{
    uint32_t i, n = 0u;
    if (!g_table || pid <= 0)
        return 0u;
    for (i = 0u; i < DELTA_MEM_REG_MAX_MAPS; i++) {
        if (g_table->maps[i].used && g_table->maps[i].pid == pid)
            n++;
    }
    return n;
}

static uint32_t dmem_used_objects_pid(int32_t pid)
{
    uint32_t i, n = 0u;
    if (!g_table || pid <= 0)
        return 0u;
    for (i = 0u; i < DELTA_MEM_REG_MAX_OBJECTS; i++) {
        if (g_table->objects[i].used &&
            g_table->objects[i].owner_pid == pid)
            n++;
    }
    return n;
}

static dmem_obj_t *dmem_find_obj(uint32_t mem_id, uint32_t generation,
                                 int *stale);
static void dmem_dispose_object(dmem_obj_t *o);

int delta_mem_registry_init(const delta_mem_backend_t *backend)
{
    if (g_table)
        return 0;
    if (!backend)
        return DMEM_ERR_INVALID;
    g_table = (dmem_table_t *)dmem_zalloc((uint32_t)sizeof(*g_table));
    if (!g_table)
        return DMEM_ERR_NO_RES;
    g_backend = *backend;
    g_backend_ready = 1;
    g_table->generation = 1u;
    g_table->next_mem_id = 1u;
    return DMEM_OK;
}

void delta_mem_registry_reset(void)
{
    if (g_table)
        dmem_free_ptr(g_table);
    g_table = 0;
    g_backend_ready = 0;
    dmem_zero(&g_backend, (uint32_t)sizeof(g_backend));
}

static dmem_obj_t *dmem_find_obj(uint32_t mem_id, uint32_t generation,
                                 int *stale)
{
    uint32_t i;
    if (stale)
        *stale = 0;
    if (!g_table || mem_id == 0u)
        return 0;
    for (i = 0u; i < DELTA_MEM_REG_MAX_OBJECTS; i++) {
        dmem_obj_t *o = &g_table->objects[i];
        if (!o->used || o->mem_id != mem_id)
            continue;
        if (generation != 0u && o->generation != generation) {
            if (stale)
                *stale = 1;
            return 0;
        }
        return o;
    }
    return 0;
}

static int dmem_lookup(uint32_t mem_id, uint32_t generation, dmem_obj_t **out)
{
    int stale = 0;
    dmem_obj_t *o = dmem_find_obj(mem_id, generation, &stale);
    if (!o)
        return stale ? DMEM_ERR_STALE_GEN : DMEM_ERR_NOT_FOUND;
    if (out)
        *out = o;
    return DMEM_OK;
}

static dmem_obj_t *dmem_alloc_slot(void)
{
    uint32_t i;
    if (!g_table)
        return 0;
    for (i = 0u; i < DELTA_MEM_REG_MAX_OBJECTS; i++)
        if (!g_table->objects[i].used)
            return &g_table->objects[i];
    return 0;
}

/* --- GFX-011: таблица handles на процесс ------------------------------ */

static dmem_handle_entry_t *dmem_handle_find(int32_t pid, uint32_t mem_id,
                                             uint32_t generation)
{
    uint32_t i;
    if (!g_table || pid <= 0)
        return 0;
    for (i = 0u; i < DELTA_MEM_REG_MAX_HANDLES; i++) {
        dmem_handle_entry_t *h = &g_table->handles[i];
        if (h->used && h->pid == pid && h->mem_id == mem_id &&
            h->generation == generation)
            return h;
    }
    return 0;
}

static int dmem_handle_add(int32_t pid, dmem_obj_t *o, uint32_t rights,
                           uint32_t domain_mask, int owner,
                           dmem_handle_entry_t **out)
{
    dmem_handle_entry_t *h;
    uint32_t i;
    if (!o || !o->used || pid <= 0)
        return DMEM_ERR_INVALID;
    if (rights == 0u)
        rights = owner ? DMEM_RIGHT_ALL : DMEM_RIGHT_READ;
    if (domain_mask == 0u)
        domain_mask = o->domain_mask;
    h = dmem_handle_find(pid, o->mem_id, o->generation);
    if (h) {
        h->rights |= rights;
        h->domain_mask |= domain_mask;
        if (owner)
            h->owner = 1u;
        if (out)
            *out = h;
        return DMEM_OK;
    }
    if (dmem_used_handles(pid) >= DELTA_MEM_REG_MAX_HANDLES_PER_PROC ||
        dmem_used_handles(0u) >= DELTA_MEM_REG_MAX_HANDLES)
        return DMEM_ERR_NO_RES;
    for (i = 0u; i < DELTA_MEM_REG_MAX_HANDLES; i++) {
        h = &g_table->handles[i];
        if (h->used)
            continue;
        h->used = 1;
        h->pid = pid;
        h->handle = DMEM_HANDLE(o->generation, o->mem_id);
        h->mem_id = o->mem_id;
        h->generation = o->generation;
        h->rights = rights;
        h->domain_mask = domain_mask;
        h->owner = owner ? 1u : 0u;
        o->handle_count++;
        if (out)
            *out = h;
        return DMEM_OK;
    }
    return DMEM_ERR_NO_RES;
}

static void dmem_handle_drop(dmem_handle_entry_t *h)
{
    dmem_obj_t *o;
    if (!h || !h->used)
        return;
    o = dmem_find_obj(h->mem_id, h->generation, 0);
    dmem_zero(h, (uint32_t)sizeof(*h));
    if (o && o->handle_count > 0u)
        o->handle_count--;
}

static void dmem_remove_object_handles(dmem_obj_t *o)
{
    uint32_t i;
    if (!g_table || !o)
        return;
    for (i = 0u; i < DELTA_MEM_REG_MAX_HANDLES; i++) {
        dmem_handle_entry_t *h = &g_table->handles[i];
        if (h->used && h->mem_id == o->mem_id &&
            h->generation == o->generation)
            dmem_zero(h, (uint32_t)sizeof(*h));
    }
    o->handle_count = 0u;
}

static void dmem_maybe_dispose(dmem_obj_t *o)
{
    if (o && o->used && o->closing && o->handle_count == 0u &&
        o->map_count == 0u)
        dmem_dispose_object(o);
}

/* Разрешение объекта по handle (чужой/устаревший отклоняется) или
 * устаревшему пути mem_id+generation для совместимости. */
static int dmem_resolve(int32_t caller, delta_mem_call_t *call,
                        dmem_obj_t **out, dmem_handle_entry_t **he_out)
{
    dmem_handle_entry_t *he = 0;
    dmem_obj_t *o = 0;
    uint32_t i;
    int rc, foreign = 0;
    if (out)
        *out = 0;
    if (he_out)
        *he_out = 0;
    if (!g_table || !call || caller <= 0)
        return DMEM_ERR_INVALID;
    if (call->handle != 0u) {
        for (i = 0u; i < DELTA_MEM_REG_MAX_HANDLES; i++) {
            dmem_handle_entry_t *h = &g_table->handles[i];
            if (!h->used || h->handle != call->handle)
                continue;
            if (h->pid == caller) {
                he = h;
                break;
            }
            foreign = 1;
        }
        if (!he)
            return foreign ? DMEM_ERR_DENIED : DMEM_ERR_STALE_GEN;
        if (call->mem_id != 0u && call->mem_id != he->mem_id)
            return DMEM_ERR_STALE_GEN;
        if (call->generation != 0u && call->generation != he->generation)
            return DMEM_ERR_STALE_GEN;
        rc = dmem_lookup(he->mem_id, he->generation, &o);
        if (rc != DMEM_OK)
            return rc;
        if (out)
            *out = o;
        if (he_out)
            *he_out = he;
        return DMEM_OK;
    }
    rc = dmem_lookup(call->mem_id, call->generation, &o);
    if (rc != DMEM_OK)
        return rc;
    if (out)
        *out = o;
    return DMEM_OK;
}

static dmem_import_entry_t *dmem_find_import(dmem_obj_t *o, int32_t pid)
{
    uint32_t i;
    if (!o || pid <= 0)
        return 0;
    for (i = 0u; i < DELTA_MEM_REG_MAX_IMPORTS; i++)
        if (o->imports[i].used && o->imports[i].pid == pid)
            return &o->imports[i];
    return 0;
}

static int dmem_access(const dmem_obj_t *o, int32_t pid, uint32_t need_rights,
                       uint32_t need_domain, uint32_t *rights_out)
{
    uint32_t i;
    if (!o || pid <= 0)
        return DMEM_ERR_DENIED;
    if (need_domain != 0u && (o->domain_mask & need_domain) != need_domain)
        return DMEM_ERR_DENIED;
    if (o->owner_pid == pid) {
        if (rights_out)
            *rights_out = DMEM_RIGHT_ALL;
        return DMEM_OK;
    }
    for (i = 0u; i < DELTA_MEM_REG_MAX_IMPORTS; i++) {
        const dmem_import_entry_t *im = &o->imports[i];
        if (!im->used || im->pid != pid)
            continue;
        if ((im->rights & need_rights) != need_rights)
            return DMEM_ERR_DENIED;
        if (need_domain != 0u &&
            (im->domain_mask & need_domain) != need_domain)
            return DMEM_ERR_DENIED;
        if (rights_out)
            *rights_out = im->rights;
        return DMEM_OK;
    }
    return DMEM_ERR_DENIED;
}

static int dmem_attach_obj(dmem_obj_t *o, int32_t pid, uint32_t rights,
                           uint32_t domain_mask)
{
    dmem_import_entry_t *im;
    if (!o || pid <= 0)
        return DMEM_ERR_INVALID;
    if (o->owner_pid == pid)
        return DMEM_OK;
    if (!(o->flags & DMEM_F_SHARED))
        return DMEM_ERR_DENIED;
    if (rights == 0u)
        rights = DMEM_RIGHT_READ;
    if ((rights & ~DMEM_RIGHT_ALL) != 0u ||
        (rights & ~o->share_rights) != 0u)
        return DMEM_ERR_DENIED;
    if (domain_mask == 0u)
        domain_mask = o->domain_mask;
    if ((domain_mask & ~DMEM_DOMAIN_ALL) != 0u ||
        (domain_mask & ~o->domain_mask) != 0u)
        return DMEM_ERR_DENIED;
    im = dmem_find_import(o, pid);
    if (im) {
        im->rights |= rights;
        im->domain_mask |= domain_mask;
        return DMEM_OK;
    }
    if (o->import_count >= DELTA_MEM_REG_MAX_IMPORTS)
        return DMEM_ERR_NO_RES;
    {
        uint32_t i;
        for (i = 0u; i < DELTA_MEM_REG_MAX_IMPORTS; i++) {
            if (!o->imports[i].used) {
                o->imports[i].used = 1;
                o->imports[i].pid = pid;
                o->imports[i].rights = rights;
                o->imports[i].domain_mask = domain_mask;
                o->import_count++;
                return DMEM_OK;
            }
        }
    }
    return DMEM_ERR_NO_RES;
}

static void dmem_fill_obj_info(const dmem_obj_t *o, int32_t caller,
                               delta_mem_call_t *call)
{
    uint32_t rights = 0u;
    if (!o || !call)
        return;
    (void)dmem_access(o, caller, 0u, 0u, &rights);
    call->mem_id = o->mem_id;
    call->generation = o->generation;
    call->handle = DMEM_HANDLE(o->generation, o->mem_id);
    call->flags = o->flags;
    call->width = o->width;
    call->height = o->height;
    call->pitch = o->pitch;
    call->format = o->format;
    call->size_bytes = o->size;
    call->placement = o->placement;
    call->share_rights = o->share_rights;
    call->shm_id = o->shm_id;
    call->fb_id = o->fb_id;
    call->pages = o->shm_pages;
    call->owner_pid = (uint32_t)o->owner_pid;
    call->refcount = dmem_refcount(o);
    call->map_count = o->map_count;
    call->fence_id = o->fence_id;
    call->domain_mask = o->domain_mask;
    call->rights = rights;
}

static int dmem_map_backing(dmem_obj_t *o, int32_t pid, uint32_t rights,
                            uint32_t domain_mask, uint32_t *virt_out,
                            uint32_t *pages_out)
{
    uint32_t virt = 0u, pages = 0u;
    int rc;
    if (!o || !virt_out || !pages_out)
        return DMEM_ERR_INVALID;
    rc = dmem_access(o, pid, rights ? rights : DMEM_RIGHT_READ, domain_mask,
                     0);
    if (rc != DMEM_OK)
        return rc;
    if (o->placement == DMEM_PLACE_SYSTEM) {
        if (!o->shm_id || !g_backend_ready || !g_backend.shm_map)
            return DMEM_ERR_UNSUPPORTED;
        if (g_backend.shm_map(o->shm_id, pid, &virt, &pages) != 0)
            return DMEM_ERR_NO_RES;
    } else {
        if (!o->fb_id || !g_backend_ready || !g_backend.fb_map)
            return DMEM_ERR_UNSUPPORTED;
        if (g_backend.fb_map(o->fb_id, pid, &virt, &pages) != 0)
            return DMEM_ERR_NO_RES;
    }
    if (!virt || !pages)
        return DMEM_ERR_NO_RES;
    *virt_out = virt;
    *pages_out = pages;
    return DMEM_OK;
}

static int dmem_unmap_entry(dmem_map_entry_t *m)
{
    int rc = 0;
    if (!m || !m->used)
        return DMEM_ERR_NOT_FOUND;
    if (g_backend_ready) {
        if (m->placement == DMEM_PLACE_SYSTEM && m->shm_id &&
            g_backend.shm_unmap) {
            rc = g_backend.shm_unmap(m->shm_id, m->pid, m->virt, m->pages);
        } else if (m->placement == DMEM_PLACE_VRAM && m->fb_id &&
                   g_backend.fb_unmap) {
            rc = g_backend.fb_unmap(m->fb_id, m->pid, m->virt, m->pages);
        }
    }
    m->used = 0;
    if (g_table && g_table->map_count > 0u)
        g_table->map_count--;
    return rc == 0 ? DMEM_OK : DMEM_ERR_INVALID;
}

static void dmem_dispose_object(dmem_obj_t *o)
{
    uint32_t i;
    if (!o || !o->used)
        return;
    for (i = 0u; i < DELTA_MEM_REG_MAX_MAPS; i++) {
        dmem_map_entry_t *m = &g_table->maps[i];
        if (m->used && m->mem_id == o->mem_id &&
            m->generation == o->generation) {
            (void)dmem_unmap_entry(m);
            if (o->map_count > 0u)
                o->map_count--;
        }
    }
    if (g_backend_ready) {
        if (o->placement == DMEM_PLACE_SYSTEM && o->shm_id &&
            g_backend.shm_destroy)
            (void)g_backend.shm_destroy(o->shm_id);
        if (o->placement == DMEM_PLACE_VRAM && o->fb_id &&
            g_backend.fb_destroy)
            (void)g_backend.fb_destroy(o->fb_id);
    }
    dmem_remove_object_handles(o);
    if (g_table && g_table->object_count > 0u)
        g_table->object_count--;
    dmem_zero(o, (uint32_t)sizeof(*o));
}

static int dmem_op_create(int32_t caller, delta_mem_call_t *call)
{
    dmem_obj_t *o;
    uint32_t pitch, size, shm_id = 0u, pages = 0u;
    uint32_t used;
    uint32_t flags;
    if (caller <= 0 || call->width == 0u || call->height == 0u ||
        call->width > 8192u || call->height > 4320u ||
        call->format >= DMEM_FMT_COUNT)
        return DMEM_ERR_INVALID;
    if (call->placement != DMEM_PLACE_SYSTEM &&
        call->placement != DMEM_PLACE_VRAM)
        return DMEM_ERR_INVALID;
    if (call->domain_mask == 0u ||
        (call->domain_mask & ~DMEM_DOMAIN_ALL) != 0u)
        return DMEM_ERR_INVALID;
    if (call->share_rights != 0u &&
        (call->share_rights & ~DMEM_RIGHT_ALL) != 0u)
        return DMEM_ERR_INVALID;
    pitch = call->pitch ? call->pitch : dmem_align_pitch(call->width);
    if (pitch < call->width * 4u || (pitch & 255u) != 0u)
        return DMEM_ERR_ALIGN;
    if ((uint64_t)pitch * call->height > 0xFFFFFFFFu)
        return DMEM_ERR_NO_RES;
    size = pitch * call->height;
    used = delta_mem_registry_owner_bytes(caller);
    if (size > DMEM_MAX_BYTES_PER_PROC ||
        used > DMEM_MAX_BYTES_PER_PROC - size)
        return DMEM_ERR_NO_RES;
    if (dmem_used_objects_pid(caller) >= DELTA_MEM_REG_MAX_OBJECTS_PER_PROC)
        return DMEM_ERR_NO_RES;
    o = dmem_alloc_slot();
    if (!o)
        return DMEM_ERR_NO_RES;
    if (call->placement == DMEM_PLACE_SYSTEM) {
        if (!g_backend_ready || !g_backend.shm_create)
            return DMEM_ERR_UNSUPPORTED;
        if (g_backend.shm_create(size, &shm_id, &pages) != 0 || !shm_id)
            return DMEM_ERR_NO_RES;
        /* GFX-011: новый буфер обнуляется до выдачи handle. */
        if (g_backend.shm_zero && g_backend.shm_zero(shm_id, size) != 0) {
            if (g_backend.shm_destroy)
                (void)g_backend.shm_destroy(shm_id);
            return DMEM_ERR_NO_RES;
        }
    }
    dmem_zero(o, (uint32_t)sizeof(*o));
    o->used = 1;
    o->mem_id = g_table->next_mem_id++;
    if (o->mem_id == 0u)
        o->mem_id = g_table->next_mem_id++;
    o->generation = ++g_table->generation;
    if (o->generation == 0u)
        o->generation = ++g_table->generation;
    o->owner_pid = caller;
    o->width = call->width;
    o->height = call->height;
    o->pitch = pitch;
    o->size = size;
    o->format = call->format;
    o->domain_mask = call->domain_mask;
    o->placement = call->placement;
    flags = call->flags ? call->flags :
            (DMEM_F_SHARED | DMEM_F_DISPLAY | DMEM_F_COMPUTE);
    if (call->placement == DMEM_PLACE_SYSTEM)
        flags |= DMEM_F_SHM;
    else
        flags |= DMEM_F_VRAM;
    o->flags = flags & (DMEM_F_SHARED | DMEM_F_DISPLAY | DMEM_F_COMPUTE |
                        DMEM_F_SHM | DMEM_F_VRAM | DMEM_F_DMABUF);
    o->share_rights = call->share_rights ? call->share_rights : DMEM_RIGHT_ALL;
    o->shm_id = shm_id;
    o->shm_pages = pages;
    o->fb_id = 0u;
    o->fence_id = 0u;
    o->pending_ops = 0u;
    o->import_count = 0u;
    o->map_count = 0u;
    o->handle_count = 0u;
    o->closing = 0u;
    if (dmem_handle_add(caller, o, DMEM_RIGHT_ALL, o->domain_mask, 1, 0) !=
        DMEM_OK) {
        if (o->placement == DMEM_PLACE_SYSTEM && o->shm_id && g_backend_ready &&
            g_backend.shm_destroy)
            (void)g_backend.shm_destroy(o->shm_id);
        dmem_zero(o, (uint32_t)sizeof(*o));
        return DMEM_ERR_NO_RES;
    }
    g_table->object_count++;
    dmem_fill_obj_info(o, caller, call);
    return DMEM_OK;
}

/* GFX-011: присоединить объект и выдать вызывающему его handle. */
static int dmem_import_grant(int32_t caller, dmem_obj_t *o, uint32_t rights,
                             uint32_t domain_mask)
{
    int rc;
    if (!o || !o->used)
        return DMEM_ERR_INVALID;
    if (o->closing)
        return DMEM_ERR_BUSY;
    if (!dmem_handle_find(caller, o->mem_id, o->generation) &&
        (dmem_used_handles(caller) >= DELTA_MEM_REG_MAX_HANDLES_PER_PROC ||
         dmem_used_handles(0) >= DELTA_MEM_REG_MAX_HANDLES))
        return DMEM_ERR_NO_RES;
    rc = dmem_attach_obj(o, caller, rights, domain_mask);
    if (rc != DMEM_OK)
        return rc;
    if (o->owner_pid == caller)
        return dmem_handle_add(caller, o, DMEM_RIGHT_ALL, o->domain_mask, 1, 0);
    return dmem_handle_add(caller, o, rights ? rights : DMEM_RIGHT_READ,
                           domain_mask ? domain_mask : o->domain_mask, 0, 0);
}

static int dmem_op_import(int32_t caller, delta_mem_call_t *call)
{
    uint32_t i;
    if (caller <= 0)
        return DMEM_ERR_INVALID;
    if (call->mem_id != 0u || call->handle != 0u) {
        dmem_obj_t *o = 0;
        int rc = dmem_resolve(caller, call, &o, 0);
        if (rc != DMEM_OK)
            return rc;
        rc = dmem_import_grant(caller, o, call->rights, call->domain_mask);
        if (rc != DMEM_OK)
            return rc;
        dmem_fill_obj_info(o, caller, call);
        return DMEM_OK;
    }
    if (call->shm_id != 0u) {
        for (i = 0u; i < DELTA_MEM_REG_MAX_OBJECTS; i++) {
            dmem_obj_t *o = &g_table->objects[i];
            if (o->used && o->placement == DMEM_PLACE_SYSTEM &&
                o->shm_id == call->shm_id) {
                int rc = dmem_import_grant(caller, o, call->rights,
                                           call->domain_mask);
                if (rc != DMEM_OK)
                    return rc;
                dmem_fill_obj_info(o, caller, call);
                return DMEM_OK;
            }
        }
        {
            uint32_t sz = 0u, pages = 0u, pitch, size;
            dmem_obj_t *o;
            if (!g_backend_ready || !g_backend.shm_info ||
                g_backend.shm_info(call->shm_id, &sz, &pages) != 0 ||
                call->width == 0u || call->height == 0u ||
                call->format >= DMEM_FMT_COUNT ||
                call->domain_mask == 0u)
                return DMEM_ERR_INVALID;
            if (dmem_used_objects_pid(caller) >=
                DELTA_MEM_REG_MAX_OBJECTS_PER_PROC)
                return DMEM_ERR_NO_RES;
            pitch = call->pitch ? call->pitch : dmem_align_pitch(call->width);
            if (pitch < call->width * 4u || (pitch & 255u) != 0u)
                return DMEM_ERR_ALIGN;
            size = call->size_bytes ? call->size_bytes : pitch * call->height;
            if (size == 0u || size > sz ||
                (uint64_t)pitch * call->height > size)
                return DMEM_ERR_INVALID;
            o = dmem_alloc_slot();
            if (!o)
                return DMEM_ERR_NO_RES;
            dmem_zero(o, (uint32_t)sizeof(*o));
            o->used = 1;
            o->mem_id = g_table->next_mem_id++;
            if (o->mem_id == 0u)
                o->mem_id = g_table->next_mem_id++;
            o->generation = ++g_table->generation;
            if (o->generation == 0u)
                o->generation = ++g_table->generation;
            o->owner_pid = caller;
            o->width = call->width;
            o->height = call->height;
            o->pitch = pitch;
            o->size = size;
            o->format = call->format;
            o->domain_mask = call->domain_mask;
            o->placement = DMEM_PLACE_SYSTEM;
            o->flags = (call->flags ? call->flags :
                        (DMEM_F_SHARED | DMEM_F_DISPLAY | DMEM_F_COMPUTE)) |
                       DMEM_F_SHM;
            o->share_rights = call->share_rights ? call->share_rights :
                              DMEM_RIGHT_ALL;
            o->shm_id = call->shm_id;
            o->shm_pages = pages;
            o->handle_count = 0u;
            o->closing = 0u;
            if (dmem_handle_add(caller, o, DMEM_RIGHT_ALL, o->domain_mask,
                                1, 0) != DMEM_OK) {
                dmem_zero(o, (uint32_t)sizeof(*o));
                return DMEM_ERR_NO_RES;
            }
            g_table->object_count++;
            dmem_fill_obj_info(o, caller, call);
            return DMEM_OK;
        }
    }
    if (call->fb_id != 0u) {
        for (i = 0u; i < DELTA_MEM_REG_MAX_OBJECTS; i++) {
            dmem_obj_t *o = &g_table->objects[i];
            if (o->used && o->placement == DMEM_PLACE_VRAM &&
                o->fb_id == call->fb_id) {
                int rc = dmem_import_grant(caller, o, call->rights,
                                           call->domain_mask);
                if (rc != DMEM_OK)
                    return rc;
                dmem_fill_obj_info(o, caller, call);
                return DMEM_OK;
            }
        }
    }
    return DMEM_ERR_NOT_FOUND;
}

static int dmem_op_attach(int32_t caller, delta_mem_call_t *call)
{
    dmem_obj_t *o = 0;
    int rc = dmem_resolve(caller, call, &o, 0);
    if (rc != DMEM_OK)
        return rc;
    rc = dmem_import_grant(caller, o, call->rights, call->domain_mask);
    if (rc != DMEM_OK)
        return rc;
    dmem_fill_obj_info(o, caller, call);
    return DMEM_OK;
}

static int dmem_op_detach(int32_t caller, delta_mem_call_t *call)
{
    dmem_obj_t *o = 0;
    dmem_import_entry_t *im;
    uint32_t i;
    int rc = dmem_resolve(caller, call, &o, 0);
    if (rc != DMEM_OK)
        return rc;
    if (o->owner_pid != caller) {
        im = dmem_find_import(o, caller);
        if (!im)
            return DMEM_ERR_DENIED;
        im->used = 0;
        im->pid = 0;
        im->rights = 0u;
        im->domain_mask = 0u;
        if (o->import_count > 0u)
            o->import_count--;
        {
            dmem_handle_entry_t *he = dmem_handle_find(caller, o->mem_id,
                                                       o->generation);
            if (he)
                dmem_handle_drop(he);
        }
    }
    for (i = 0u; i < DELTA_MEM_REG_MAX_MAPS; i++) {
        dmem_map_entry_t *m = &g_table->maps[i];
        if (m->used && m->pid == caller && m->mem_id == o->mem_id &&
            m->generation == o->generation) {
            (void)dmem_unmap_entry(m);
            if (o->map_count > 0u)
                o->map_count--;
        }
    }
    dmem_fill_obj_info(o, caller, call);
    dmem_maybe_dispose(o);
    return DMEM_OK;
}

static int dmem_op_map(int32_t caller, delta_mem_call_t *call)
{
    dmem_obj_t *o = 0;
    dmem_handle_entry_t *he = 0;
    uint32_t virt = 0u, pages = 0u, i;
    uint32_t rights = call->rights ? call->rights : DMEM_RIGHT_READ;
    uint32_t req_domain;
    int rc = dmem_resolve(caller, call, &o, &he);
    if (rc != DMEM_OK)
        return rc;
    if (o->closing)
        return DMEM_ERR_BUSY;
    req_domain = call->domain_mask ? call->domain_mask : o->domain_mask;
    if (he) {
        if ((rights & ~he->rights) != 0u ||
            (req_domain & ~he->domain_mask) != 0u)
            return DMEM_ERR_DENIED;
    }
    if (dmem_used_maps_pid(caller) >= DELTA_MEM_REG_MAX_MAPS_PER_PROC)
        return DMEM_ERR_NO_RES;
    rc = dmem_map_backing(o, caller, rights, req_domain, &virt, &pages);
    if (rc != DMEM_OK)
        return rc;
    for (i = 0u; i < DELTA_MEM_REG_MAX_MAPS; i++) {
        if (!g_table->maps[i].used) {
            dmem_map_entry_t *m = &g_table->maps[i];
            m->used = 1;
            m->pid = caller;
            m->mem_id = o->mem_id;
            m->generation = o->generation;
            m->virt = virt;
            m->pages = pages;
            m->rights = rights;
            m->domain_mask = req_domain;
            m->placement = o->placement;
            m->shm_id = o->shm_id;
            m->fb_id = o->fb_id;
            g_table->map_count++;
            o->map_count++;
            call->map_virt = virt;
            call->pages = pages;
            dmem_fill_obj_info(o, caller, call);
            return DMEM_OK;
        }
    }
    {
        if (o->placement == DMEM_PLACE_SYSTEM && o->shm_id &&
            g_backend.shm_unmap)
            (void)g_backend.shm_unmap(o->shm_id, caller, virt, pages);
        else if (o->placement == DMEM_PLACE_VRAM && o->fb_id &&
                 g_backend.fb_unmap)
            (void)g_backend.fb_unmap(o->fb_id, caller, virt, pages);
    }
    return DMEM_ERR_NO_RES;
}

static int dmem_op_unmap(int32_t caller, delta_mem_call_t *call)
{
    dmem_obj_t *o = 0;
    uint32_t i, found = 0u;
    int rc = dmem_resolve(caller, call, &o, 0);
    if (rc != DMEM_OK)
        return rc;
    for (i = 0u; i < DELTA_MEM_REG_MAX_MAPS; i++) {
        dmem_map_entry_t *m = &g_table->maps[i];
        if (!m->used || m->pid != caller || m->mem_id != o->mem_id ||
            m->generation != o->generation)
            continue;
        if (call->map_virt != 0u && m->virt != call->map_virt)
            continue;
        if (call->map_virt == 0u)
            call->map_virt = m->virt;
        (void)dmem_unmap_entry(m);
        if (o->map_count > 0u)
            o->map_count--;
        found = 1u;
        if (call->map_virt != 0u && call->value == 0u)
            break;
    }
    if (!found)
        return DMEM_ERR_NOT_FOUND;
    (void)caller;
    dmem_fill_obj_info(o, caller, call);
    dmem_maybe_dispose(o);
    return DMEM_OK;
}

static int dmem_op_info(int32_t caller, delta_mem_call_t *call)
{
    dmem_obj_t *o = 0;
    int rc = dmem_resolve(caller, call, &o, 0);
    if (rc != DMEM_OK)
        return rc;
    if (dmem_access(o, caller, 0u, 0u, 0) != DMEM_OK &&
        !(g_backend_ready && g_backend.lease_check &&
          g_backend.lease_check(caller)))
        return DMEM_ERR_DENIED;
    dmem_fill_obj_info(o, caller, call);
    return DMEM_OK;
}

static int dmem_op_export(int32_t caller, delta_mem_call_t *call)
{
    int rc = dmem_op_info(caller, call);
    if (rc == DMEM_OK) {
        /* 10.1.2: внутренний dmabuf-дескриптор = handle + backing
         * (shm_id/fb_id); POSIX fd в DeltaOS пока не экспортируется. */
        call->flags |= DMEM_F_DMABUF;
        call->value = DMEM_F_DMABUF;
    }
    return rc;
}

static int dmem_op_check(int32_t caller, delta_mem_call_t *call)
{
    dmem_obj_t *o = 0;
    int32_t target = (int32_t)call->owner_pid;
    uint32_t rights = 0u;
    int rc = dmem_resolve(caller, call, &o, 0);
    if (rc != DMEM_OK)
        return rc;
    if (target <= 0)
        target = caller;
    if (target != caller &&
        !(g_backend_ready && g_backend.lease_check &&
          g_backend.lease_check(caller)))
        return DMEM_ERR_DENIED;
    rc = dmem_access(o, target, call->rights, call->domain_mask, &rights);
    if (rc != DMEM_OK)
        return rc;
    call->rights = rights;
    dmem_fill_obj_info(o, target, call);
    return DMEM_OK;
}

static int dmem_op_stats(int32_t caller, delta_mem_call_t *call)
{
    uint32_t i, total = 0u;
    int32_t target = call->owner_pid ? (int32_t)call->owner_pid : caller;
    if (caller <= 0 || target <= 0)
        return DMEM_ERR_INVALID;
    if (target != caller &&
        !(g_backend_ready && g_backend.lease_check &&
          g_backend.lease_check(caller)))
        return DMEM_ERR_DENIED;
    for (i = 0u; i < DELTA_MEM_REG_MAX_OBJECTS; i++) {
        const dmem_obj_t *o = &g_table->objects[i];
        if (o->used && o->size <= 0xFFFFFFFFu - total)
            total += o->size;
    }
    call->owner_bytes = delta_mem_registry_owner_bytes(target);
    call->total_bytes = total;
    call->object_count = g_table->object_count;
    call->map_count = g_table->map_count;
    return DMEM_OK;
}

static int dmem_op_set_rights(int32_t caller, delta_mem_call_t *call)
{
    dmem_obj_t *o = 0;
    int rc = dmem_resolve(caller, call, &o, 0);
    if (rc != DMEM_OK)
        return rc;
    if (o->owner_pid != caller)
        return DMEM_ERR_DENIED;
    if (call->share_rights == 0u ||
        (call->share_rights & ~DMEM_RIGHT_ALL) != 0u)
        return DMEM_ERR_INVALID;
    o->share_rights = call->share_rights;
    if (call->flags != 0u) {
        uint32_t f = call->flags & (DMEM_F_SHARED | DMEM_F_DISPLAY |
                                    DMEM_F_COMPUTE);
        if (f != 0u)
            o->flags = (o->flags & ~(DMEM_F_SHARED | DMEM_F_DISPLAY |
                                     DMEM_F_COMPUTE)) | f;
    }
    dmem_fill_obj_info(o, caller, call);
    return DMEM_OK;
}

static int dmem_op_set_format(int32_t caller, delta_mem_call_t *call)
{
    dmem_obj_t *o = 0;
    uint32_t pitch, size;
    int rc = dmem_resolve(caller, call, &o, 0);
    if (rc != DMEM_OK)
        return rc;
    if (o->owner_pid != caller)
        return DMEM_ERR_DENIED;
    if (call->format >= DMEM_FMT_COUNT)
        return DMEM_ERR_INVALID;
    pitch = call->pitch ? call->pitch : dmem_align_pitch(o->width);
    if (pitch < o->width * 4u || (pitch & 255u) != 0u)
        return DMEM_ERR_ALIGN;
    if ((uint64_t)pitch * o->height > 0xFFFFFFFFu)
        return DMEM_ERR_NO_RES;
    size = pitch * o->height;
    if (o->placement == DMEM_PLACE_SYSTEM && o->shm_id &&
        g_backend_ready && g_backend.shm_info) {
        uint32_t shm_sz = 0u, pages = 0u;
        if (g_backend.shm_info(o->shm_id, &shm_sz, &pages) != 0 ||
            size > shm_sz)
            return DMEM_ERR_ALIGN;
    }
    o->format = call->format;
    o->pitch = pitch;
    o->size = size;
    dmem_fill_obj_info(o, caller, call);
    return DMEM_OK;
}

static int dmem_op_bind_bo(int32_t caller, delta_mem_call_t *call)
{
    dmem_obj_t *o = 0;
    uint32_t fb_id = 0u, pitch = 0u, size = 0u;
    int rc = dmem_resolve(caller, call, &o, 0);
    if (rc != DMEM_OK)
        return rc;
    if (o->closing)
        return DMEM_ERR_BUSY;
    if (!g_backend_ready || !g_backend.lease_check ||
        !g_backend.lease_check(caller))
        return DMEM_ERR_DENIED;
    if (o->placement != DMEM_PLACE_VRAM || o->fb_id != 0u ||
        o->shm_id != 0u)
        return DMEM_ERR_INVALID;
    if (!g_backend.fb_create)
        return DMEM_ERR_UNSUPPORTED;
    if (g_backend.fb_create(o->width, o->height, o->format, call->flags,
                            &fb_id, &pitch, &size) != 0 || !fb_id)
        return DMEM_ERR_NO_RES;
    if (g_backend.fb_zero &&
        g_backend.fb_zero(fb_id, size ? size : o->size) != 0) {
        if (g_backend.fb_destroy)
            (void)g_backend.fb_destroy(fb_id);
        return DMEM_ERR_NO_RES;
    }
    o->fb_id = fb_id;
    if (pitch)
        o->pitch = pitch;
    if (size)
        o->size = size;
    o->flags |= DMEM_F_VRAM;
    call->fb_id = fb_id;
    call->pitch = o->pitch;
    call->size_bytes = o->size;
    call->pages = (o->size + 4095u) / 4096u;
    dmem_fill_obj_info(o, caller, call);
    return DMEM_OK;
}

/* GFX-011: передача буфера другому процессу выполняется ядром:
 * отправитель передаёт свой handle, ядро проверяет права и создаёт
 * отдельный handle для получателя (owner_pid = pid получателя). */
static int dmem_op_transfer(int32_t caller, delta_mem_call_t *call)
{
    dmem_obj_t *o = 0;
    dmem_handle_entry_t *he = 0;
    int32_t target = (int32_t)call->owner_pid;
    uint32_t rights, domain, caller_rights;
    int rc;
    if (target <= 0 || target == caller)
        return DMEM_ERR_INVALID;
    rc = dmem_resolve(caller, call, &o, &he);
    if (rc != DMEM_OK)
        return rc;
    if (o->closing)
        return DMEM_ERR_BUSY;
    if (!(o->flags & DMEM_F_SHARED))
        return DMEM_ERR_DENIED;
    rights = call->rights ? call->rights : DMEM_RIGHT_READ;
    if ((rights & ~DMEM_RIGHT_ALL) != 0u ||
        (rights & ~o->share_rights) != 0u)
        return DMEM_ERR_DENIED;
    if (he) {
        caller_rights = he->rights;
    } else if (o->owner_pid == caller) {
        caller_rights = DMEM_RIGHT_ALL;
    } else {
        rc = dmem_access(o, caller, 0u, 0u, &caller_rights);
        if (rc != DMEM_OK)
            return rc;
    }
    if ((rights & ~caller_rights) != 0u)
        return DMEM_ERR_DENIED;
    domain = call->domain_mask ? call->domain_mask : o->domain_mask;
    if ((domain & ~DMEM_DOMAIN_ALL) != 0u ||
        (domain & ~o->domain_mask) != 0u)
        return DMEM_ERR_DENIED;
    if (he && (domain & ~he->domain_mask) != 0u)
        return DMEM_ERR_DENIED;
    if (!dmem_handle_find(target, o->mem_id, o->generation) &&
        (dmem_used_handles(target) >= DELTA_MEM_REG_MAX_HANDLES_PER_PROC ||
         dmem_used_handles(0) >= DELTA_MEM_REG_MAX_HANDLES))
        return DMEM_ERR_NO_RES;
    rc = dmem_attach_obj(o, target, rights, domain);
    if (rc != DMEM_OK)
        return rc;
    rc = dmem_handle_add(target, o, rights, domain, 0, 0);
    if (rc != DMEM_OK)
        return rc;
    dmem_fill_obj_info(o, caller, call);
    call->handle = DMEM_HANDLE(o->generation, o->mem_id);
    call->owner_pid = (uint32_t)target;
    call->rights = rights;
    call->domain_mask = domain;
    return DMEM_OK;
}

static int dmem_op_destroy(int32_t caller, delta_mem_call_t *call)
{
    dmem_obj_t *o = 0;
    dmem_handle_entry_t *he;
    int rc = dmem_resolve(caller, call, &o, 0);
    if (rc != DMEM_OK)
        return rc;
    if (o->owner_pid != caller)
        return DMEM_ERR_DENIED;
    if (o->closing || o->pending_ops != 0u)
        return DMEM_ERR_BUSY;
    /* GFX-011: память освобождается после закрытия всех handles и
     * mappings: владелец закрывает свой handle, объект помечается
     * closing и уничтожается, когда ссылок не осталось. */
    o->closing = 1u;
    he = dmem_handle_find(caller, o->mem_id, o->generation);
    if (he)
        dmem_handle_drop(he);
    dmem_fill_obj_info(o, caller, call);
    dmem_maybe_dispose(o);
    return DMEM_OK;
}

int delta_mem_registry_call(int32_t caller_pid, delta_mem_call_t *call)
{
    int rc;
    if (!call)
        return DMEM_ERR_INVALID;
    if (call->version != DMEM_SYSCALL_VERSION ||
        call->size != (uint32_t)sizeof(delta_mem_call_t))
        return DMEM_ERR_INVALID;
    if (!g_table)
        return DMEM_ERR_NO_RES;
    switch (call->op) {
    case DMEM_OP_CREATE:     rc = dmem_op_create(caller_pid, call); break;
    case DMEM_OP_IMPORT:     rc = dmem_op_import(caller_pid, call); break;
    case DMEM_OP_EXPORT:     rc = dmem_op_export(caller_pid, call); break;
    case DMEM_OP_INFO:       rc = dmem_op_info(caller_pid, call); break;
    case DMEM_OP_DESTROY:    rc = dmem_op_destroy(caller_pid, call); break;
    case DMEM_OP_ATTACH:     rc = dmem_op_attach(caller_pid, call); break;
    case DMEM_OP_DETACH:     rc = dmem_op_detach(caller_pid, call); break;
    case DMEM_OP_MAP:        rc = dmem_op_map(caller_pid, call); break;
    case DMEM_OP_UNMAP:      rc = dmem_op_unmap(caller_pid, call); break;
    case DMEM_OP_STATS:      rc = dmem_op_stats(caller_pid, call); break;
    case DMEM_OP_SET_RIGHTS: rc = dmem_op_set_rights(caller_pid, call); break;
    case DMEM_OP_BIND_BO:    rc = dmem_op_bind_bo(caller_pid, call); break;
    case DMEM_OP_SET_FORMAT: rc = dmem_op_set_format(caller_pid, call); break;
    case DMEM_OP_CHECK:      rc = dmem_op_check(caller_pid, call); break;
    case DMEM_OP_TRANSFER:   rc = dmem_op_transfer(caller_pid, call); break;
    default:                 rc = DMEM_ERR_UNSUPPORTED; break;
    }
    call->status = (uint32_t)rc;
    return rc;
}

int delta_mem_registry_process_exit(int32_t pid)
{
    uint32_t i;
    int removed = 0;
    if (!g_table || pid <= 0)
        return 0;
    for (i = 0u; i < DELTA_MEM_REG_MAX_OBJECTS; i++) {
        dmem_obj_t *o = &g_table->objects[i];
        if (o->used && o->owner_pid == pid) {
            dmem_dispose_object(o);
            removed++;
        }
    }
    for (i = 0u; i < DELTA_MEM_REG_MAX_OBJECTS; i++) {
        dmem_obj_t *o = &g_table->objects[i];
        uint32_t k;
        if (!o->used)
            continue;
        for (k = 0u; k < DELTA_MEM_REG_MAX_IMPORTS; k++) {
            if (o->imports[k].used && o->imports[k].pid == pid) {
                o->imports[k].used = 0;
                o->imports[k].pid = 0;
                o->imports[k].rights = 0u;
                o->imports[k].domain_mask = 0u;
                if (o->import_count > 0u)
                    o->import_count--;
            }
        }
    }
    for (i = 0u; i < DELTA_MEM_REG_MAX_HANDLES; i++) {
        dmem_handle_entry_t *h = &g_table->handles[i];
        if (h->used && h->pid == pid) {
            dmem_obj_t *o = dmem_find_obj(h->mem_id, h->generation, 0);
            dmem_handle_drop(h);
            if (o)
                dmem_maybe_dispose(o);
        }
    }
    for (i = 0u; i < DELTA_MEM_REG_MAX_MAPS; i++) {
        dmem_map_entry_t *m = &g_table->maps[i];
        if (m->used && m->pid == pid) {
            dmem_obj_t *o = dmem_find_obj(m->mem_id, m->generation, 0);
            (void)dmem_unmap_entry(m);
            if (o && o->map_count > 0u)
                o->map_count--;
            if (o)
                dmem_maybe_dispose(o);
        }
    }
    return removed;
}

int delta_mem_registry_fork(int32_t parent_pid, int32_t child_pid)
{
    uint32_t i;
    if (!g_table || parent_pid <= 0 || child_pid <= 0 ||
        parent_pid == child_pid)
        return DMEM_ERR_INVALID;
    /* GFX-011: fork наследует handles, импорты и mappings родителя;
     * счётчики ссылок увеличиваются, дочерний процесс получает
     * собственные записи (новые handles действительны только для него). */
    for (i = 0u; i < DELTA_MEM_REG_MAX_HANDLES; i++) {
        dmem_handle_entry_t *src = &g_table->handles[i];
        dmem_obj_t *o;
        int rc;
        if (!src->used || src->pid != parent_pid)
            continue;
        o = dmem_find_obj(src->mem_id, src->generation, 0);
        if (!o)
            continue;
        if (o->owner_pid != child_pid) {
            rc = dmem_attach_obj(o, child_pid, src->rights,
                                 src->domain_mask);
            if (rc != DMEM_OK)
                goto fail;
        }
        rc = dmem_handle_add(child_pid, o, src->rights, src->domain_mask,
                             0, 0);
        if (rc != DMEM_OK)
            goto fail;
    }
    for (i = 0u; i < DELTA_MEM_REG_MAX_MAPS; i++) {
        dmem_map_entry_t *src = &g_table->maps[i];
        dmem_obj_t *o;
        uint32_t k;
        int placed = 0;
        if (!src->used || src->pid != parent_pid)
            continue;
        o = dmem_find_obj(src->mem_id, src->generation, 0);
        if (!o)
            continue;
        if (dmem_used_maps_pid(child_pid) >= DELTA_MEM_REG_MAX_MAPS_PER_PROC)
            goto fail;
        for (k = 0u; k < DELTA_MEM_REG_MAX_MAPS; k++) {
            if (g_table->maps[k].used)
                continue;
            g_table->maps[k] = *src;
            g_table->maps[k].pid = child_pid;
            g_table->map_count++;
            o->map_count++;
            placed = 1;
            break;
        }
        if (!placed)
            goto fail;
    }
    return DMEM_OK;
fail:
    (void)delta_mem_registry_process_exit(child_pid);
    return DMEM_ERR_NO_RES;
}

int delta_mem_registry_exec(int32_t pid)
{
    if (!g_table || pid <= 0)
        return 0;
    /* exec заменяет адресное пространство: старые handles/mappings
     * и принадлежащие образу объекты закрываются. */
    return delta_mem_registry_process_exit(pid);
}

uint32_t delta_mem_registry_handle_count(int32_t pid)
{
    return dmem_used_handles(pid);
}

uint32_t delta_mem_registry_owner_bytes(int32_t pid)
{
    uint32_t i, total = 0u;
    if (!g_table || pid <= 0)
        return 0u;
    for (i = 0u; i < DELTA_MEM_REG_MAX_OBJECTS; i++) {
        const dmem_obj_t *o = &g_table->objects[i];
        if (o->used && o->owner_pid == pid) {
            if (o->size > 0xFFFFFFFFu - total)
                return 0xFFFFFFFFu;
            total += o->size;
        }
    }
    return total;
}

uint32_t delta_mem_registry_total_bytes(void)
{
    uint32_t i, total = 0u;
    if (!g_table)
        return 0u;
    for (i = 0u; i < DELTA_MEM_REG_MAX_OBJECTS; i++) {
        const dmem_obj_t *o = &g_table->objects[i];
        if (o->used) {
            if (o->size > 0xFFFFFFFFu - total)
                return 0xFFFFFFFFu;
            total += o->size;
        }
    }
    return total;
}
