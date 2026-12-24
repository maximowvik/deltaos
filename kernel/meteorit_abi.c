/* kernel/meteorit_abi.c — версионированный ABI и реестр handle/generation
 * (TODO 10.1.1). Модуль не зависит от ядра/ОС и тестируется на хосте.
 *
 * Инварианты:
 *   - структура meteorit_abi_call_t не содержит пользовательских указателей;
 *   - handle действителен только при совпадении (id, generation);
 *   - при уничтожении/повторном создании generation монотонно растёт,
 *     поэтому старый handle становится STALE_HANDLE;
 *   - доступ проверяется по owner_pid и маске rights до выдачи данных. */
#include "meteorit_abi.h"

#include <stddef.h>
#include <string.h>

#ifndef METEORIT_ABI_HOST_TEST
#include "heap.h"
#endif

#define METEORIT_ABI_MAX_HANDLES 64u

typedef struct abi_handle_entry {
    int used;
    uint32_t id;
    uint32_t generation;
    int owner_pid;
    uint32_t object_type;
    uint32_t rights;
    uint32_t value;
} abi_handle_entry_t;

#ifdef METEORIT_ABI_HOST_TEST
static abi_handle_entry_t g_handles_storage[METEORIT_ABI_MAX_HANDLES];
static abi_handle_entry_t *g_handles = g_handles_storage;
#else
/* 10.1.1: таблица handle живёт в куче — статический массив 64 записей
 * не помещался в BSS ядра (лимит 0x9F000). */
static abi_handle_entry_t *g_handles;
static int abi_handles_ensure(void)
{
    if (g_handles)
        return 1;
    g_handles = (abi_handle_entry_t *)kmalloc(
        (uint32_t)(sizeof(abi_handle_entry_t) * METEORIT_ABI_MAX_HANDLES));
    if (!g_handles)
        return 0;
    memset(g_handles, 0,
           sizeof(abi_handle_entry_t) * METEORIT_ABI_MAX_HANDLES);
    return 1;
}
#endif
static uint32_t g_next_generation = 1u;

static uint32_t abi_next_generation(void)
{
    uint32_t g = g_next_generation++;
    if (g == 0u) {
        g = g_next_generation++;
        if (g == 0u)
            g = 1u;
    }
    return g;
}

void meteorit_abi_reset(void)
{
#ifndef METEORIT_ABI_HOST_TEST
    if (!abi_handles_ensure())
        return;
#endif
    memset(g_handles, 0,
           sizeof(abi_handle_entry_t) * METEORIT_ABI_MAX_HANDLES);
    g_next_generation = 1u;
}

int meteorit_abi_info_get(meteorit_abi_info_t *out)
{
    if (!out)
        return METEORIT_STATUS_INVALID;
    memset(out, 0, sizeof(*out));
    out->size = (uint32_t)sizeof(*out);
    out->abi_version = METEORIT_ABI_VERSION;
    out->min_abi_version = METEORIT_ABI_MIN_VERSION;
    out->wire_version = METEORIT_WIRE_VERSION;
    out->backend_version = METEORIT_BACKEND_ABI_VERSION;
    out->features = METEORIT_FEATURE_HANDLE_GENERATION |
                    METEORIT_FEATURE_RIGHTS |
                    METEORIT_FEATURE_COPY_USER |
                    METEORIT_FEATURE_WIRE_V2 |
                    METEORIT_FEATURE_BACKEND_VTABLE;
    return METEORIT_STATUS_OK;
}

static abi_handle_entry_t *abi_find_handle(const meteorit_handle_t *h)
{
    abi_handle_entry_t *e;
    if (!g_handles || !h || h->id == 0u ||
        h->id > METEORIT_ABI_MAX_HANDLES || h->generation == 0u)
        return NULL;
    e = &g_handles[h->id - 1u];
    if (!e->used || e->generation != h->generation)
        return NULL;
    return e;
}

