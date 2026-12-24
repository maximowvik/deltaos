/* system/meteorit/include/meteorit/backend.h — стабильная граница
 * libmeteorit<->backend (TODO 10.1.1): версия ABI, таблица backend'ов и
 * контекст без глобальных g_dgl_ctx/g_ipc_display в новом API. */
#ifndef METEORIT_BACKEND_H
#define METEORIT_BACKEND_H

#include <stdint.h>
#include "abi.h"

#ifdef __cplusplus
extern "C" {
#endif

#define METEORIT_BACKEND_MAX 8u

typedef struct meteorit_backend_vtable {
    uint32_t abi_version;   /* METEORIT_BACKEND_ABI_VERSION */
    uint32_t size;          /* sizeof(meteorit_backend_vtable_t) */
    const char *name;
    uint32_t version;       /* версия реализации backend */
    uint32_t capabilities;
    int  (*init)(void *native);
    void (*shutdown)(void *native);
    int  (*present)(void *native, const void *surface);
} meteorit_backend_vtable_t;

typedef struct meteorit_backend_context {
    uint32_t abi_version;
    const meteorit_backend_vtable_t *backend;
    void *native;           /* DGLContext* / backend-specific */
    meteorit_status_t status;
    uint32_t display_generation;
} meteorit_backend_context_t;

void meteorit_backend_reset(void);
int meteorit_backend_register(const meteorit_backend_vtable_t *vt);
const meteorit_backend_vtable_t *meteorit_backend_find(const char *name);
const meteorit_backend_vtable_t *meteorit_backend_default(void);
uint32_t meteorit_backend_abi_version(void);

int meteorit_backend_context_init(meteorit_backend_context_t *ctx,
                                  const char *name, void *native);
void meteorit_backend_context_shutdown(meteorit_backend_context_t *ctx);
int meteorit_backend_context_present(meteorit_backend_context_t *ctx,
                                     const void *surface);

#ifdef __cplusplus
}
#endif

#endif /* METEORIT_BACKEND_H */
