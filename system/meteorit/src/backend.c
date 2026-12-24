/* system/meteorit/src/backend.c — реестр версионированных backend'ов
 * libmeteorit (TODO 10.1.1). Все операции контекстные и не используют
 * глобальный текущий контекст. */
#include "meteorit/backend.h"

#include <stddef.h>

static const meteorit_backend_vtable_t *g_backends[METEORIT_BACKEND_MAX];
static uint32_t g_backend_count;

void meteorit_backend_reset(void)
{
    uint32_t i;
    for (i = 0u; i < METEORIT_BACKEND_MAX; i++)
        g_backends[i] = NULL;
    g_backend_count = 0u;
}

uint32_t meteorit_backend_abi_version(void)
{
    return METEORIT_BACKEND_ABI_VERSION;
}

static int backend_name_eq(const char *a, const char *b)
{
    if (!a || !b)
        return 0;
    while (*a && *a == *b) { a++; b++; }
    return *a == '\0' && *b == '\0';
}

int meteorit_backend_register(const meteorit_backend_vtable_t *vt)
{
    uint32_t i;
    if (!vt || !vt->name || vt->abi_version != METEORIT_BACKEND_ABI_VERSION)
        return METEORIT_STATUS_VERSION_MISMATCH;
    if (vt->size != sizeof(*vt))
        return METEORIT_STATUS_INVALID;
    for (i = 0u; i < g_backend_count; i++) {
        if (backend_name_eq(g_backends[i]->name, vt->name)) {
            g_backends[i] = vt;
            return METEORIT_STATUS_OK;
        }
    }
    if (g_backend_count >= METEORIT_BACKEND_MAX)
        return METEORIT_STATUS_NO_RES;
    g_backends[g_backend_count++] = vt;
    return METEORIT_STATUS_OK;
}

const meteorit_backend_vtable_t *meteorit_backend_find(const char *name)
{
    uint32_t i;
    if (!name)
        return NULL;
    for (i = 0u; i < g_backend_count; i++)
        if (backend_name_eq(g_backends[i]->name, name))
            return g_backends[i];
    return NULL;
}

const meteorit_backend_vtable_t *meteorit_backend_default(void)
{
    return g_backend_count ? g_backends[0] : NULL;
}

int meteorit_backend_context_init(meteorit_backend_context_t *ctx,
                                  const char *name, void *native)
{
    const meteorit_backend_vtable_t *vt;
    if (!ctx)
        return METEORIT_STATUS_INVALID;
    ctx->abi_version = METEORIT_BACKEND_ABI_VERSION;
    ctx->backend = NULL;
    ctx->native = native;
    ctx->display_generation = 0u;
    ctx->status = METEORIT_STATUS_OK;
    vt = name ? meteorit_backend_find(name) : meteorit_backend_default();
    if (!vt) {
        ctx->status = METEORIT_STATUS_NOT_FOUND;
        return ctx->status;
    }
    if (vt->abi_version != METEORIT_BACKEND_ABI_VERSION ||
        vt->size != sizeof(*vt)) {
        ctx->status = METEORIT_STATUS_VERSION_MISMATCH;
        return ctx->status;
    }
    ctx->backend = vt;
    if (vt->init) {
        int rc = vt->init(native);
        if (rc != 0) {
            ctx->status = (meteorit_status_t)rc;
            ctx->backend = NULL;
            return ctx->status;
        }
    }
    return METEORIT_STATUS_OK;
}

void meteorit_backend_context_shutdown(meteorit_backend_context_t *ctx)
{
    if (!ctx)
        return;
    if (ctx->backend && ctx->backend->shutdown)
        ctx->backend->shutdown(ctx->native);
    ctx->backend = NULL;
    ctx->native = NULL;
    ctx->status = METEORIT_STATUS_OK;
}

int meteorit_backend_context_present(meteorit_backend_context_t *ctx,
                                     const void *surface)
{
    if (!ctx || !ctx->backend)
        return METEORIT_STATUS_NOT_FOUND;
    if (!ctx->backend->present) {
        ctx->status = METEORIT_STATUS_UNSUPPORTED;
        return ctx->status;
    }
    {
        int rc = ctx->backend->present(ctx->native, surface);
        ctx->status = rc == 0 ? METEORIT_STATUS_OK : (meteorit_status_t)rc;
        return ctx->status;
    }
}