int meteorit_abi_handle_create(int owner_pid, uint32_t object_type,
                               uint32_t rights, uint32_t value,
                               meteorit_handle_t *out)
{
    uint32_t i;
    abi_handle_entry_t *e = NULL;
    if (owner_pid <= 0 || !out)
        return METEORIT_STATUS_INVALID;
#ifndef METEORIT_ABI_HOST_TEST
    if (!abi_handles_ensure())
        return METEORIT_STATUS_NO_RES;
#endif
    if (object_type == METEORIT_OBJECT_NONE)
        return METEORIT_STATUS_INVALID;
    if (rights & ~METEORIT_RIGHT_ALL)
        return METEORIT_STATUS_INVALID;
    if (rights == 0u)
        rights = METEORIT_RIGHT_READ;
    for (i = 0u; i < METEORIT_ABI_MAX_HANDLES; i++) {
        if (!g_handles[i].used) {
            e = &g_handles[i];
            break;
        }
    }
    if (!e)
        return METEORIT_STATUS_NO_RES;
    e->used = 1;
    e->id = i + 1u;
    e->generation = abi_next_generation();
    e->owner_pid = owner_pid;
    e->object_type = object_type;
    e->rights = rights;
    e->value = value;
    out->id = e->id;
    out->generation = e->generation;
    return METEORIT_STATUS_OK;
}

int meteorit_abi_handle_query(int pid, const meteorit_handle_t *h,
                              uint32_t need_rights, meteorit_abi_call_t *out)
{
    abi_handle_entry_t *e;
    uint32_t need;
    if (pid <= 0 || !h || !out)
        return METEORIT_STATUS_INVALID;
    e = abi_find_handle(h);
    if (!e)
        return METEORIT_STATUS_STALE_HANDLE;
    if (e->owner_pid != pid && !(e->rights & METEORIT_RIGHT_ADMIN))
        return METEORIT_STATUS_PERM_DENIED;
    need = need_rights & METEORIT_RIGHT_ALL;
    if ((e->rights & need) != need)
        return METEORIT_STATUS_PERM_DENIED;
    out->object_type = e->object_type;
    out->rights = e->rights;
    out->value = e->value;
    out->handle_id = e->id;
    out->handle_gen = e->generation;
    return METEORIT_STATUS_OK;
}

int meteorit_abi_handle_destroy(int pid, const meteorit_handle_t *h,
                                uint32_t flags)
{
    abi_handle_entry_t *e;
    if (pid <= 0 || !h || flags != 0u)
        return METEORIT_STATUS_INVALID;
    e = abi_find_handle(h);
    if (!e)
        return METEORIT_STATUS_STALE_HANDLE;
    if (e->owner_pid != pid && !(e->rights & METEORIT_RIGHT_ADMIN))
        return METEORIT_STATUS_PERM_DENIED;
    e->used = 0;
    e->owner_pid = 0;
    e->object_type = 0u;
    e->rights = 0u;
    e->value = 0u;
    /* generation остаётся в записи до переиспользования; новая запись
     * получит следующую монотонную generation. */
    return METEORIT_STATUS_OK;
}

int meteorit_abi_dispatch(int pid, meteorit_abi_call_t *call)
{
    meteorit_handle_t h;
    int st;

    if (!call)
        return METEORIT_STATUS_INVALID;
    call->status = METEORIT_STATUS_INVALID;
    if (call->version != METEORIT_ABI_VERSION) {
        call->status = METEORIT_STATUS_VERSION_MISMATCH;
        return call->status;
    }
    if (call->size < METEORIT_ABI_CALL_MIN_SIZE ||
        call->size > (uint32_t)sizeof(*call)) {
        call->status = METEORIT_STATUS_INVALID;
        return call->status;
    }
    h.id = call->handle_id;
    h.generation = call->handle_gen;
    switch (call->op) {
    case METEORIT_ABI_OP_INFO: {
        meteorit_abi_info_t info;
        st = meteorit_abi_info_get(&info);
        if (st == METEORIT_STATUS_OK) {
            call->abi_version = info.abi_version;
            call->wire_version = info.wire_version;
            call->backend_version = info.backend_version;
            call->features = info.features;
        }
        break;
    }
    case METEORIT_ABI_OP_HANDLE_CREATE: {
        meteorit_handle_t out;
        st = meteorit_abi_handle_create(pid, call->object_type,
                                        call->rights, call->value, &out);
        if (st == METEORIT_STATUS_OK) {
            call->handle_id = out.id;
            call->handle_gen = out.generation;
        }
        break;
    }
    case METEORIT_ABI_OP_HANDLE_QUERY:
    case METEORIT_ABI_OP_HANDLE_ACCESS:
        st = meteorit_abi_handle_query(pid, &h, call->rights, call);
        break;
    case METEORIT_ABI_OP_HANDLE_DESTROY:
        st = meteorit_abi_handle_destroy(pid, &h, call->flags);
        break;
    default:
        st = METEORIT_STATUS_UNSUPPORTED;
        break;
    }
    call->status = st;
    return st;
}
